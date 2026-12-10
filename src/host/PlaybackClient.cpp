#include "host/PlaybackClient.h"
#include "engine/SharedSection.h"
#include "host/WasapiEngine.h"

#include <windows.h>

#include <algorithm>

namespace gib {

namespace {

constexpr wchar_t kGibClsid[] = L"{9A7A9FF5-8578-4AB4-9608-59105AE95B23}";
constexpr wchar_t kFxKey[] = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}";

std::wstring readStr(HKEY key, const wchar_t* sub, const std::wstring& name) {
    wchar_t buf[512];
    DWORD size = sizeof(buf) - sizeof(wchar_t), type = 0;
    if (RegGetValueW(key, sub, name.empty() ? nullptr : name.c_str(), RRF_RT_REG_SZ, &type, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

bool isEqualizerApo(const std::wstring& clsid) {
    if (clsid.empty()) return false;
    const std::wstring key = L"SOFTWARE\\Classes\\CLSID\\" + clsid;
    std::wstring name = readStr(HKEY_LOCAL_MACHINE, key.c_str(), L"");
    for (auto& c : name) c = (wchar_t)towlower(c);
    return name.find(L"equalizerapo") != std::wstring::npos;
}

uint32_t hashBytes(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
    return h;
}

} // namespace

std::vector<PlaybackEndpoint> listPlaybackEndpoints() {
    std::vector<PlaybackEndpoint> out;
    static const struct { int id; const wchar_t* name; } kSlots[] = {{5, L"SFX"}, {6, L"MFX"}, {7, L"EFX"}, {1, L"LFX"}, {2, L"GFX"}};
    for (const auto& d : listAudioDevices(false)) {
        PlaybackEndpoint e;
        e.id = d.id;
        e.guid = endpointGuid(d.id);
        e.name = d.name;
        const std::wstring fx = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" + e.guid + L"\\FxProperties";
        for (auto& s : kSlots) {
            const std::wstring v = readStr(HKEY_LOCAL_MACHINE, fx.c_str(), std::wstring(kFxKey) + L"," + std::to_wstring(s.id));
            if (_wcsicmp(v.c_str(), kGibClsid) == 0 && e.gibSlot.empty()) e.gibSlot = s.name;
            else if (isEqualizerApo(v)) e.eapo = true;
        }
        out.push_back(std::move(e));
    }
    return out;
}

bool PbLink::connect(const std::wstring& guid) {
    setTarget(guid);
    lastHash_ = 0;   // push the UI's params on the next publish()
    return section_.open(guid_);
}

void PbLink::setTarget(const std::wstring& guid) {
    const std::wstring g = endpointGuid(guid);
    if (g == guid_) return;
    flush();
    section_.close();
    guid_ = g;
    lastHash_ = 0;
}

bool PbLink::processing() const {
    const PlaybackShared* s = section_.state();
    return s && GetTickCount64() - s->apoBeatMs.load(std::memory_order_relaxed) < 1000;
}

void PbLink::publish(const PlaybackParams& p) {
    if (guid_.empty()) return;
    if (PlaybackShared* s = section_.state()) s->uiHeartbeatMs.store(GetTickCount64(), std::memory_order_relaxed);
    const uint32_t h = hashBytes(&p, sizeof(p));
    const uint64_t now = GetTickCount64();
    if (h != lastHash_) {
        const bool first = lastHash_ == 0;
        lastHash_ = h;
        if (PlaybackShared* s = section_.state()) s->params.write(p);
        pending_ = p;
        if (!first) {   // connecting isn't a change worth writing to disk
            dirty_ = true;
            dirtySinceMs_ = now;
        }
    }
    if (dirty_ && now - dirtySinceMs_ > 1000) flush();
}

void PbLink::flush() {
    if (!dirty_ || guid_.empty()) return;
    dirty_ = false;
    savePlaybackFile(playbackParamsPath(guid_), pending_);
}

} // namespace gib
