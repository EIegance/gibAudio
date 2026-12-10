#include "engine/PlaybackShared.h"
#include "engine/SharedSection.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <cstdio>
#include <new>

namespace gib {

std::wstring playbackParamsPath(const std::wstring& guid) {
    return gibDataDir() + L"\\playback\\" + endpointGuid(guid) + L".ini";
}

bool loadPlaybackFile(const std::wstring& path, PlaybackParams& p) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    PlaybackParams q = defaultPlaybackParams();
    if (!deserializePlayback(text, q)) return false;
    p = q;
    return true;
}

bool savePlaybackFile(const std::wstring& path, const PlaybackParams& p) {
    CreateDirectoryW(gibDataDir().c_str(), nullptr);
    CreateDirectoryW((gibDataDir() + L"\\playback").c_str(), nullptr);
    const std::string text = "# gibAudio playback EQ (written by the gibAudio UI)\n" + serializePlayback(p);
    const std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    fclose(f);
    if (!ok) return false;
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool isRenderEndpoint(const std::wstring& guid) {
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" + endpointGuid(guid);
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

// legacy: the pre-rename name an older, still-loaded APO uses (see SharedSection.cpp).
static std::wstring pbSectionName(const wchar_t* ns, const std::wstring& guid, bool legacy = false) {
    return std::wstring(ns) + (legacy ? L"\\GibAudioPb." : L"\\gibAudioPb.") + endpointGuid(guid);
}

bool PlaybackSection::map(void* h) {
    void* v = MapViewOfFile((HANDLE)h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(PlaybackShared));
    if (!v) {
        CloseHandle((HANDLE)h);
        return false;
    }
    handle_ = h;
    state_ = static_cast<PlaybackShared*>(v);
    return true;
}

bool PlaybackSection::create(const std::wstring& guid) {
    close();
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GRGW;;;AU)",
                                                         SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = nullptr;
    bool existed = false;
    for (const wchar_t* ns : {L"Global", L"Local"}) {
        name_ = pbSectionName(ns, guid);
        h = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, (DWORD)sizeof(PlaybackShared), name_.c_str());
        if (h) {
            existed = GetLastError() == ERROR_ALREADY_EXISTS;
            break;
        }
    }
    if (sd) LocalFree(sd);
    if (!h || !map(h)) return false;

    std::atomic_ref<uint32_t> magic(state_->magic);
    if (existed) {
        for (int i = 0; i < 200 && magic.load(std::memory_order_acquire) != PlaybackShared::kMagic; ++i) Sleep(1);
        if (magic.load(std::memory_order_acquire) == PlaybackShared::kMagic && state_->size == sizeof(PlaybackShared)) return true;
    }
    magic.store(0, std::memory_order_relaxed);
    new (state_) PlaybackShared();
    magic.store(0, std::memory_order_relaxed);
    PlaybackParams p = defaultPlaybackParams();
    loadPlaybackFile(playbackParamsPath(guid), p);
    state_->params.write(p);
    magic.store(PlaybackShared::kMagic, std::memory_order_release);
    created_ = true;
    return true;
}

bool PlaybackSection::open(const std::wstring& guid) {
    close();
    for (const bool legacy : {false, true})
    for (const wchar_t* ns : {L"Global", L"Local"}) {
        name_ = pbSectionName(ns, guid, legacy);
        HANDLE h = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name_.c_str());
        if (!h || !map(h)) continue;
        std::atomic_ref<uint32_t> magic(state_->magic);
        if (magic.load(std::memory_order_acquire) == PlaybackShared::kMagic && state_->size == sizeof(PlaybackShared)) return true;
        close();
    }
    return false;
}

void PlaybackSection::close() {
    if (state_) UnmapViewOfFile(state_);
    if (handle_) CloseHandle((HANDLE)handle_);
    state_ = nullptr;
    handle_ = nullptr;
    created_ = false;
}

} // namespace gib
