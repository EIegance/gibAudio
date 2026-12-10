#include "host/ApoClient.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cstring>

namespace gib {

namespace {

constexpr wchar_t kApoClsid[] = L"{9A7A9FF5-8578-4AB4-9608-59105AE95B23}";
constexpr wchar_t kFxKey[] = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}";

std::wstring readStr(HKEY key, const std::wstring& name) {
    wchar_t buf[512];
    DWORD size = sizeof(buf), type = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) != ERROR_SUCCESS ||
        type != REG_SZ)
        return {};
    buf[std::min<size_t>(size / sizeof(wchar_t), 511)] = 0;
    return buf;
}

uint32_t hashBytes(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
    return h;
}

} // namespace

std::vector<ApoEndpoint> findApoEndpoints() {
    std::vector<ApoEndpoint> out;
    static const struct { int id; const wchar_t* name; } kSlots[] = {{7, L"EFX"}, {5, L"SFX"}, {6, L"MFX"}, {1, L"LFX"}, {2, L"GFX"}};
    for (const bool capture : {true, false}) {
        const std::wstring root = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\") +
                                  (capture ? L"Capture" : L"Render");
        HKEY hroot = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, root.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &hroot) != ERROR_SUCCESS) continue;
        wchar_t sub[128];
        for (DWORD i = 0;; ++i) {
            DWORD len = 128;
            if (RegEnumKeyExW(hroot, i, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY fx = nullptr;
            if (RegOpenKeyExW(hroot, (std::wstring(sub) + L"\\FxProperties").c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &fx) !=
                ERROR_SUCCESS)
                continue;
            for (auto& s : kSlots) {
                if (_wcsicmp(readStr(fx, std::wstring(kFxKey) + L"," + std::to_wstring(s.id)).c_str(), kApoClsid) != 0) continue;
                ApoEndpoint e;
                e.guid = endpointGuid(sub);
                e.capture = capture;
                e.slot = s.name;
                HKEY props = nullptr;
                if (RegOpenKeyExW(hroot, (std::wstring(sub) + L"\\Properties").c_str(), 0, KEY_READ | KEY_WOW64_64KEY,
                                  &props) == ERROR_SUCCESS) {
                    const std::wstring dev = readStr(props, L"{a45c254e-df1c-4efd-8020-67d146a850e0},2");
                    const std::wstring itf = readStr(props, L"{b3f8fa53-0004-438e-9003-51a46e139bfc},6");
                    e.name = itf.empty() ? dev : dev + L" (" + itf + L")";
                    RegCloseKey(props);
                }
                out.push_back(e);
                break;
            }
            RegCloseKey(fx);
        }
        RegCloseKey(hroot);
    }
    return out;
}

bool ApoLink::connect(const std::wstring& guid) {
    const std::wstring g = endpointGuid(guid);
    if (g != guid_) setMonitor(false);
    guid_ = g;
    lastHash_ = 0;   // push the UI's params on the next publish()
    return section_.open(guid_);
}

void ApoLink::setMonitor(bool on) {
    if (!on || guid_.empty()) {
        if (auto* ac = static_cast<IAudioClient*>(client_)) {
            ac->Stop();
            ac->Release();
        }
        if (auto* cc = static_cast<IAudioCaptureClient*>(capture_)) cc->Release();
        client_ = capture_ = nullptr;
        return;
    }
    if (capture_) return;
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioClient* ac = nullptr;
    IAudioCaptureClient* cc = nullptr;
    WAVEFORMATEX* wf = nullptr;
    const std::wstring id = L"{0.0.1.00000000}." + guid_;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) &&
        SUCCEEDED(en->GetDevice(id.c_str(), &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) && SUCCEEDED(ac->GetMixFormat(&wf)) &&
        SUCCEEDED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000 /* 100 ms */, 0, wf, nullptr)) &&
        SUCCEEDED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc)) && SUCCEEDED(ac->Start())) {
        client_ = ac;
        capture_ = cc;
        ac = nullptr;
        cc = nullptr;
    }
    if (wf) CoTaskMemFree(wf);
    if (cc) cc->Release();
    if (ac) ac->Release();
    if (dev) dev->Release();
    if (en) en->Release();
}

void ApoLink::pump() {
    auto* cc = static_cast<IAudioCaptureClient*>(capture_);
    if (!cc) return;
    BYTE* data;
    UINT32 n;
    DWORD flags;
    for (int i = 0; i < 64 && cc->GetBuffer(&data, &n, &flags, nullptr, nullptr) == S_OK; ++i) cc->ReleaseBuffer(n);
}

bool ApoLink::processing() const {
    const SharedState* s = section_.state();
    return s && GetTickCount64() - s->apoBeatMs.load(std::memory_order_relaxed) < 500;
}

void ApoLink::publish(const VoiceParams& p) {
    if (guid_.empty()) return;
    const uint32_t h = hashBytes(&p, sizeof(p));
    const uint64_t now = GetTickCount64();
    if (h != lastHash_) {
        lastHash_ = h;
        if (SharedState* s = section_.state()) s->params.write(p);
        if (!dirty_) dirtySinceMs_ = now;
        dirty_ = true;
        pending_ = p;
    }
    if (dirty_ && now - dirtySinceMs_ > 1000) flush();
}

void ApoLink::flush() {
    if (!dirty_ || guid_.empty()) return;
    CreateDirectoryW(gibDataDir().c_str(), nullptr);
    CreateDirectoryW((gibDataDir() + L"\\endpoints").c_str(), nullptr);
    if (saveParamsFile(endpointParamsPath(guid_), pending_)) dirty_ = false;
    else dirtySinceMs_ = GetTickCount64();   // retry in a second (e.g. file briefly locked)
}

} // namespace gib
