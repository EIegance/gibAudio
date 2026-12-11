// GibApoSetup: installer / configurator for the gibAudio APO.
//
//   list [--all]        endpoints and their FX slots            (no elevation needed)
//   status              install / registration / service state  (no elevation needed)
//   install <endpoint>  copy + register the DLL, write FxProperties for one endpoint
//   uninstall <endpoint> | --all
//   update              replace the installed DLL with a newer build
//
// Mutating commands need an elevated token: the manifest is asInvoker, so the UI starts
// them with ShellExecuteEx("runas") (and can pass --log <file> to get the output back).
//
// MMDevices endpoint keys only grant Administrators SetValue+ReadKey, so FxProperties is
// created/written through handles opened with REG_OPTION_BACKUP_RESTORE while SeBackup /
// SeRestore are enabled; ACLs and ownership are never changed.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsvc.h>
#include <winver.h>
#include <aclapi.h>
#include <sddl.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <cguid.h>
#include <shlobj.h>
#include <knownfolders.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../engine/FixCase.h"

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "version.lib")

static_assert(sizeof(void*) == 8, "GibApoSetup must be built for x64 (registry view, APO bitness)");

namespace {

// ------------------------------------------------------------------ constants

constexpr GUID kApoGuid = {0x9a7a9ff5, 0x8578, 0x4ab4, {0x96, 0x08, 0x59, 0x10, 0x5a, 0xe9, 0x5b, 0x23}};
constexpr wchar_t kApoClsid[] = L"{9A7A9FF5-8578-4AB4-9608-59105AE95B23}";
constexpr wchar_t kDllName[] = L"gibAudioApo.dll";

constexpr wchar_t kMMDevAudio[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio";
constexpr wchar_t kGibKey[] = L"SOFTWARE\\gibAudio";
constexpr wchar_t kBackupKey[] = L"SOFTWARE\\gibAudio\\Backup";
constexpr wchar_t kGlobalBackupKey[] = L"SOFTWARE\\gibAudio\\GlobalBackup";
constexpr wchar_t kAudioPolicyKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
constexpr wchar_t kDisableProtectedAudioDG[] = L"DisableProtectedAudioDG";
constexpr wchar_t kClsidKey[] = L"SOFTWARE\\Classes\\CLSID\\";
constexpr wchar_t kApoRegKey[] = L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\";

constexpr wchar_t kFxClsidPrefix[] = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},";  // PKEY_FX_*Clsid
constexpr wchar_t kFxModesPrefix[] = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},";  // PKEY_*_ProcessingModes
constexpr wchar_t kModeDefault[] = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}";     // ..._MODE_DEFAULT
constexpr wchar_t kPkeyFriendlyName[] = L"{a45c254e-df1c-4efd-8020-67d146a850e0},2";
constexpr wchar_t kPkeyInterfaceName[] = L"{b3f8fa53-0004-438e-9003-51a46e139bfc},6";
constexpr wchar_t kPkeyFxDisabled[] = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";  // 1 = enhancements off

// %ProgramData%\gibAudio: SYSTEM/Administrators full, Users + LOCAL SERVICE modify, inherited.
constexpr wchar_t kDataDirSddl[] =
    L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;BU)(A;OICI;0x1301bf;;;LS)";

constexpr DWORD kServiceTimeoutMs = 30000;
constexpr DWORD kStateMask = 0xF;  // DEVICE_STATEMASK_ALL; the registry value carries extra flag bits
constexpr DWORD kStateActive = 1;

enum ExitCode : int { kOk = 0, kFail = 1, kUsage = 2, kNeedAdmin = 3 };

struct SlotDef {
    const wchar_t* name;
    const wchar_t* label;
    int pid;
};
constexpr SlotDef kSlots[] = {{L"sfx", L"SFX", 5}, {L"mfx", L"MFX", 6}, {L"efx", L"EFX", 7}};

std::wstring FxPidLabel(int pid) {
    switch (pid) {
        case 1: return L"LFX (legacy)";
        case 2: return L"GFX (legacy)";
        case 3: return L"UI";
        case 4: return L"FX name";
        case 5: return L"SFX";
        case 6: return L"MFX";
        case 7: return L"EFX";
        case 8: return L"KWD SFX";
        case 9: return L"KWD MFX";
        case 10: return L"KWD EFX";
        case 11: return L"Offload SFX";
        case 12: return L"Offload MFX";
        case 13: return L"Composite SFX";
        case 14: return L"Composite MFX";
        case 15: return L"Composite EFX";
        default: return std::format(L"FX pid {}", pid);
    }
}

// ------------------------------------------------------------------ output

HANDLE g_log = INVALID_HANDLE_VALUE;

std::string ToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// Console: UTF-16 via WriteConsoleW. Pipe/file: UTF-8 with CRLF.
void WriteHandle(HANDLE h, std::wstring_view text) {
    if (h == nullptr || h == INVALID_HANDLE_VALUE || text.empty()) return;
    DWORD mode = 0, written = 0;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        return;
    }
    std::wstring crlf;
    crlf.reserve(text.size() + 16);
    for (wchar_t c : text) {
        if (c == L'\n') crlf += L'\r';
        crlf += c;
    }
    const std::string u = ToUtf8(crlf);
    WriteFile(h, u.data(), static_cast<DWORD>(u.size()), &written, nullptr);
}

void Emit(bool error, std::wstring_view text) {
    WriteHandle(GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE), text);
    WriteHandle(g_log, text);
}

template <class... A>
void Out(std::wformat_string<A...> f, A&&... a) {
    Emit(false, std::format(f, std::forward<A>(a)...) + L"\n");
}
template <class... A>
void Warn(std::wformat_string<A...> f, A&&... a) {
    Emit(false, L"warning: " + std::format(f, std::forward<A>(a)...) + L"\n");
}
template <class... A>
void Fail(std::wformat_string<A...> f, A&&... a) {
    Emit(true, L"error: " + std::format(f, std::forward<A>(a)...) + L"\n");
}

std::wstring ErrText(DWORD e) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
        reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring s = (n && buf) ? std::wstring(buf, n) : std::wstring();
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ' || s.back() == L'.')) s.pop_back();
    if (s.empty()) s = L"unknown error";
    return std::format(L"{} (0x{:X})", s, e);
}

std::wstring HrText(HRESULT hr) { return ErrText(static_cast<DWORD>(hr)); }

// ------------------------------------------------------------------ strings / GUIDs

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring Trim(std::wstring_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::iswspace(s[b])) ++b;
    while (e > b && std::iswspace(s[e - 1])) --e;
    return std::wstring(s.substr(b, e - b));
}

bool IEquals(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

bool StartsWithI(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && IEquals(s.substr(0, prefix.size()), prefix);
}

std::optional<GUID> ParseGuid(std::wstring_view text) {
    std::wstring s = Trim(text);
    if (s.size() == 36) s = L"{" + s + L"}";
    if (s.size() != 38 || s.front() != L'{' || s.back() != L'}') return std::nullopt;
    GUID g{};
    if (FAILED(IIDFromString(s.c_str(), &g))) return std::nullopt;
    return g;
}

std::wstring GuidText(const GUID& g) {
    wchar_t buf[64] = {};
    StringFromGUID2(g, buf, 64);
    return Lower(buf);
}

bool IsGibClsid(std::wstring_view s) {
    const auto g = ParseGuid(s);
    return g && *g == kApoGuid;
}

std::wstring FxClsidName(int pid) { return std::format(L"{}{}", kFxClsidPrefix, pid); }
std::wstring FxModesName(int pid) { return std::format(L"{}{}", kFxModesPrefix, pid); }

std::wstring NowText() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                       st.wSecond);
}

std::wstring FileTimeText(const FILETIME& ft) {
    SYSTEMTIME utc{}, loc{};
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &loc)) return L"?";
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}", loc.wYear, loc.wMonth, loc.wDay, loc.wHour,
                       loc.wMinute, loc.wSecond);
}

// ------------------------------------------------------------------ registry

class RegKey {
public:
    RegKey() = default;
    ~RegKey() { Close(); }
    RegKey(const RegKey&) = delete;
    RegKey& operator=(const RegKey&) = delete;
    RegKey(RegKey&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    RegKey& operator=(RegKey&& o) noexcept {
        if (this != &o) {
            Close();
            h_ = std::exchange(o.h_, nullptr);
        }
        return *this;
    }
    void Close() {
        if (h_) RegCloseKey(h_);
        h_ = nullptr;
    }
    HKEY get() const { return h_; }
    HKEY* put() {
        Close();
        return &h_;
    }
    explicit operator bool() const { return h_ != nullptr; }

private:
    HKEY h_ = nullptr;
};

struct RegValue {
    DWORD type = REG_NONE;
    std::vector<BYTE> data;
};

// Backup marker: a zero-length REG_NONE value means "the value did not exist".
bool IsAbsentMarker(const RegValue& v) { return v.type == REG_NONE && v.data.empty(); }

LONG OpenRead(HKEY root, const std::wstring& path, RegKey& k) {
    return RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, k.put());
}

// Ordinary (ACL-checked) write access; used for our own keys and the audio policy key.
LONG OpenWrite(HKEY root, const std::wstring& path, RegKey& k, bool* created = nullptr) {
    DWORD disp = 0;
    const LONG r = RegCreateKeyExW(root, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                   KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, nullptr, k.put(), &disp);
    if (created) *created = (r == ERROR_SUCCESS && disp == REG_CREATED_NEW_KEY);
    return r;
}

// Backup/restore semantics: samDesired is ignored and access comes from the enabled
// SeBackupPrivilege (KEY_READ) / SeRestorePrivilege (KEY_WRITE | DELETE), bypassing the DACL.
// Creates the key if it does not exist.
LONG OpenPrivileged(HKEY root, const std::wstring& path, RegKey& k, bool* created = nullptr) {
    DWORD disp = 0;
    const LONG r = RegCreateKeyExW(root, path.c_str(), 0, nullptr, REG_OPTION_BACKUP_RESTORE,
                                   KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, k.put(), &disp);
    if (created) *created = (r == ERROR_SUCCESS && disp == REG_CREATED_NEW_KEY);
    return r;
}

bool KeyExists(HKEY root, const std::wstring& path) {
    RegKey k;
    return OpenRead(root, path, k) == ERROR_SUCCESS;
}

std::optional<RegValue> ReadValue(HKEY k, const std::wstring& name) {
    if (!k) return std::nullopt;
    RegValue v;
    DWORD size = 0;
    LONG r = RegQueryValueExW(k, name.c_str(), nullptr, &v.type, nullptr, &size);
    if (r != ERROR_SUCCESS) return std::nullopt;
    for (int tries = 0; tries < 4; ++tries) {
        v.data.resize(size);
        r = RegQueryValueExW(k, name.c_str(), nullptr, &v.type, v.data.empty() ? nullptr : v.data.data(), &size);
        if (r == ERROR_SUCCESS) {
            v.data.resize(size);
            return v;
        }
        if (r != ERROR_MORE_DATA) break;
    }
    return std::nullopt;
}

LONG WriteValue(HKEY k, const std::wstring& name, const RegValue& v) {
    return RegSetValueExW(k, name.c_str(), 0, v.type, v.data.empty() ? nullptr : v.data.data(),
                          static_cast<DWORD>(v.data.size()));
}

std::wstring BytesToString(const std::vector<BYTE>& d) {
    if (d.size() < sizeof(wchar_t)) return {};
    std::wstring s(d.size() / sizeof(wchar_t), L'\0');
    std::memcpy(s.data(), d.data(), s.size() * sizeof(wchar_t));
    while (!s.empty() && s.back() == L'\0') s.pop_back();
    return s;
}

std::vector<std::wstring> MultiSz(const std::vector<BYTE>& d) {
    std::vector<std::wstring> out;
    std::wstring flat(d.size() / sizeof(wchar_t), L'\0');
    if (!flat.empty()) std::memcpy(flat.data(), d.data(), flat.size() * sizeof(wchar_t));
    size_t i = 0;
    while (i < flat.size()) {
        size_t j = flat.find(L'\0', i);
        if (j == std::wstring::npos) j = flat.size();
        if (j > i) out.emplace_back(flat.substr(i, j - i));
        i = j + 1;
    }
    return out;
}

RegValue SzValue(const std::wstring& s) {
    RegValue v{REG_SZ, {}};
    v.data.resize((s.size() + 1) * sizeof(wchar_t));
    std::memcpy(v.data.data(), s.c_str(), v.data.size());
    return v;
}

RegValue MultiSzValue(const std::vector<std::wstring>& items) {
    std::wstring flat;
    for (const auto& s : items) {
        flat += s;
        flat += L'\0';
    }
    flat += L'\0';
    RegValue v{REG_MULTI_SZ, {}};
    v.data.resize(flat.size() * sizeof(wchar_t));
    std::memcpy(v.data.data(), flat.data(), v.data.size());
    return v;
}

RegValue DwordValue(DWORD d) {
    RegValue v{REG_DWORD, std::vector<BYTE>(sizeof(DWORD))};
    std::memcpy(v.data.data(), &d, sizeof d);
    return v;
}

std::optional<DWORD> AsDword(const std::optional<RegValue>& v) {
    if (!v || v->type != REG_DWORD || v->data.size() < sizeof(DWORD)) return std::nullopt;
    DWORD d = 0;
    std::memcpy(&d, v->data.data(), sizeof d);
    return d;
}

std::optional<std::wstring> ReadString(HKEY k, const std::wstring& name) {
    const auto v = ReadValue(k, name);
    if (!v || (v->type != REG_SZ && v->type != REG_EXPAND_SZ)) return std::nullopt;
    return BytesToString(v->data);
}

std::wstring ValueText(const RegValue& v) {
    switch (v.type) {
        case REG_SZ:
        case REG_EXPAND_SZ: return BytesToString(v.data);
        case REG_MULTI_SZ: {
            std::wstring s;
            for (const auto& item : MultiSz(v.data)) s += (s.empty() ? L"" : L", ") + item;
            return s.empty() ? L"(empty list)" : s;
        }
        case REG_DWORD:
            if (const auto d = AsDword(v)) return std::format(L"{}", *d);
            break;
        default: break;
    }
    if (IsAbsentMarker(v)) return L"(absent)";
    return std::format(L"<type {}, {} bytes>", v.type, v.data.size());
}

std::wstring Describe(const std::optional<RegValue>& v) { return v ? ValueText(*v) : L"(absent)"; }

// Does this FX value (REG_SZ CLSID or REG_MULTI_SZ composite list) reference gibAudio?
bool HasGib(const RegValue& v) {
    if (v.type == REG_SZ || v.type == REG_EXPAND_SZ) return IsGibClsid(BytesToString(v.data));
    if (v.type == REG_MULTI_SZ) {
        for (const auto& s : MultiSz(v.data))
            if (IsGibClsid(s)) return true;
    }
    return false;
}

std::vector<std::wstring> ValueNames(HKEY k) {
    std::vector<std::wstring> names;
    if (!k) return names;
    std::wstring buf(16384, L'\0');
    for (DWORD i = 0;; ++i) {
        DWORD len = static_cast<DWORD>(buf.size());
        const LONG r = RegEnumValueW(k, i, buf.data(), &len, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r == ERROR_SUCCESS) names.emplace_back(buf.data(), len);
        if (r != ERROR_SUCCESS && r != ERROR_MORE_DATA) break;
    }
    return names;
}

std::vector<std::wstring> SubkeyNames(HKEY k) {
    std::vector<std::wstring> names;
    if (!k) return names;
    wchar_t buf[256];
    for (DWORD i = 0;; ++i) {
        DWORD len = 256;
        const LONG r = RegEnumKeyExW(k, i, buf, &len, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r == ERROR_SUCCESS) names.emplace_back(buf, len);
        else if (r != ERROR_MORE_DATA) break;
    }
    return names;
}

// Deletes the key behind a handle (needs DELETE access, which a backup/restore handle has).
bool DeleteKeyByHandle(HKEY k) {
    using NtDeleteKeyFn = LONG(NTAPI*)(HANDLE);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    const auto fn = reinterpret_cast<NtDeleteKeyFn>(GetProcAddress(ntdll, "NtDeleteKey"));
    return fn && fn(reinterpret_cast<HANDLE>(k)) >= 0;
}

// ------------------------------------------------------------------ files / paths

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring InstallDir() { return KnownFolder(FOLDERID_ProgramFiles) + L"\\gibAudio"; }
std::wstring InstalledDll() { return InstallDir() + L"\\" + kDllName; }
std::wstring DataDir() { return KnownFolder(FOLDERID_ProgramData) + L"\\gibAudio"; }

std::wstring ExeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L".";
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    const size_t pos = buf.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring(L".") : buf.substr(0, pos);
}

std::wstring FullPath(const std::wstring& p) {
    const DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (n == 0) return p;
    std::wstring out(n, L'\0');
    const DWORD m = GetFullPathNameW(p.c_str(), n, out.data(), nullptr);
    out.resize(m < n ? m : 0);
    return out.empty() ? p : out;
}

std::wstring ExpandEnv(const std::wstring& s) {
    const DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (n == 0) return s;
    std::wstring out(n, L'\0');
    ExpandEnvironmentStringsW(s.c_str(), out.data(), n);
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

bool SamePath(const std::wstring& a, const std::wstring& b) { return IEquals(FullPath(a), FullPath(b)); }

bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

struct FileInfo {
    bool exists = false;
    ULONGLONG size = 0;
    FILETIME mtime{};
    std::wstring version;  // empty if no version resource
};

FileInfo GetFileInfo(const std::wstring& path) {
    FileInfo fi;
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return fi;
    fi.exists = true;
    fi.size = (static_cast<ULONGLONG>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    fi.mtime = a.ftLastWriteTime;
    DWORD handle = 0;
    const DWORD n = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (n) {
        std::vector<BYTE> buf(n);
        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT len = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, n, buf.data()) &&
            VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&ffi), &len) && ffi &&
            len >= sizeof(VS_FIXEDFILEINFO)) {
            fi.version = std::format(L"{}.{}.{}.{}", HIWORD(ffi->dwFileVersionMS), LOWORD(ffi->dwFileVersionMS),
                                     HIWORD(ffi->dwFileVersionLS), LOWORD(ffi->dwFileVersionLS));
        }
    }
    return fi;
}

std::wstring FileInfoText(const FileInfo& fi) {
    if (!fi.exists) return L"(missing)";
    return std::format(L"version {}, {} bytes, modified {}", fi.version.empty() ? L"(none)" : fi.version, fi.size,
                       FileTimeText(fi.mtime));
}

// True if the file is open by someone in a way that prevents replacing it (e.g. mapped
// as an image by audiodg.exe).
bool IsFileLocked(const std::wstring& path) {
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return false;
}

bool WaitUnlocked(const std::wstring& path, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        if (!IsFileLocked(path)) return true;
        if (GetTickCount64() > deadline) return false;
        Sleep(250);
    }
}

// Remove leftovers of earlier in-use replacements (best effort).
void CleanStaleDllCopies() {
    const std::wstring dir = InstallDir();
    WIN32_FIND_DATAW fd{};
    const HANDLE f = FindFirstFileW((dir + L"\\" + kDllName + L".*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

// Make the installed file carry only the ACEs inherited from Program Files (readable by
// LocalService/audiodg), whatever the source file had.
void ResetToInheritedDacl(const std::wstring& path) {
    ACL empty{};
    if (!InitializeAcl(&empty, sizeof(ACL), ACL_REVISION)) return;
    std::wstring p = path;
    const DWORD r = SetNamedSecurityInfoW(p.data(), SE_FILE_OBJECT,
                                          DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr,
                                          nullptr, &empty, nullptr);
    if (r != ERROR_SUCCESS) Warn(L"could not reset the ACL of {}: {}", path, ErrText(r));
}

// Copy src over dst (dst directory is created). If dst is still mapped by some process,
// the in-use file is renamed aside (allowed for loaded images) and deleted at reboot.
bool PlaceDll(const std::wstring& src, const std::wstring& dst) {
    const std::wstring dir = InstallDir();
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        Fail(L"cannot create {}: {}", dir, ErrText(GetLastError()));
        return false;
    }
    CleanStaleDllCopies();
    const std::wstring tmp = dst + L".new";
    if (!CopyFileW(src.c_str(), tmp.c_str(), FALSE)) {
        Fail(L"cannot copy {} -> {}: {}", src, tmp, ErrText(GetLastError()));
        return false;
    }
    if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ResetToInheritedDacl(dst);
        return true;
    }
    DWORD e = GetLastError();
    if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) {
        const std::wstring aside = std::format(L"{}.old.{}", dst, GetTickCount64());
        if (MoveFileExW(dst.c_str(), aside.c_str(), 0)) {
            MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                Warn(L"the previous DLL was still in use; moved it to {} (deleted at next reboot)", aside);
                ResetToInheritedDacl(dst);
                return true;
            }
        }
        e = GetLastError();
    }
    DeleteFileW(tmp.c_str());
    Fail(L"cannot replace {}: {}", dst, ErrText(e));
    return false;
}

// ------------------------------------------------------------------ token

bool IsElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION te{};
    DWORD n = 0;
    const BOOL ok = GetTokenInformation(tok, TokenElevation, &te, sizeof te, &n);
    CloseHandle(tok);
    return ok && te.TokenIsElevated != 0;
}

int NeedAdmin(const std::wstring& cmd) {
    Fail(L"'{}' changes the system audio configuration: run as administrator (elevated).", cmd);
    return kNeedAdmin;
}

bool EnablePrivilege(HANDLE tok, const wchar_t* name) {
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, name, &luid)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr)) return false;
    return GetLastError() != ERROR_NOT_ALL_ASSIGNED;
}

bool EnableBackupRestorePrivileges() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        Fail(L"OpenProcessToken: {}", ErrText(GetLastError()));
        return false;
    }
    bool ok = true;
    for (const wchar_t* name : {SE_BACKUP_NAME, SE_RESTORE_NAME}) {
        if (!EnablePrivilege(tok, name)) {
            Fail(L"cannot enable {} in this token ({}); an elevated administrator token is required.", name,
                 ErrText(GetLastError()));
            ok = false;
        }
    }
    CloseHandle(tok);
    return ok;
}

// ------------------------------------------------------------------ services

class ScHandle {
public:
    explicit ScHandle(SC_HANDLE h = nullptr) : h_(h) {}
    ~ScHandle() {
        if (h_) CloseServiceHandle(h_);
    }
    ScHandle(const ScHandle&) = delete;
    ScHandle& operator=(const ScHandle&) = delete;
    SC_HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ != nullptr; }

private:
    SC_HANDLE h_;
};

const wchar_t* ServiceStateName(DWORD s) {
    switch (s) {
        case SERVICE_STOPPED: return L"STOPPED";
        case SERVICE_START_PENDING: return L"START_PENDING";
        case SERVICE_STOP_PENDING: return L"STOP_PENDING";
        case SERVICE_RUNNING: return L"RUNNING";
        case SERVICE_CONTINUE_PENDING: return L"CONTINUE_PENDING";
        case SERVICE_PAUSE_PENDING: return L"PAUSE_PENDING";
        case SERVICE_PAUSED: return L"PAUSED";
        default: return L"UNKNOWN";
    }
}

std::optional<SERVICE_STATUS_PROCESS> QueryStatus(SC_HANDLE svc) {
    SERVICE_STATUS_PROCESS ssp{};
    DWORD need = 0;
    if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof ssp, &need))
        return std::nullopt;
    return ssp;
}

std::wstring ServiceStateText(const wchar_t* name) {
    ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm) return L"? (" + ErrText(GetLastError()) + L")";
    ScHandle svc(OpenServiceW(scm.get(), name, SERVICE_QUERY_STATUS));
    if (!svc) return L"? (" + ErrText(GetLastError()) + L")";
    const auto st = QueryStatus(svc.get());
    if (!st) return L"? (" + ErrText(GetLastError()) + L")";
    return ServiceStateName(st->dwCurrentState);
}

bool WaitForState(SC_HANDLE svc, DWORD want) {
    const ULONGLONG deadline = GetTickCount64() + kServiceTimeoutMs;
    for (;;) {
        const auto st = QueryStatus(svc);
        if (!st) return false;
        if (st->dwCurrentState == want) return true;
        if (want == SERVICE_RUNNING && st->dwCurrentState == SERVICE_STOPPED) return false;  // start failed
        if (GetTickCount64() > deadline) return false;
        Sleep(200);
    }
}

// Stops services (dependents first) and restarts exactly those that were running, in
// reverse order, when RestartAll() is called or the session goes out of scope.
class ServiceSession {
public:
    ServiceSession() = default;
    ServiceSession(const ServiceSession&) = delete;
    ServiceSession& operator=(const ServiceSession&) = delete;
    ~ServiceSession() { RestartAll(); }

    bool Stop(const std::wstring& name) {
        ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
        if (!scm) {
            Fail(L"OpenSCManager: {}", ErrText(GetLastError()));
            return false;
        }
        return StopRec(scm.get(), name, 0);
    }

    bool RestartAll() {
        if (stopped_.empty()) return true;
        bool ok = true;
        ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
        if (!scm) {
            Fail(L"OpenSCManager: {}", ErrText(GetLastError()));
            stopped_.clear();
            return false;
        }
        for (auto it = stopped_.rbegin(); it != stopped_.rend(); ++it) {
            ScHandle svc(OpenServiceW(scm.get(), it->c_str(), SERVICE_START | SERVICE_QUERY_STATUS));
            if (!svc) {
                Fail(L"cannot open service {}: {}", *it, ErrText(GetLastError()));
                ok = false;
                continue;
            }
            Out(L"Starting {}...", *it);
            if (!StartServiceW(svc.get(), 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) {
                Fail(L"cannot start {}: {}", *it, ErrText(GetLastError()));
                ok = false;
                continue;
            }
            if (!WaitForState(svc.get(), SERVICE_RUNNING)) {
                Fail(L"{} did not reach RUNNING", *it);
                ok = false;
            }
        }
        stopped_.clear();
        return ok;
    }

private:
    bool StopRec(SC_HANDLE scm, const std::wstring& name, int depth) {
        if (depth > 8) return false;
        ScHandle svc(
            OpenServiceW(scm, name.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS));
        if (!svc) {
            Fail(L"cannot open service {}: {}", name, ErrText(GetLastError()));
            return false;
        }
        const auto st = QueryStatus(svc.get());
        if (!st) {
            Fail(L"cannot query {}: {}", name, ErrText(GetLastError()));
            return false;
        }
        if (st->dwCurrentState == SERVICE_STOPPED) return true;

        // Running dependents must stop first; remember them so they come back afterwards.
        DWORD bytes = 0, count = 0;
        if (!EnumDependentServicesW(svc.get(), SERVICE_ACTIVE, nullptr, 0, &bytes, &count) &&
            GetLastError() == ERROR_MORE_DATA && bytes) {
            std::vector<BYTE> buf(bytes);
            auto* deps = reinterpret_cast<ENUM_SERVICE_STATUSW*>(buf.data());
            if (EnumDependentServicesW(svc.get(), SERVICE_ACTIVE, deps, bytes, &bytes, &count)) {
                for (DWORD i = 0; i < count; ++i) {
                    Out(L"{} depends on {}.", deps[i].lpServiceName, name);
                    if (!StopRec(scm, deps[i].lpServiceName, depth + 1)) return false;
                }
            }
        }

        if (st->dwCurrentState != SERVICE_STOP_PENDING) {
            Out(L"Stopping {}...", name);
            SERVICE_STATUS ss{};
            if (!ControlService(svc.get(), SERVICE_CONTROL_STOP, &ss) &&
                GetLastError() != ERROR_SERVICE_NOT_ACTIVE) {
                Fail(L"cannot stop {}: {}", name, ErrText(GetLastError()));
                return false;
            }
        }
        if (!WaitForState(svc.get(), SERVICE_STOPPED)) {
            Fail(L"{} did not stop within {} s", name, kServiceTimeoutMs / 1000);
            return false;
        }
        stopped_.push_back(name);
        return true;
    }

    std::vector<std::wstring> stopped_;
};

// After Audiosrv stopped, audiodg.exe may take a moment to exit. If the DLL stays mapped,
// AudioEndpointBuilder is restarted too; if even that does not free it, PlaceDll renames
// the in-use file aside.
void WaitForDllRelease(ServiceSession& svc, const std::wstring& dll) {
    if (!FileExists(dll) || WaitUnlocked(dll, 5000)) return;
    Out(L"{} is still in use; also stopping AudioEndpointBuilder.", dll);
    if (svc.Stop(L"AudioEndpointBuilder")) WaitUnlocked(dll, 5000);
}

// ------------------------------------------------------------------ endpoints

enum class Flow { Render, Capture };
const wchar_t* FlowName(Flow f) { return f == Flow::Capture ? L"Capture" : L"Render"; }

struct Endpoint {
    Flow flow = Flow::Capture;
    std::wstring guid;  // "{lowercase}"
    DWORD state = 0;
    std::wstring name, iface;

    std::wstring KeyPath() const { return std::format(L"{}\\{}\\{}", kMMDevAudio, FlowName(flow), guid); }
    std::wstring DeviceId() const {
        return std::format(L"{{0.0.{}.00000000}}.{}", flow == Flow::Capture ? 1 : 0, guid);
    }
    std::wstring Display() const {
        if (name.empty() && iface.empty()) return L"(unnamed)";
        if (iface.empty()) return name;
        if (name.empty()) return iface;
        return name + L" (" + iface + L")";
    }
    bool Active() const { return (state & kStateMask) == kStateActive; }
};

const wchar_t* DeviceStateName(DWORD s) {
    switch (s & kStateMask) {
        case 1: return L"active";
        case 2: return L"disabled";
        case 4: return L"not present";
        case 8: return L"unplugged";
        default: return L"unknown";
    }
}

std::optional<Endpoint> LoadEndpoint(Flow f, const std::wstring& guid) {
    Endpoint e;
    e.flow = f;
    e.guid = Lower(guid);
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, e.KeyPath(), k) != ERROR_SUCCESS) return std::nullopt;
    e.state = AsDword(ReadValue(k.get(), L"DeviceState")).value_or(0);
    RegKey p;
    if (OpenRead(k.get(), L"Properties", p) == ERROR_SUCCESS) {
        e.name = ReadString(p.get(), kPkeyFriendlyName).value_or(L"");
        e.iface = ReadString(p.get(), kPkeyInterfaceName).value_or(L"");
    }
    return e;
}

std::vector<Endpoint> EnumEndpoints(Flow f) {
    std::vector<Endpoint> out;
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, std::format(L"{}\\{}", kMMDevAudio, FlowName(f)), k) != ERROR_SUCCESS) return out;
    for (const auto& sub : SubkeyNames(k.get()))
        if (auto e = LoadEndpoint(f, sub)) out.push_back(std::move(*e));
    return out;
}

std::vector<Endpoint> AllEndpoints() {
    auto v = EnumEndpoints(Flow::Capture);
    auto r = EnumEndpoints(Flow::Render);
    v.insert(v.end(), std::make_move_iterator(r.begin()), std::make_move_iterator(r.end()));
    return v;
}

// Accepts "{guid}", "guid" or a full MMDevice id "{0.0.N.00000000}.{guid}".
std::optional<GUID> ParseEndpointArg(const std::wstring& arg, std::optional<Flow>& hint) {
    std::wstring s = Trim(arg);
    hint.reset();
    const size_t sep = s.find(L"}.{");
    if (sep != std::wstring::npos) {
        const std::wstring prefix = s.substr(0, sep + 1);
        if (StartsWithI(prefix, L"{0.0.0.")) hint = Flow::Render;
        else if (StartsWithI(prefix, L"{0.0.1.")) hint = Flow::Capture;
        else return std::nullopt;
        s = s.substr(sep + 2);
    }
    return ParseGuid(s);
}

std::optional<Endpoint> FindEndpoint(const std::wstring& guid, std::optional<Flow> hint) {
    if (hint) return LoadEndpoint(*hint, guid);
    if (auto e = LoadEndpoint(Flow::Capture, guid)) return e;
    return LoadEndpoint(Flow::Render, guid);
}

std::optional<Endpoint> ResolveEndpoint(const std::wstring& arg) {
    std::optional<Flow> hint;
    const auto g = ParseEndpointArg(arg, hint);
    if (!g) {
        Fail(L"'{}' is not an endpoint GUID or MMDevice id (expected {{guid}} or {{0.0.1.00000000}}.{{guid}})", arg);
        return std::nullopt;
    }
    auto e = FindEndpoint(GuidText(*g), hint);
    if (!e) Fail(L"no audio endpoint {} under HKLM\\{} (run 'list')", GuidText(*g), kMMDevAudio);
    return e;
}

struct FxValue {
    int pid = 0;
    std::wstring name;
    RegValue value;
};

// All PKEY_FX_*Clsid values of an FxProperties key, sorted by property id.
std::vector<FxValue> ReadFxClsids(HKEY fx) {
    std::vector<FxValue> out;
    const size_t plen = std::wcslen(kFxClsidPrefix);
    for (const auto& n : ValueNames(fx)) {
        if (!StartsWithI(n, kFxClsidPrefix)) continue;
        auto v = ReadValue(fx, n);
        if (!v) continue;
        out.push_back({static_cast<int>(std::wcstol(n.c_str() + plen, nullptr, 10)), n, std::move(*v)});
    }
    std::sort(out.begin(), out.end(), [](const FxValue& a, const FxValue& b) { return a.pid < b.pid; });
    return out;
}

std::wstring ClsidDescription(const std::wstring& clsid) {
    if (IsGibClsid(clsid)) return L"gibAudio";
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, kApoRegKey + clsid, k) == ERROR_SUCCESS) {
        if (auto n = ReadString(k.get(), L"FriendlyName"); n && !n->empty()) return *n;
    }
    if (OpenRead(HKEY_LOCAL_MACHINE, kClsidKey + clsid, k) == ERROR_SUCCESS) {
        if (auto n = ReadString(k.get(), L""); n && !n->empty()) return *n;
        return L"(registered, no name)";
    }
    return L"(no COM registration in HKLM\\SOFTWARE\\Classes)";
}

bool EndpointHasGib(const Endpoint& e) {
    RegKey fx;
    if (OpenRead(HKEY_LOCAL_MACHINE, e.KeyPath() + L"\\FxProperties", fx) != ERROR_SUCCESS) return false;
    for (const auto& f : ReadFxClsids(fx.get()))
        if (HasGib(f.value)) return true;
    return false;
}

std::wstring BackupPath(const std::wstring& guid) { return std::wstring(kBackupKey) + L"\\" + guid; }

std::vector<std::wstring> BackedUpEndpoints() {
    std::vector<std::wstring> out;
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, kBackupKey, k) != ERROR_SUCCESS) return out;
    for (const auto& n : SubkeyNames(k.get()))
        if (const auto g = ParseGuid(n)) out.push_back(GuidText(*g));
    return out;
}

// ------------------------------------------------------------------ COM registration / data dir

bool CallRegistrationExport(const std::wstring& dll, const char* exportName, const wchar_t* displayName) {
    const HMODULE m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) {
        Fail(L"cannot load {}: {}", dll, ErrText(GetLastError()));
        return false;
    }
    using Fn = HRESULT(STDAPICALLTYPE*)();
    const auto fn = reinterpret_cast<Fn>(GetProcAddress(m, exportName));
    if (!fn) {
        FreeLibrary(m);
        Fail(L"{} does not export {}", dll, displayName);
        return false;
    }
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HRESULT hr = fn();
    if (SUCCEEDED(co)) CoUninitialize();
    FreeLibrary(m);
    if (FAILED(hr)) {
        Fail(L"{} failed: {}", displayName, HrText(hr));
        return false;
    }
    return true;
}

struct ComReg {
    std::optional<std::wstring> inproc, threading;
    bool apoKey = false;
};

ComReg ReadComReg() {
    ComReg r;
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, std::wstring(kClsidKey) + kApoClsid + L"\\InprocServer32", k) == ERROR_SUCCESS) {
        r.inproc = ReadString(k.get(), L"");
        r.threading = ReadString(k.get(), L"ThreadingModel");
    }
    r.apoKey = KeyExists(HKEY_LOCAL_MACHINE, std::wstring(kApoRegKey) + kApoClsid);
    return r;
}

bool RegisterInstalledDll(const std::wstring& dll) {
    if (!CallRegistrationExport(dll, "DllRegisterServer", L"DllRegisterServer")) return false;
    const ComReg r = ReadComReg();
    if (!r.inproc || !SamePath(ExpandEnv(*r.inproc), dll))
        Warn(L"InprocServer32 of {} is '{}', expected {}", kApoClsid, r.inproc.value_or(L"(missing)"), dll);
    if (!r.threading || !IEquals(*r.threading, L"Both"))
        Warn(L"ThreadingModel of {} is '{}', expected Both", kApoClsid, r.threading.value_or(L"(missing)"));
    if (!r.apoKey) Warn(L"HKLM\\{}{} was not created by DllRegisterServer", kApoRegKey, kApoClsid);
    Out(L"Registered {} (DllRegisterServer).", dll);
    return true;
}

bool EnsureDataDirs() {
    const std::wstring root = DataDir(), eps = root + L"\\endpoints";
    if (!gib::fixNameCase(root)) Warn(L"could not rename the old GibAudio folder to {} (in use)", root);
    for (const auto& d : {root, eps}) {
        if (!CreateDirectoryW(d.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            Fail(L"cannot create {}: {}", d, ErrText(GetLastError()));
            return false;
        }
    }
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kDataDirSddl, SDDL_REVISION_1, &sd, nullptr)) {
        Fail(L"cannot build the data directory ACL: {}", ErrText(GetLastError()));
        return false;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    DWORD r = ERROR_INVALID_SECURITY_DESCR;
    if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present) {
        std::wstring path = root;
        r = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                  dacl, nullptr);
    }
    LocalFree(sd);
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot set the ACL of {}: {}", root, ErrText(r));
        return false;
    }
    Out(L"Data directory {} ready (Users and LOCAL SERVICE: modify, inherited by endpoints\\).", root);
    return true;
}

// ------------------------------------------------------------------ DisableProtectedAudioDG

std::optional<RegValue> ReadProtectedAudioDG() {
    RegKey k;
    if (OpenRead(HKEY_LOCAL_MACHINE, kAudioPolicyKey, k) != ERROR_SUCCESS) return std::nullopt;
    return ReadValue(k.get(), kDisableProtectedAudioDG);
}

LONG OpenAudioPolicyForWrite(RegKey& k) {
    LONG r = OpenWrite(HKEY_LOCAL_MACHINE, kAudioPolicyKey, k);
    if (r == ERROR_ACCESS_DENIED) r = OpenPrivileged(HKEY_LOCAL_MACHINE, kAudioPolicyKey, k);
    return r;
}

// Restores the value recorded by `install --allow-unsigned` (only on full uninstall).
bool RestoreProtectedAudioDG() {
    RegKey gb;
    if (OpenRead(HKEY_LOCAL_MACHINE, kGlobalBackupKey, gb) != ERROR_SUCCESS) return true;
    const auto orig = ReadValue(gb.get(), kDisableProtectedAudioDG);
    if (!orig) return true;
    RegKey k;
    LONG r = OpenAudioPolicyForWrite(k);
    if (r == ERROR_SUCCESS) {
        r = IsAbsentMarker(*orig) ? RegDeleteValueW(k.get(), kDisableProtectedAudioDG)
                                  : WriteValue(k.get(), kDisableProtectedAudioDG, *orig);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot restore {}: {}", kDisableProtectedAudioDG, ErrText(r));
        return false;
    }
    Out(L"Restored HKLM\\{}\\{} to {}.", kAudioPolicyKey, kDisableProtectedAudioDG, ValueText(*orig));
    return true;
}

// ------------------------------------------------------------------ options

struct Options {
    std::wstring command, endpoint, slot, dll, log;   // slot empty: efx for mics, sfx for playback
    std::wstring mic, playback;                 // setup: endpoints for the mic chain / playback EQ
    bool micForce = false, playbackForce = false;
    bool force = false, all = false, allowUnsigned = false, fullRestart = false, dryRun = false, help = false;
};

void PrintUsage() {
    Out(L"GibApoSetup - installs and configures the gibAudio APO {}\n"
        L"\n"
        L"Usage:\n"
        L"  GibApoSetup list [--all]\n"
        L"  GibApoSetup status\n"
        L"  GibApoSetup install <endpoint> [--slot sfx|mfx|efx] [--force] [--allow-unsigned]\n"
        L"                                 [--full-restart] [--dll <path>] [--dry-run]\n"
        L"  GibApoSetup uninstall <endpoint> | --all   [--full-restart]\n"
        L"  GibApoSetup update [--dll <path>] [--full-restart]\n"
        L"  GibApoSetup setup [--mic <endpoint> [--mic-force]] [--playback <endpoint> [--playback-force]]\n"
        L"                    [--allow-unsigned] [--dry-run]   (the app's setup wizard: both in one run)\n"
        L"\n"
        L"  <endpoint>        \"{{guid}}\" or a full MMDevice id \"{{0.0.1.00000000}}.{{guid}}\" (see 'list')\n"
        L"  --all             list: include inactive endpoints. uninstall: every endpoint with a\n"
        L"                    backup, then DllUnregisterServer and delete the installed DLL\n"
        L"  --slot            FX slot to install into (default: efx for mics, so raw streams such as Discord's\n"
        L"                    are processed too; sfx for playback)\n"
        L"  --force           overwrite a slot that already holds another CLSID\n"
        L"  --allow-unsigned  set HKLM\\{}\\{}=1 (unsigned APOs)\n"
        L"  --full-restart    also restart AudioEndpointBuilder (otherwise only if the DLL stays locked)\n"
        L"  --dll <path>      DLL to install (default: {} next to this program)\n"
        L"  --dry-run         install: show what would change and change nothing\n"
        L"  --log <file>      also write all output to <file> (UTF-8), e.g. when started elevated\n"
        L"\n"
        L"install/uninstall/update need an elevated (administrator) token.\n"
        L"Exit codes: 0 ok, 1 failed, 2 usage error, 3 needs elevation.",
        kApoClsid, kAudioPolicyKey, kDisableProtectedAudioDG, kDllName);
}

bool ParseArgs(int argc, wchar_t** argv, Options& o) {
    std::vector<std::wstring> pos;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        auto next = [&](std::wstring& dst) {
            if (i + 1 >= argc) {
                Fail(L"{} needs a value", a);
                return false;
            }
            dst = argv[++i];
            return true;
        };
        if (a == L"--force") o.force = true;
        else if (a == L"--all") o.all = true;
        else if (a == L"--allow-unsigned") o.allowUnsigned = true;
        else if (a == L"--full-restart") o.fullRestart = true;
        else if (a == L"--dry-run") o.dryRun = true;
        else if (a == L"--help" || a == L"-h" || a == L"/?") o.help = true;
        else if (a == L"--slot") {
            if (!next(o.slot)) return false;
            o.slot = Lower(o.slot);
        } else if (a == L"--dll") {
            if (!next(o.dll)) return false;
        } else if (a == L"--log") {
            if (!next(o.log)) return false;
        } else if (a == L"--mic") {
            if (!next(o.mic)) return false;
        } else if (a == L"--playback") {
            if (!next(o.playback)) return false;
        } else if (a == L"--mic-force") {
            o.micForce = true;
        } else if (a == L"--playback-force") {
            o.playbackForce = true;
        } else if (a.size() > 1 && a[0] == L'-' && a[1] == L'-') {
            Fail(L"unknown option {}", a);
            return false;
        } else pos.push_back(a);
    }
    if (!pos.empty()) o.command = Lower(pos[0]);
    if (pos.size() > 1) o.endpoint = pos[1];
    if (pos.size() > 2) {
        Fail(L"unexpected argument {}", pos[2]);
        return false;
    }
    return true;
}

const SlotDef* FindSlot(const std::wstring& name) {
    for (const auto& s : kSlots)
        if (name == s.name) return &s;
    return nullptr;
}

// Default: next to this program, or in its apo\ subfolder (the installer ships it there
// so the app folder never holds the copy Windows' audio engine loads).
std::wstring SourceDll(const Options& o) {
    if (!o.dll.empty()) return FullPath(o.dll);
    const std::wstring here = ExeDir() + L"\\" + kDllName, sub = ExeDir() + L"\\apo\\" + kDllName;
    return FileExists(sub) ? sub : here;   // apo\ first: "here" may be the installed copy itself
}

// ------------------------------------------------------------------ list / status

void PrintEndpointFx(const Endpoint& e, const wchar_t* indent) {
    RegKey props;
    if (OpenRead(HKEY_LOCAL_MACHINE, e.KeyPath() + L"\\Properties", props) == ERROR_SUCCESS) {
        const auto d = AsDword(ReadValue(props.get(), kPkeyFxDisabled));
        Out(L"{}audio enhancements: {}", indent, d.value_or(0) == 1 ? L"DISABLED" : L"enabled");
    }
    RegKey fx;
    if (OpenRead(HKEY_LOCAL_MACHINE, e.KeyPath() + L"\\FxProperties", fx) != ERROR_SUCCESS) {
        Out(L"{}FxProperties: (none)", indent);
    } else {
        const auto values = ReadFxClsids(fx.get());
        if (values.empty()) Out(L"{}FxProperties: (no effects)", indent);
        for (const auto& f : values) {
            if (f.value.type == REG_MULTI_SZ) {
                const auto items = MultiSz(f.value.data);
                if (items.empty()) Out(L"{}{:<14} (empty list)", indent, FxPidLabel(f.pid));
                for (const auto& c : items)
                    Out(L"{}{:<14} {}  {}{}", indent, FxPidLabel(f.pid), c, ClsidDescription(c),
                        IsGibClsid(c) ? L"   <== gibAudio" : L"");
            } else {
                const std::wstring c = ValueText(f.value);
                const bool isClsid = ParseGuid(c).has_value();
                Out(L"{}{:<14} {}  {}{}", indent, FxPidLabel(f.pid), c, isClsid ? ClsidDescription(c) : L"",
                    IsGibClsid(c) ? L"   <== gibAudio" : L"");
            }
        }
    }
    if (KeyExists(HKEY_LOCAL_MACHINE, BackupPath(e.guid)))
        Out(L"{}gibAudio backup: HKLM\\{}", indent, BackupPath(e.guid));
}

int CmdList(const Options& o) {
    for (const Flow f : {Flow::Capture, Flow::Render}) {
        auto eps = EnumEndpoints(f);
        if (!o.all) std::erase_if(eps, [](const Endpoint& e) { return !e.Active(); });
        Out(L"{} endpoints{}:", FlowName(f), o.all ? L"" : L" (active)");
        if (eps.empty()) Out(L"  (none)");
        for (const auto& e : eps) {
            Out(L"  {}  {}{}", e.guid, e.Display(),
                o.all ? std::format(L"  [{}]", DeviceStateName(e.state)) : std::wstring());
            Out(L"      id: {}", e.DeviceId());
            PrintEndpointFx(e, L"      ");
        }
        Out(L"");
    }
    return kOk;
}

int CmdStatus(const Options& o) {
    bool problems = false;
    Out(L"gibAudio APO {}", kApoClsid);
    Out(L"  this process:        {}", IsElevated() ? L"elevated" : L"not elevated (read-only)");

    const std::wstring dst = InstalledDll(), src = SourceDll(o);
    const FileInfo di = GetFileInfo(dst), si = GetFileInfo(src);
    Out(L"  installed DLL:       {}", dst);
    Out(L"                       {}", FileInfoText(di));
    if (!SamePath(src, dst)) {
        Out(L"  build next to exe:   {}", src);
        Out(L"                       {}", FileInfoText(si));
        if (di.exists && si.exists && CompareFileTime(&si.mtime, &di.mtime) > 0)
            Out(L"                       newer than the installed copy: run 'update'");
    }

    const ComReg r = ReadComReg();
    std::wstring regState = L"not registered";
    if (r.inproc) {
        const bool here = SamePath(ExpandEnv(*r.inproc), dst);
        regState = std::format(L"{} (ThreadingModel {}){}", *r.inproc, r.threading.value_or(L"missing"),
                               here ? L"" : L"  <-- not the installed path");
        problems |= !here;
    }
    Out(L"  COM InprocServer32:  {}", regState);
    Out(L"  APO registration:    {}", r.apoKey ? L"present" : L"missing");

    const std::wstring data = DataDir();
    int inis = 0;
    WIN32_FIND_DATAW fd{};
    const HANDLE f = FindFirstFileW((data + L"\\endpoints\\*.ini").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do ++inis;
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    Out(L"  data directory:      {} {}", data,
        DirExists(data) ? std::format(L"({} endpoint .ini file(s))", inis) : std::wstring(L"(missing)"));

    Out(L"  Audiosrv:            {}", ServiceStateText(L"Audiosrv"));
    Out(L"  AudioEndpointBuilder:{}", L" " + ServiceStateText(L"AudioEndpointBuilder"));

    const auto dg = ReadProtectedAudioDG();
    const auto dgv = AsDword(dg);
    Out(L"  {}: {}", kDisableProtectedAudioDG, Describe(dg));
    if (dgv.value_or(0) != 1) {
        Warn(L"HKLM\\{}\\{} is not 1: an unsigned APO will not be loaded by audiodg.exe "
             L"(set it with 'install ... --allow-unsigned').",
             kAudioPolicyKey, kDisableProtectedAudioDG);
        problems = true;
    }

    Out(L"");
    Out(L"Endpoints with gibAudio:");
    int count = 0;
    const auto backups = BackedUpEndpoints();
    for (const auto& e : AllEndpoints()) {
        const bool has = EndpointHasGib(e);
        const bool backup = std::find(backups.begin(), backups.end(), e.guid) != backups.end();
        if (!has && !backup) continue;
        ++count;
        Out(L"  {} {}  {}  [{}]{}", FlowName(e.flow), e.guid, e.Display(), DeviceStateName(e.state),
            has ? L"" : L"  (backup only: gibAudio no longer in any slot)");
        PrintEndpointFx(e, L"      ");
    }
    for (const auto& g : backups) {
        if (!FindEndpoint(g, std::nullopt)) {
            ++count;
            Out(L"  {}  (backup only: endpoint no longer exists)", g);
        }
    }
    if (count == 0) Out(L"  (none)");
    if (count > 0 && !di.exists) {
        Warn(L"endpoints reference gibAudio but {} is missing", dst);
        problems = true;
    }
    if (problems) Out(L"\nstatus: attention needed (see warnings above)");
    return kOk;
}

// ------------------------------------------------------------------ install

struct Change {
    std::wstring sub;   // "FxProperties" or "Properties" under the endpoint key
    std::wstring name;  // value name
    std::optional<RegValue> before;
    RegValue after;
    std::wstring what;
};

// First backup wins: values already recorded are never overwritten.
bool WriteBackup(const Endpoint& ep, const std::vector<Change>& changes, bool fxKeyAbsent) {
    const std::wstring path = BackupPath(ep.guid);
    RegKey root;
    bool fresh = false;
    LONG r = OpenWrite(HKEY_LOCAL_MACHINE, path, root, &fresh);
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot create backup key HKLM\\{}: {}", path, ErrText(r));
        return false;
    }
    if (fresh) {
        WriteValue(root.get(), L"Flow", SzValue(FlowName(ep.flow)));
        WriteValue(root.get(), L"Endpoint", SzValue(ep.Display()));
        WriteValue(root.get(), L"Created", SzValue(NowText()));
        WriteValue(root.get(), L"FxPropertiesCreated", DwordValue(fxKeyAbsent ? 1 : 0));
    }
    int added = 0;
    for (const auto& c : changes) {
        RegKey sub;
        r = OpenWrite(root.get(), c.sub, sub);
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot create backup key HKLM\\{}\\{}: {}", path, c.sub, ErrText(r));
            return false;
        }
        if (ReadValue(sub.get(), c.name)) continue;
        r = WriteValue(sub.get(), c.name, c.before ? *c.before : RegValue{});
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot write backup value {}: {}", c.name, ErrText(r));
            return false;
        }
        ++added;
    }
    Out(L"Backup: HKLM\\{} ({}{} value(s) recorded)", path, fresh ? L"" : L"existing backup kept, ", added);
    return true;
}

bool BackupProtectedAudioDG(const std::optional<RegValue>& orig) {
    RegKey k;
    const LONG r = OpenWrite(HKEY_LOCAL_MACHINE, kGlobalBackupKey, k);
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot create HKLM\\{}: {}", kGlobalBackupKey, ErrText(r));
        return false;
    }
    if (ReadValue(k.get(), kDisableProtectedAudioDG)) return true;
    return WriteValue(k.get(), kDisableProtectedAudioDG, orig ? *orig : RegValue{}) == ERROR_SUCCESS;
}

// What installing gibAudio on one endpoint changes. Mics default to the EFX (endpoint) slot:
// Windows runs stream effects (SFX/MFX) only for default and communications streams, and voice
// apps such as Discord open the mic in RAW mode, which skips them. An endpoint effect runs for
// every stream, and once per device instead of once per app. Playback defaults to SFX.
struct EndpointPlan {
    const SlotDef* slot = nullptr;
    std::vector<Change> changes;
    bool fxExists = false;
};

int CmdInstall(const Options& o);

// ------------------------------------------------------------------ EFX check

// Not every driver / Windows build runs endpoint effects (EFX) on a capture device. After
// installing there, open the mic for a moment and look in apo.log for the effect starting on
// it. Loaded / not loaded / unknown (the mic could not be opened, e.g. held exclusively).
enum class LoadCheck { Loaded, NotLoaded, Unknown };

std::wstring ApoLogPath() { return DataDir() + L"\\apo.log"; }

uint64_t ApoLogSize() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(ApoLogPath().c_str(), GetFileExInfoStandard, &a)) return 0;
    return (uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
}

bool OpenCaptureBriefly(const Endpoint& ep, DWORD ms) {
    const HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioClient* ac = nullptr;
    WAVEFORMATEX* wf = nullptr;
    bool ran = false;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
        SUCCEEDED(en->GetDevice(ep.DeviceId().c_str(), &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&ac))) &&
        SUCCEEDED(ac->GetMixFormat(&wf)) && SUCCEEDED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, wf, nullptr)) &&
        SUCCEEDED(ac->Start())) {
        Sleep(ms);
        ac->Stop();
        ran = true;
    }
    if (wf) CoTaskMemFree(wf);
    if (ac) ac->Release();
    if (dev) dev->Release();
    if (en) en->Release();
    if (SUCCEEDED(ci)) CoUninitialize();
    return ran;
}

// logFrom: apo.log size before the audio service restarted.
LoadCheck CheckCaptureEffect(const Endpoint& ep, uint64_t logFrom) {
    std::string guid;
    for (const wchar_t c : ep.guid) guid += (char)std::toupper((unsigned char)(c & 0x7f));
    bool opened = false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        opened |= OpenCaptureBriefly(ep, 700);
        std::ifstream f(ApoLogPath(), std::ios::binary);
        if (!f) continue;
        f.seekg(0, std::ios::end);
        const uint64_t size = (uint64_t)f.tellg();
        f.seekg(size >= logFrom ? (std::streamoff)logFrom : 0);   // smaller: the log was started anew
        std::string line;
        while (std::getline(f, line)) {
            for (auto& c : line) c = (char)std::toupper((unsigned char)c);
            if (line.find("INITIALIZE") != std::string::npos && line.find(guid) != std::string::npos &&
                line.find("DISCOVERY=0") != std::string::npos)
                return LoadCheck::Loaded;
        }
        if (!opened) Sleep(500);
    }
    return opened ? LoadCheck::NotLoaded : LoadCheck::Unknown;
}

int PlanEndpoint(const Options& o, const Endpoint& ep, EndpointPlan& plan) {
    const std::wstring epPath = ep.KeyPath();
    RegKey fxRead, propRead;
    plan.fxExists = OpenRead(HKEY_LOCAL_MACHINE, epPath + L"\\FxProperties", fxRead) == ERROR_SUCCESS;
    OpenRead(HKEY_LOCAL_MACHINE, epPath + L"\\Properties", propRead);
    const auto allFx = ReadFxClsids(fxRead.get());
    auto slotText = [&](const SlotDef* sd) {
        const auto v = ReadValue(fxRead.get(), FxClsidName(sd->pid));
        return v ? ValueText(*v) : std::wstring();
    };
    auto heldByOther = [&](const SlotDef* sd) {
        const std::wstring t = slotText(sd);
        const auto g = ParseGuid(t);
        return !t.empty() && !(g && *g == GUID_NULL) && !IsGibClsid(t);
    };

    const SlotDef* slot = o.slot.empty() ? FindSlot(ep.flow == Flow::Capture ? L"efx" : L"sfx") : FindSlot(o.slot);
    if (!slot) {
        Fail(L"--slot must be efx, sfx or mfx (got '{}')", o.slot);
        return kUsage;
    }
    if (o.slot.empty() && ep.flow == Flow::Capture && heldByOther(slot) && !o.force) {
        Warn(L"the EFX slot of this mic holds {} ({}); using the SFX slot instead. Apps that open the mic in raw "
             L"mode (Discord) will then get it unprocessed.",
             slotText(slot), ClsidDescription(slotText(slot)));
        slot = FindSlot(L"sfx");
    }
    plan.slot = slot;
    const std::wstring clsidName = FxClsidName(slot->pid), modesName = FxModesName(slot->pid);
    const auto curClsid = ReadValue(fxRead.get(), clsidName);
    const auto curModes = ReadValue(fxRead.get(), modesName);

    std::vector<Change>& changes = plan.changes;
    const std::wstring curText = curClsid ? ValueText(*curClsid) : L"";
    const bool alreadyOurs = curClsid && curClsid->type == REG_SZ && IsGibClsid(curText);
    const auto curGuid = ParseGuid(curText);
    const bool slotEmpty = curText.empty() || (curGuid && *curGuid == GUID_NULL);
    if (curClsid && !slotEmpty && !IsGibClsid(curText)) {
        if (!o.force) {
            Fail(L"the {} slot of this endpoint already holds {} ({}). Refusing to overwrite it; use another "
                 L"--slot or --force.",
                 slot->label, curText, ClsidDescription(curText));
            return kFail;
        }
        Warn(L"--force: replacing {} ({}) in the {} slot", curText, ClsidDescription(curText), slot->label);
    }
    if (!alreadyOurs)
        changes.push_back({L"FxProperties", clsidName, curClsid, SzValue(kApoClsid),
                           std::format(L"{} slot = gibAudio", slot->label)});

    // Replacing Equalizer APO: it also sits in the other slot (SFX + MFX) and would keep
    // applying its config there. Park that entry too (backed up; uninstall restores it).
    if (o.force && curClsid && !slotEmpty && ClsidDescription(curText).find(L"EqualizerAPO") != std::wstring::npos) {
        for (const auto& other : kSlots) {
            if (other.pid == slot->pid) continue;
            const std::wstring name = FxClsidName(other.pid);
            const auto v = ReadValue(fxRead.get(), name);
            if (!v || v->type != REG_SZ) continue;
            const std::wstring t = ValueText(*v);
            if (ClsidDescription(t).find(L"EqualizerAPO") == std::wstring::npos) continue;
            Warn(L"--force: also parking EqualizerAPO in the {} slot ({}) so the EQ isn't applied twice", other.label, t);
            changes.push_back({L"FxProperties", name, v, SzValue(L"{00000000-0000-0000-0000-000000000000}"),
                               std::format(L"{} slot = none (was EqualizerAPO)", other.label)});
        }
    }

    std::vector<std::wstring> modes;
    if (curModes && curModes->type == REG_MULTI_SZ) modes = MultiSz(curModes->data);
    else if (curModes && curModes->type == REG_SZ) modes = {BytesToString(curModes->data)};
    if (std::none_of(modes.begin(), modes.end(), [](const std::wstring& m) { return IEquals(m, kModeDefault); })) {
        modes.push_back(kModeDefault);
        changes.push_back({L"FxProperties", modesName, curModes, MultiSzValue(modes),
                           std::format(L"{} processing modes += DEFAULT", slot->label)});
    }

    // gibAudio in another slot of this endpoint (older versions put mics in SFX): take it out
    // there, or the voice would be processed twice. Back to what was there before gibAudio.
    for (const auto& other : kSlots) {
        if (other.pid == slot->pid) continue;
        const std::wstring name = FxClsidName(other.pid);
        const auto v = ReadValue(fxRead.get(), name);
        if (!v || !HasGib(*v)) continue;
        RegValue after{};   // absent marker: delete the value
        if (v->type == REG_MULTI_SZ) {
            auto items = MultiSz(v->data);
            std::erase_if(items, [](const std::wstring& x) { return IsGibClsid(x); });
            if (!items.empty()) after = MultiSzValue(items);
        } else {
            RegKey bk;
            if (OpenRead(HKEY_LOCAL_MACHINE, BackupPath(ep.guid) + L"\\FxProperties", bk) == ERROR_SUCCESS)
                if (const auto orig = ReadValue(bk.get(), name); orig && !HasGib(*orig)) after = *orig;
        }
        changes.push_back({L"FxProperties", name, v, after, std::format(L"{} slot: gibAudio moved to {}", other.label, slot->label)});
    }

    const auto fxDisabled = ReadValue(propRead.get(), kPkeyFxDisabled);
    if (AsDword(fxDisabled).value_or(0) == 1)
        changes.push_back({L"Properties", kPkeyFxDisabled, fxDisabled, DwordValue(0),
                           L"audio enhancements were DISABLED on this endpoint: enabling them"});

    // --- advisories
    for (const auto& f : allFx) {
        if (f.pid == slot->pid + 8 && !MultiSz(f.value.data).empty())
            Warn(L"this endpoint has a {} list ({}); Windows may use that list instead of the single {} CLSID",
                 FxPidLabel(f.pid), ValueText(f.value), slot->label);
        if ((f.pid == 1 || f.pid == 2) && !HasGib(f.value))
            Warn(L"this endpoint also has a legacy {} effect ({}). Windows runs either the legacy (LFX/GFX) or "
                 L"the modern (SFX/MFX/EFX) effects of an endpoint, so it may stop running.",
                 FxPidLabel(f.pid), ValueText(f.value));
    }
    return kOk;
}

// Writes one planned value; the absent marker deletes it.
LONG PutValue(HKEY k, const std::wstring& name, const RegValue& v) {
    if (!IsAbsentMarker(v)) return WriteValue(k, name, v);
    const LONG r = RegDeleteValueW(k, name.c_str());
    return r == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : r;
}

int CmdInstall(const Options& o) {
    if (!o.dryRun && !IsElevated()) return NeedAdmin(L"install");
    if (o.endpoint.empty()) {
        Fail(L"install needs an endpoint GUID (see 'list')");
        return kUsage;
    }
    if (!o.slot.empty() && !FindSlot(o.slot)) {
        Fail(L"--slot must be efx, sfx or mfx (got '{}')", o.slot);
        return kUsage;
    }
    const auto ep = ResolveEndpoint(o.endpoint);
    if (!ep) return kFail;

    Out(L"Endpoint: {} {}  {}", FlowName(ep->flow), ep->guid, ep->Display());
    if (ep->flow == Flow::Render) Out(L"note: this is a RENDER (playback) endpoint.");
    if (!ep->Active()) Warn(L"the endpoint is {}, not active", DeviceStateName(ep->state));

    // --- DLL source
    const std::wstring src = SourceDll(o), dst = InstalledDll();
    const bool haveSrc = FileExists(src), haveDst = FileExists(dst);
    const bool copy = haveSrc && !SamePath(src, dst);
    if (!haveSrc && !haveDst) {
        Fail(L"{} not found (and nothing installed at {})", src, dst);
        return kFail;
    }
    if (!haveSrc && !o.dll.empty()) {
        Fail(L"--dll {} not found", src);
        return kFail;
    }
    if (!haveSrc) Warn(L"{} not found; keeping the installed {}", src, dst);

    EndpointPlan plan;
    if (const int pr = PlanEndpoint(o, *ep, plan); pr != kOk) return pr;
    const SlotDef* slot = plan.slot;
    const std::vector<Change>& changes = plan.changes;
    const bool fxExists = plan.fxExists;
    const std::wstring epPath = ep->KeyPath();

    const auto dg = ReadProtectedAudioDG();
    const bool dgOk = AsDword(dg).value_or(0) == 1;
    const bool setDg = !dgOk && o.allowUnsigned;
    if (!dgOk && !o.allowUnsigned)
        Warn(L"HKLM\\{}\\{} is {}; an unsigned APO will not load. Re-run with --allow-unsigned to set it to 1.",
             kAudioPolicyKey, kDisableProtectedAudioDG, Describe(dg));

    // --- plan
    Out(L"Plan:");
    if (copy) Out(L"  copy {} -> {}", src, dst);
    Out(L"  DllRegisterServer on {}", dst);
    Out(L"  create {}\\endpoints with Users/LOCAL SERVICE modify rights", DataDir());
    if (!fxExists) Out(L"  create FxProperties key under HKLM\\{}", epPath);
    for (const auto& c : changes)
        Out(L"  {}: {}\\{}  {} -> {}", c.what, c.sub, c.name, Describe(c.before), IsAbsentMarker(c.after) ? L"(deleted)" : ValueText(c.after));
    if (changes.empty()) Out(L"  (endpoint registry already configured)");
    if (setDg) Out(L"  set HKLM\\{}\\{} = 1", kAudioPolicyKey, kDisableProtectedAudioDG);
    Out(L"  restart Audiosrv{}", o.fullRestart ? L" and AudioEndpointBuilder" : L"");
    if (o.dryRun) {
        Out(L"Dry run: nothing was changed.");
        return kOk;
    }

    // --- preflight: privileged access to the endpoint (creates FxProperties if missing).
    if (!EnableBackupRestorePrivileges()) return kFail;
    RegKey epW, fxW, propW;
    bool fxCreated = false;
    LONG r = OpenPrivileged(HKEY_LOCAL_MACHINE, epPath, epW);
    if (r == ERROR_SUCCESS) r = OpenPrivileged(epW.get(), L"FxProperties", fxW, &fxCreated);
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot open/create HKLM\\{}\\FxProperties with backup/restore privileges: {}\n"
             L"       The key's ACL did not yield to SeRestorePrivilege on this system. Nothing was changed.\n"
             L"       Workarounds: run this tool as SYSTEM/TrustedInstaller, or install via an INF.",
             epPath, ErrText(r));
        return kFail;
    }
    if (fxCreated) Out(L"Created HKLM\\{}\\FxProperties.", epPath);
    const bool needProps = std::any_of(changes.begin(), changes.end(), [](const Change& c) { return c.sub == L"Properties"; });
    if (needProps) {
        r = OpenPrivileged(epW.get(), L"Properties", propW);
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot open HKLM\\{}\\Properties for writing: {}", epPath, ErrText(r));
            return kFail;
        }
    }

    // 1. backup
    if (!WriteBackup(*ep, changes, !fxExists)) return kFail;
    if (setDg && !BackupProtectedAudioDG(dg)) return kFail;

    // 2. stop the audio service
    ServiceSession svc;
    if (!svc.Stop(L"Audiosrv")) return kFail;
    if (o.fullRestart && !svc.Stop(L"AudioEndpointBuilder")) return kFail;
    const uint64_t logFrom = ApoLogSize();

    // 3. DLL, registration, data dirs, FxProperties
    if (copy) {
        WaitForDllRelease(svc, dst);
        if (!PlaceDll(src, dst)) return kFail;
        Out(L"Copied {} -> {}", src, dst);
    }
    if (!RegisterInstalledDll(dst)) return kFail;
    if (!EnsureDataDirs()) return kFail;

    bool ok = true;
    for (const auto& c : changes) {
        const HKEY k = c.sub == L"Properties" ? propW.get() : fxW.get();
        r = PutValue(k, c.name, c.after);
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot write {}\\{}: {} (the backup is kept: 'uninstall {}' restores it)", c.sub, c.name,
                 ErrText(r), ep->guid);
            ok = false;
            break;
        }
    }
    if (ok && setDg) {
        RegKey k;
        r = OpenAudioPolicyForWrite(k);
        if (r == ERROR_SUCCESS) r = WriteValue(k.get(), kDisableProtectedAudioDG, DwordValue(1));
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot set {}: {}", kDisableProtectedAudioDG, ErrText(r));
            ok = false;
        }
    }

    // 4. start the audio service
    if (!svc.RestartAll()) ok = false;
    if (!ok) return kFail;

    // 5. report
    Out(L"");
    Out(L"Installed gibAudio into the {} slot of {} {}.", slot->label, ep->guid, ep->Display());
    for (const auto& c : changes)
        Out(L"  changed {}: {} -> {}", c.name, Describe(c.before), IsAbsentMarker(c.after) ? L"(deleted)" : ValueText(c.after));
    for (const auto& c : changes)
        if (c.sub == L"Properties") Out(L"  NOTE: audio enhancements had been disabled on this endpoint; they are now enabled.");
    if (setDg) Out(L"  set {} = 1 (was {}).", kDisableProtectedAudioDG, Describe(dg));
    if (ep->flow == Flow::Capture && slot->pid == 7 && o.slot.empty()) {
        const LoadCheck lc = CheckCaptureEffect(*ep, logFrom);
        if (lc == LoadCheck::NotLoaded) {
            Warn(L"Windows did not start the effect in this mic's EFX slot (the driver doesn't run endpoint effects). "
                 L"Moving it to the SFX slot; apps that open the mic in raw mode (Discord) will get it unprocessed.");
            Options one = o;
            one.slot = L"sfx";
            one.dll = dst;
            return CmdInstall(one);
        }
        if (lc == LoadCheck::Loaded) Out(L"Checked: the effect runs on this mic, for every app (raw streams too).");
        else Out(L"Could not open the mic to check that the effect runs (another app may hold it exclusively).");
    }
    Out(L"Apps that had the device open (Voicemeeter, Discord, games) may need to reopen it.");
    return kOk;
}

// ------------------------------------------------------------------ uninstall

// Removes any remaining gibAudio CLSID from an endpoint's FX values (used when there is no
// backup, or the backup does not cover a slot). Returns 0 if there was nothing to remove,
// 1 on success, -1 on failure.
int StripGib(const Endpoint& ep, bool noBackup) {
    RegKey fxRead;
    if (OpenRead(HKEY_LOCAL_MACHINE, ep.KeyPath() + L"\\FxProperties", fxRead) != ERROR_SUCCESS) return 0;
    const auto values = ReadFxClsids(fxRead.get());
    if (std::none_of(values.begin(), values.end(), [](const FxValue& f) { return HasGib(f.value); })) return 0;
    RegKey fx;
    const LONG r = OpenPrivileged(HKEY_LOCAL_MACHINE, ep.KeyPath() + L"\\FxProperties", fx);
    if (r != ERROR_SUCCESS) {
        Fail(L"cannot open FxProperties of {} for writing: {}", ep.guid, ErrText(r));
        return -1;
    }
    bool ok = true;
    for (const auto& f : values) {
        if (!HasGib(f.value)) continue;
        LONG w = ERROR_SUCCESS;
        if (f.value.type == REG_MULTI_SZ) {
            auto items = MultiSz(f.value.data);
            std::erase_if(items, [](const std::wstring& s) { return IsGibClsid(s); });
            w = items.empty() ? RegDeleteValueW(fx.get(), f.name.c_str()) : WriteValue(fx.get(), f.name, MultiSzValue(items));
        } else {
            w = RegDeleteValueW(fx.get(), f.name.c_str());
        }
        if (w != ERROR_SUCCESS) {
            Fail(L"cannot update {}: {}", f.name, ErrText(w));
            ok = false;
        } else {
            Out(L"  removed gibAudio from {} ({})", FxPidLabel(f.pid), f.name);
        }
    }
    if (noBackup) Warn(L"no backup for {}: removed gibAudio, other values left as they are", ep.guid);
    return ok ? 1 : -1;
}

bool RestoreEndpoint(const std::wstring& guid) {
    RegKey bk;
    const bool hasBackup = OpenRead(HKEY_LOCAL_MACHINE, BackupPath(guid), bk) == ERROR_SUCCESS;
    std::optional<Flow> hint;
    if (hasBackup) {
        const auto flow = ReadString(bk.get(), L"Flow");
        if (flow && IEquals(*flow, L"Render")) hint = Flow::Render;
        else if (flow && IEquals(*flow, L"Capture")) hint = Flow::Capture;
    }
    auto ep = FindEndpoint(guid, hint);
    if (!ep && hint) ep = FindEndpoint(guid, std::nullopt);

    if (!ep) {
        if (!hasBackup) {
            Fail(L"no endpoint {} and no gibAudio backup for it", guid);
            return false;
        }
        Warn(L"endpoint {} no longer exists; dropping its backup", guid);
        bk.Close();
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, BackupPath(guid).c_str());
        return true;
    }
    Out(L"Restoring {} {}  {}", FlowName(ep->flow), ep->guid, ep->Display());
    if (!hasBackup) {
        const int s = StripGib(*ep, true);
        if (s == 0) Fail(L"gibAudio is not installed on {} (no backup, no gibAudio CLSID in FxProperties)", guid);
        return s > 0;
    }

    bool ok = true;
    std::vector<int> skippedPids;
    for (const wchar_t* sub : {L"FxProperties", L"Properties"}) {
        RegKey bsub;
        if (OpenRead(bk.get(), sub, bsub) != ERROR_SUCCESS) continue;
        auto names = ValueNames(bsub.get());
        // CLSID values first so a skipped slot can also skip its processing-mode value.
        std::stable_partition(names.begin(), names.end(),
                              [](const std::wstring& n) { return StartsWithI(n, kFxClsidPrefix); });
        if (names.empty()) continue;
        RegKey target;
        const LONG r = OpenPrivileged(HKEY_LOCAL_MACHINE, ep->KeyPath() + L"\\" + sub, target);
        if (r != ERROR_SUCCESS) {
            Fail(L"cannot open {}\\{} for writing: {}", ep->guid, sub, ErrText(r));
            ok = false;
            continue;
        }
        for (const auto& n : names) {
            const auto orig = ReadValue(bsub.get(), n);
            if (!orig) continue;
            const auto cur = ReadValue(target.get(), n);
            const bool isClsid = StartsWithI(n, kFxClsidPrefix), isModes = StartsWithI(n, kFxModesPrefix);
            const size_t plen = std::wcslen(isClsid ? kFxClsidPrefix : kFxModesPrefix);
            const int pid = (isClsid || isModes) ? static_cast<int>(std::wcstol(n.c_str() + plen, nullptr, 10)) : 0;
            if (isClsid && cur && !HasGib(*cur) && ValueText(*cur) != ValueText(*orig)) {
                Warn(L"{} now holds {} (not gibAudio); leaving it alone", n, ValueText(*cur));
                skippedPids.push_back(pid);
                continue;
            }
            if (isModes && std::find(skippedPids.begin(), skippedPids.end(), pid) != skippedPids.end()) continue;
            LONG w;
            if (IsAbsentMarker(*orig)) {
                w = RegDeleteValueW(target.get(), n.c_str());
                if (w == ERROR_FILE_NOT_FOUND) w = ERROR_SUCCESS;
            } else {
                w = WriteValue(target.get(), n, *orig);
            }
            if (w != ERROR_SUCCESS) {
                Fail(L"cannot restore {}\\{}: {}", sub, n, ErrText(w));
                ok = false;
            } else {
                Out(L"  {}: {} -> {}", n, Describe(cur), IsAbsentMarker(*orig) ? L"(deleted)" : ValueText(*orig));
            }
        }
    }

    // gibAudio in a slot the backup does not cover (e.g. it was already there): remove it.
    if (ok && StripGib(*ep, false) < 0) ok = false;

    // Remove an FxProperties key we created, if it is empty again.
    if (ok && AsDword(ReadValue(bk.get(), L"FxPropertiesCreated")).value_or(0) == 1) {
        RegKey fx;
        DWORD subkeys = 0, values = 0;
        if (OpenPrivileged(HKEY_LOCAL_MACHINE, ep->KeyPath() + L"\\FxProperties", fx) == ERROR_SUCCESS &&
            RegQueryInfoKeyW(fx.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr,
                             nullptr, nullptr, nullptr) == ERROR_SUCCESS &&
            subkeys == 0 && values == 0) {
            if (DeleteKeyByHandle(fx.get())) Out(L"  removed the empty FxProperties key created by install");
        }
    }

    if (ok) {
        bk.Close();
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, BackupPath(guid).c_str());
    } else {
        Warn(L"backup HKLM\\{} kept because the restore was incomplete", BackupPath(guid));
    }
    return ok;
}

bool RemoveInstalledDll() {
    const std::wstring dll = InstalledDll();
    bool ok = true;
    if (FileExists(dll)) {
        if (CallRegistrationExport(dll, "DllUnregisterServer", L"DllUnregisterServer"))
            Out(L"Unregistered {} (DllUnregisterServer).", dll);
        else ok = false;
    }
    // Belt and braces (also covers a DLL that is already gone).
    for (const std::wstring& k : {std::wstring(kClsidKey) + kApoClsid, std::wstring(kApoRegKey) + kApoClsid}) {
        if (KeyExists(HKEY_LOCAL_MACHINE, k)) {
            const LONG r = RegDeleteTreeW(HKEY_LOCAL_MACHINE, k.c_str());
            if (r == ERROR_SUCCESS) Out(L"Deleted leftover HKLM\\{}", k);
            else Warn(L"cannot delete HKLM\\{}: {}", k, ErrText(r));
        }
    }
    if (FileExists(dll)) {
        WaitUnlocked(dll, 5000);
        if (DeleteFileW(dll.c_str())) {
            Out(L"Deleted {}", dll);
        } else {
            const DWORD e = GetLastError();
            if (MoveFileExW(dll.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
                Warn(L"{} is in use ({}); it will be deleted at the next reboot", dll, ErrText(e));
            else {
                Fail(L"cannot delete {}: {}", dll, ErrText(e));
                ok = false;
            }
        }
    }
    CleanStaleDllCopies();
    RemoveDirectoryW(InstallDir().c_str());  // only succeeds if empty
    return ok;
}

int CmdUninstall(const Options& o) {
    if (!IsElevated()) return NeedAdmin(L"uninstall");
    if (o.all == !o.endpoint.empty()) {
        Fail(L"uninstall needs either an endpoint GUID or --all");
        return kUsage;
    }
    std::vector<std::wstring> targets;
    if (o.all) {
        targets = BackedUpEndpoints();
        for (const auto& e : AllEndpoints())
            if (EndpointHasGib(e) && std::find(targets.begin(), targets.end(), e.guid) == targets.end())
                targets.push_back(e.guid);
    } else {
        std::optional<Flow> hint;
        const auto g = ParseEndpointArg(o.endpoint, hint);
        if (!g) {
            Fail(L"'{}' is not an endpoint GUID or MMDevice id", o.endpoint);
            return kUsage;
        }
        const std::wstring guid = GuidText(*g);
        const auto ep = FindEndpoint(guid, hint);
        if (!KeyExists(HKEY_LOCAL_MACHINE, BackupPath(guid)) && !(ep && EndpointHasGib(*ep))) {
            Fail(L"gibAudio is not installed on {} (no backup, no gibAudio CLSID in FxProperties)", guid);
            return kFail;
        }
        targets.push_back(guid);
    }
    if (!EnableBackupRestorePrivileges()) return kFail;

    ServiceSession svc;
    if (!svc.Stop(L"Audiosrv")) return kFail;
    if (o.fullRestart && !svc.Stop(L"AudioEndpointBuilder")) return kFail;

    bool ok = true;
    if (targets.empty()) Out(L"No endpoint has gibAudio or a gibAudio backup.");
    for (const auto& g : targets) ok &= RestoreEndpoint(g);

    if (o.all) {
        const auto remaining = BackedUpEndpoints();
        const auto eps = AllEndpoints();
        const bool inUse = std::any_of(eps.begin(), eps.end(), [](const Endpoint& e) { return EndpointHasGib(e); });
        if (remaining.empty() && !inUse) {
            WaitForDllRelease(svc, InstalledDll());
            ok &= RemoveInstalledDll();
            ok &= RestoreProtectedAudioDG();
            RegDeleteTreeW(HKEY_LOCAL_MACHINE, kGlobalBackupKey);
            RegDeleteTreeW(HKEY_LOCAL_MACHINE, kBackupKey);
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kGibKey, KEY_WOW64_64KEY, 0);  // only if empty
            Out(L"Left {} in place (user settings).", DataDir());
        } else {
            Warn(L"gibAudio is still referenced ({} backup(s) left); keeping the installed DLL", remaining.size());
            ok = false;
        }
    }
    if (!svc.RestartAll()) ok = false;
    Out(L"{}", ok ? L"Uninstall complete." : L"Uninstall finished with errors.");
    return ok ? kOk : kFail;
}

// ------------------------------------------------------------------ update

int CmdUpdate(const Options& o) {
    if (!IsElevated()) return NeedAdmin(L"update");
    const std::wstring src = SourceDll(o), dst = InstalledDll();
    if (!FileExists(dst)) {
        Fail(L"{} is not installed; use 'install <endpoint>' first", dst);
        return kFail;
    }
    if (!FileExists(src)) {
        Fail(L"{} not found", src);
        return kFail;
    }
    if (SamePath(src, dst)) {
        Fail(L"source and installed DLL are the same file");
        return kFail;
    }
    const FileInfo before = GetFileInfo(dst);
    Out(L"Installed: {}", FileInfoText(before));
    Out(L"New:       {}", FileInfoText(GetFileInfo(src)));

    // Mics installed by older versions sit in the SFX slot, which raw streams (Discord) skip:
    // move them to the EFX slot in the same audio restart.
    struct Move {
        Endpoint ep;
        EndpointPlan plan;
    };
    std::vector<Move> moves;
    for (const auto& e : AllEndpoints()) {
        if (e.flow != Flow::Capture || !EndpointHasGib(e)) continue;
        Options one = o;
        one.slot.clear();
        one.force = false;
        EndpointPlan p;
        if (PlanEndpoint(one, e, p) != kOk || p.slot->pid != 7 || p.changes.empty()) continue;
        moves.push_back({e, std::move(p)});
    }
    if (!moves.empty() && !EnableBackupRestorePrivileges()) return kFail;
    std::erase_if(moves, [](const Move& m) {
        RegKey epW, fxW;
        LONG r = OpenPrivileged(HKEY_LOCAL_MACHINE, m.ep.KeyPath(), epW);
        if (r == ERROR_SUCCESS) r = OpenPrivileged(epW.get(), L"FxProperties", fxW);
        if (r != ERROR_SUCCESS || !WriteBackup(m.ep, m.plan.changes, !m.plan.fxExists)) {
            Warn(L"mic {} {}: cannot move gibAudio to the EFX slot ({}); leaving it as it is", m.ep.guid, m.ep.Display(), ErrText(r));
            return true;
        }
        return false;
    });

    ServiceSession svc;
    if (!svc.Stop(L"Audiosrv")) return kFail;
    if (o.fullRestart && !svc.Stop(L"AudioEndpointBuilder")) return kFail;
    const uint64_t logFrom = ApoLogSize();
    WaitForDllRelease(svc, dst);
    if (!PlaceDll(src, dst)) return kFail;
    Out(L"Copied {} -> {}", src, dst);
    if (!RegisterInstalledDll(dst)) return kFail;
    if (!EnsureDataDirs()) return kFail;
    bool ok = true;
    for (const auto& m : moves) {
        RegKey epW, fxW, propW;
        LONG r = OpenPrivileged(HKEY_LOCAL_MACHINE, m.ep.KeyPath(), epW);
        if (r == ERROR_SUCCESS) r = OpenPrivileged(epW.get(), L"FxProperties", fxW);
        for (const auto& c : m.plan.changes) {
            if (r != ERROR_SUCCESS) break;
            if (c.sub == L"Properties" && !propW.get()) r = OpenPrivileged(epW.get(), L"Properties", propW);
            if (r == ERROR_SUCCESS) r = PutValue(c.sub == L"Properties" ? propW.get() : fxW.get(), c.name, c.after);
        }
        if (r != ERROR_SUCCESS) {
            Fail(L"mic {}: moving gibAudio to the EFX slot failed: {} ('uninstall {}' restores the backup)", m.ep.guid, ErrText(r), m.ep.guid);
            ok = false;
        } else {
            Out(L"Mic {} {}: gibAudio moved to the EFX slot (raw streams such as Discord's are processed now).", m.ep.guid, m.ep.Display());
        }
    }
    if (!svc.RestartAll()) return kFail;
    for (const auto& m : moves) {
        if (CheckCaptureEffect(m.ep, logFrom) != LoadCheck::NotLoaded) continue;
        Warn(L"mic {}: Windows did not start the effect in the EFX slot; moving it back to SFX", m.ep.guid);
        Options one = o;
        one.command = L"install";
        one.endpoint = m.ep.guid;
        one.slot = L"sfx";
        one.dll = dst;
        one.force = false;
        if (CmdInstall(one) != kOk) ok = false;
    }
    if (!ok) return kFail;
    Out(L"Updated {}: {}", dst, FileInfoText(GetFileInfo(dst)));
    return kOk;
}

}  // namespace

// The app's setup wizard: install on the mic and/or a playback device with one elevation.
int CmdSetup(const Options& o) {
    if (o.mic.empty() && o.playback.empty()) {
        Fail(L"setup needs --mic and/or --playback");
        return kUsage;
    }
    if (!o.dryRun && !IsElevated()) return NeedAdmin(L"setup");
    int rc = kOk;
    for (const bool mic : {true, false}) {
        const std::wstring& ep = mic ? o.mic : o.playback;
        if (ep.empty()) continue;
        Options one = o;
        one.command = L"install";
        one.endpoint = ep;
        one.force = mic ? o.micForce : o.playbackForce;
        Out(L"=== {} ===", mic ? L"mic" : L"playback");
        const int r = CmdInstall(one);
        Out(L"");
        if (r != kOk) rc = r;
    }
    return rc;
}

int wmain(int argc, wchar_t** argv) {
    Options o;
    if (!ParseArgs(argc, argv, o)) return kUsage;
    if (!o.log.empty()) {
        g_log = CreateFileW(o.log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (g_log == INVALID_HANDLE_VALUE) Warn(L"cannot open log file {}: {}", o.log, ErrText(GetLastError()));
    }
    int rc = kUsage;
    if (o.help || o.command.empty() || o.command == L"help") {
        PrintUsage();
        rc = o.help || o.command == L"help" ? kOk : kUsage;
    } else if (o.command == L"list") rc = CmdList(o);
    else if (o.command == L"status") rc = CmdStatus(o);
    else if (o.command == L"install") rc = CmdInstall(o);
    else if (o.command == L"uninstall") rc = CmdUninstall(o);
    else if (o.command == L"update") rc = CmdUpdate(o);
    else if (o.command == L"setup") rc = CmdSetup(o);
    else {
        Fail(L"unknown command '{}'", o.command);
        PrintUsage();
    }
    if (g_log != INVALID_HANDLE_VALUE) CloseHandle(g_log);
    return rc;
}
