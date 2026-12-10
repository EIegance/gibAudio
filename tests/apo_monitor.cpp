// apo_monitor [seconds] [--set key=value ...]
// Lists endpoints with the gibAudio APO, connects to the first capture one and
// prints whether the APO is processing plus live levels (it opens the mic itself
// with WASAPI shared mode so the APO has something to process).
#include "engine/ParamsIO.h"
#include "host/ApoClient.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace gib;

int wmain(int argc, wchar_t** argv) {
    int seconds = argc > 1 ? _wtoi(argv[1]) : 5;
    if (seconds <= 0) seconds = 5;
    const auto eps = findApoEndpoints();
    if (eps.empty()) {
        std::printf("gibAudio APO is not installed on any endpoint.\n");
        return 2;
    }
    for (auto& e : eps) std::printf("%s %ls  %ls  [%ls]\n", e.capture ? "capture" : "render ", e.guid.c_str(), e.name.c_str(), e.slot.c_str());
    const ApoEndpoint* ep = nullptr;
    for (auto& e : eps) if (e.capture) { ep = &e; break; }
    if (!ep) return 2;

    // Record from the endpoint so audiodg runs the APO.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioClient* ac = nullptr;
    IAudioCaptureClient* cap = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    const std::wstring id = L"{0.0.1.00000000}." + ep->guid;
    if (en && SUCCEEDED(en->GetDevice(id.c_str(), &dev)) && SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac))) {
        WAVEFORMATEX* wf = nullptr;
        ac->GetMixFormat(&wf);
        const HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 200000, 0, wf, nullptr);
        std::printf("recording %u Hz %u ch: Initialize hr=0x%08lx\n",wf ? wf->nSamplesPerSec : 0, wf ? wf->nChannels : 0, (unsigned long)hr);
        if (SUCCEEDED(hr) && SUCCEEDED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cap)))
            ac->Start();
        CoTaskMemFree(wf);
    } else {
        std::printf("could not open %ls for recording\n", id.c_str());
    }

    ApoLink link;
    for (int i = 0; i < 20 && !link.connect(ep->guid); ++i) Sleep(100);
    if (!link.connected()) {
        std::printf("APO shared section not found: the APO did not load (check `gibAudioApoSetup status`).\n");
        return 1;
    }
    SharedState* s = link.state();
    VoiceParams p;
    uint32_t seq = 0;
    s->params.readIfChanged(p, seq);
    bool changed = false;
    for (int i = 2; i + 1 < argc; ++i)
        if (std::wstring(argv[i]) == L"--set") {
            char kv[512];
            WideCharToMultiByte(CP_UTF8, 0, argv[++i], -1, kv, sizeof(kv), nullptr, nullptr);
            deserializeParams(kv, p);
            changed = true;
        }
    if (changed) { link.publish(p); link.flush(); }
    uint32_t learnId = 0;   // --learn: request a noise-profile capture and follow its progress
    for (int i = 2; i < argc; ++i)
        if (std::wstring(argv[i]) == L"--learn") learnId = s->learnRequest.fetch_add(1) + 1;

    std::printf("connected: %ls\n", link.state() ? L"yes" : L"no");
    for (int t = 0; t < seconds * 4; ++t) {
        s->uiHeartbeatMs.store(GetTickCount64());
        if (cap) {   // drain the capture buffer
            BYTE* data; UINT32 n; DWORD flags;
            while (cap->GetBuffer(&data, &n, &flags, nullptr, nullptr) == S_OK) cap->ReleaseBuffer(n);
        }
        Sleep(250);
        HistoryEntry h[64];
        s->history.latest(h, 64);
        float in = -120, out = -120;
        for (auto& e : h) { in = std::max(in, e.inDb); out = std::max(out, e.outDb); }
        std::printf("processing=%d fs=%u ch=%u frames=%u  in %6.1f dB  out %6.1f dB  load %.3f%%  gate %s\n",
                    link.processing() ? 1 : 0, s->tel.sampleRate.load(), s->apoChannels.load(), s->apoMaxFrames.load(), in, out,
                    s->tel.totalLoad.load() * 100.0f, (h[63].flags & 1) ? "open" : "closed");
        if (learnId)
            std::printf("  learn %u: progress %.0f %%, done id %u\n", learnId, s->tel.learnProgress.load() * 100.0f, s->tel.learnDone.load());
    }
    if (ac) ac->Stop();
    if (cap) cap->Release();
    if (ac) ac->Release();
    if (dev) dev->Release();
    if (en) en->Release();
    return link.processing() ? 0 : 1;
}
