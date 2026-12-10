#include "engine/SharedSection.h"
#include "engine/ParamsIO.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#include <shlobj.h>

#include <atomic>
#include <cstdio>
#include <new>
#include <vector>

namespace gib {

std::wstring gibDataDir() {
    PWSTR pd = nullptr;
    std::wstring dir = L"C:\\ProgramData";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &pd))) dir = pd;
    CoTaskMemFree(pd);
    return dir + L"\\gibAudio";
}

std::wstring endpointGuid(const std::wstring& id) {
    // Full ids look like "{0.0.1.00000000}.{41789458-8f41-...}": take the last {...}.
    const size_t open = id.rfind(L'{');
    const size_t close = id.rfind(L'}');
    std::wstring g = (open != std::wstring::npos && close != std::wstring::npos && close > open)
                         ? id.substr(open, close - open + 1)
                         : L"{" + id + L"}";
    for (auto& c : g) c = (wchar_t)towlower(c);
    return g;
}

std::wstring endpointParamsPath(const std::wstring& guid) {
    return gibDataDir() + L"\\endpoints\\" + endpointGuid(guid) + L".ini";
}

bool loadParamsFile(const std::wstring& path, VoiceParams& p) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    VoiceParams q = defaultVoiceParams();
    deserializeParams(text, q);
    p = q;
    return true;
}

bool saveParamsFile(const std::wstring& path, const VoiceParams& p) {
    const std::string text = "# gibAudio APO parameters (written by the gibAudio UI)\n" + serializeParams(p);
    const std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    fclose(f);
    if (!ok) return false;
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

// legacy: the name before the rename to gibAudio, still used by an older APO that audiodg
// keeps loaded until the audio service restarts (open() falls back to it).
static std::wstring sectionName(const wchar_t* ns, const std::wstring& guid, bool legacy = false) {
    return std::wstring(ns) + (legacy ? L"\\GibAudio." : L"\\gibAudio.") + endpointGuid(guid);
}

bool SharedSection::map(void* h) {
    void* v = MapViewOfFile((HANDLE)h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(SharedState));
    if (!v) {
        CloseHandle((HANDLE)h);
        return false;
    }
    handle_ = h;
    state_ = static_cast<SharedState*>(v);
    return true;
}

bool SharedSection::create(const std::wstring& guid) {
    close();
    // SYSTEM, Administrators, LocalService: full. Authenticated users: map read/write.
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GRGW;;;AU)",
                                                         SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = nullptr;
    bool existed = false;
    for (const wchar_t* ns : {L"Global", L"Local"}) {
        name_ = sectionName(ns, guid);
        h = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, (DWORD)sizeof(SharedState),
                               name_.c_str());
        if (h) {
            existed = GetLastError() == ERROR_ALREADY_EXISTS;
            break;
        }
    }
    if (sd) LocalFree(sd);
    if (!h || !map(h)) return false;

    std::atomic_ref<uint32_t> magic(state_->magic);
    if (existed) {   // another instance may be initializing it right now
        for (int i = 0; i < 200 && magic.load(std::memory_order_acquire) != SharedState::kMagic; ++i) Sleep(1);
        if (magic.load(std::memory_order_acquire) == SharedState::kMagic && state_->size == sizeof(SharedState))
            return true;
    }
    // Fresh or incompatible: initialize, publish the magic last.
    magic.store(0, std::memory_order_relaxed);
    new (state_) SharedState();
    magic.store(0, std::memory_order_relaxed);
    VoiceParams p = defaultVoiceParams();
    loadParamsFile(endpointParamsPath(guid), p);
    state_->params.write(p);
    magic.store(SharedState::kMagic, std::memory_order_release);
    created_ = true;
    return true;
}

bool SharedSection::open(const std::wstring& guid) {
    close();
    for (const bool legacy : {false, true})
    for (const wchar_t* ns : {L"Global", L"Local"}) {
        name_ = sectionName(ns, guid, legacy);
        HANDLE h = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name_.c_str());
        if (!h || !map(h)) continue;
        std::atomic_ref<uint32_t> magic(state_->magic);
        if (magic.load(std::memory_order_acquire) == SharedState::kMagic && state_->size == sizeof(SharedState))
            return true;
        close();   // incompatible version
    }
    return false;
}

void SharedSection::close() {
    if (state_) UnmapViewOfFile(state_);
    if (handle_) CloseHandle((HANDLE)handle_);
    state_ = nullptr;
    handle_ = nullptr;
    created_ = false;
}

} // namespace gib
