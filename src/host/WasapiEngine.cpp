#include "host/WasapiEngine.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <ksmedia.h>
#include <initguid.h>   // defines PKEY_Device_FriendlyName in this TU
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

using Microsoft::WRL::ComPtr;

namespace gib {

namespace {

std::string toUtf8(const wchar_t* w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string hrText(const char* what, HRESULT hr) {
    char buf[160];
    const char* hint = "";
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) hint = " (device unplugged or disabled)";
    else if (hr == AUDCLNT_E_DEVICE_IN_USE) hint = " (device in exclusive use by another app)";
    else if (hr == E_ACCESSDENIED) hint = " (microphone access blocked in Windows privacy settings?)";
    std::snprintf(buf, sizeof(buf), "%s failed: 0x%08lX%s", what, (unsigned long)hr, hint);
    return buf;
}

std::string deviceName(IMMDevice* dev) {
    ComPtr<IPropertyStore> props;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &props))) return "?";
    PROPVARIANT v;
    PropVariantInit(&v);
    std::string name = "?";
    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) name = toUtf8(v.pwszVal);
    PropVariantClear(&v);
    return name;
}

bool isFloat32(const WAVEFORMATEX* f) {
    if (f->wBitsPerSample != 32) return false;
    if (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        return reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return false;
}

struct CoMem {   // CoTaskMem-owned WAVEFORMATEX
    WAVEFORMATEX* p = nullptr;
    ~CoMem() { CoTaskMemFree(p); }
};

// Low-latency shared-mode init via IAudioClient3; falls back to the classic path.
HRESULT initShared(IAudioClient* client, const WAVEFORMATEX* fmt, DWORD flags, bool allowLowLatency,
                   UINT32& periodFrames, bool& lowLatency) {
    lowLatency = false;
    ComPtr<IAudioClient3> c3;
    if (allowLowLatency && SUCCEEDED(client->QueryInterface(IID_PPV_ARGS(&c3)))) {
        UINT32 def = 0, fund = 0, mn = 0, mx = 0;
        if (SUCCEEDED(c3->GetSharedModeEnginePeriod(fmt, &def, &fund, &mn, &mx)) && mn > 0 &&
            SUCCEEDED(c3->InitializeSharedAudioStream(flags, mn, fmt, nullptr))) {
            periodFrames = mn;
            lowLatency = mn < def;
            return S_OK;
        }
    }
    HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, fmt, nullptr);
    if (FAILED(hr)) return hr;
    REFERENCE_TIME defPeriod = 0, minPeriod = 0;
    client->GetDevicePeriod(&defPeriod, &minPeriod);
    periodFrames = (UINT32)(defPeriod * fmt->nSamplesPerSec / 10000000);
    return S_OK;
}

} // namespace

std::vector<AudioDevice> listAudioDevices(bool capture) {
    std::vector<AudioDevice> out;
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return out;
    ComPtr<IMMDeviceCollection> col;
    if (FAILED(en->EnumAudioEndpoints(capture ? eCapture : eRender, DEVICE_STATE_ACTIVE, &col))) return out;
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(col->Item(i, &dev))) continue;
        LPWSTR id = nullptr;
        if (FAILED(dev->GetId(&id))) continue;
        out.push_back({id, deviceName(dev.Get())});
        CoTaskMemFree(id);
    }
    return out;
}

std::wstring defaultCaptureId() {
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return {};
    ComPtr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(eCapture, eCommunications, &dev))) return {};
    LPWSTR id = nullptr;
    if (FAILED(dev->GetId(&id))) return {};
    std::wstring s = id;
    CoTaskMemFree(id);
    return s;
}

std::wstring defaultRenderId() {
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return {};
    ComPtr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return {};
    LPWSTR id = nullptr;
    if (FAILED(dev->GetId(&id))) return {};
    std::wstring s = id;
    CoTaskMemFree(id);
    return s;
}

void WasapiEngine::start(const std::wstring& captureId, const std::wstring& renderId, AudioSource* demo) {
    stop();
    {
        std::lock_guard lk(mtx_);
        info_ = {};
    }
    underruns_ = overruns_ = glitches_ = 0;
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    running_ = true;
    thread_ = std::thread(&WasapiEngine::threadMain, this, captureId, renderId, demo);
}

void WasapiEngine::stop() {
    if (thread_.joinable()) {
        SetEvent(stopEvent_);
        thread_.join();
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    running_ = false;
}

EngineStatus WasapiEngine::status() const {
    EngineStatus s;
    {
        std::lock_guard lk(mtx_);
        s = info_;
    }
    s.running = running_;
    s.estLatencyMs = latencyMs_;
    s.underruns = underruns_;
    s.overruns = overruns_;
    s.glitches = glitches_;
    return s;
}

void WasapiEngine::fail(const std::string& e) {
    std::lock_guard lk(mtx_);
    info_.error = e;
}

void WasapiEngine::threadMain(std::wstring captureId, std::wstring renderId, AudioSource* demo) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    HANDLE capEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE renEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE demoTimer = nullptr;

    // Everything COM lives in this scope so it's released before CoUninitialize.
    [&] {
        ComPtr<IMMDeviceEnumerator> en;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        if (FAILED(hr)) return fail(hrText("MMDeviceEnumerator", hr));

        // ------------------------------------------------------------ capture
        ComPtr<IAudioClient> cap;
        ComPtr<IAudioCaptureClient> capClient;
        CoMem capFmt;
        UINT32 capPeriod = 480, fs = 48000, inCh = 2;
        bool lowLat = false;
        std::string capName = "Demo signal";
        if (!demo) {
            ComPtr<IMMDevice> dev;
            hr = captureId.empty() ? en->GetDefaultAudioEndpoint(eCapture, eCommunications, &dev)
                                   : en->GetDevice(captureId.c_str(), &dev);
            if (FAILED(hr)) return fail(hrText("Open input device", hr));
            capName = deviceName(dev.Get());
            if (FAILED(hr = dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &cap)) &&
                FAILED(hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &cap)))
                return fail(hrText("Activate input", hr));
            if (FAILED(hr = cap->GetMixFormat(&capFmt.p))) return fail(hrText("Input GetMixFormat", hr));
            if (!isFloat32(capFmt.p)) return fail("Input device mix format is not 32-bit float");
            hr = initShared(cap.Get(), capFmt.p, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, true, capPeriod, lowLat);
            if (FAILED(hr)) return fail(hrText("Initialize input", hr));
            cap->SetEventHandle(capEvent);
            if (FAILED(hr = cap->GetService(IID_PPV_ARGS(&capClient)))) return fail(hrText("Input capture client", hr));
            fs = capFmt.p->nSamplesPerSec;
            inCh = capFmt.p->nChannels;
        } else {
            demo->prepare(fs, (int)inCh);
            demoTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            LARGE_INTEGER due;
            due.QuadPart = -100000;   // 10 ms
            SetWaitableTimer(demoTimer, &due, 10, nullptr, nullptr, FALSE);
        }

        // ------------------------------------------------------------ render
        ComPtr<IAudioClient> ren;
        ComPtr<IAudioRenderClient> renClient;
        UINT32 renPeriod = 0, renBufFrames = 0, outCh = 0;
        std::string renName = "(none)";
        if (!renderId.empty()) {
            ComPtr<IMMDevice> dev;
            if (FAILED(hr = en->GetDevice(renderId.c_str(), &dev))) return fail(hrText("Open output device", hr));
            renName = deviceName(dev.Get());
            if (FAILED(hr = dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &ren)) &&
                FAILED(hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &ren)))
                return fail(hrText("Activate output", hr));
            CoMem mix;
            if (FAILED(hr = ren->GetMixFormat(&mix.p))) return fail(hrText("Output GetMixFormat", hr));
            outCh = mix.p->nChannels;
            bool dummy = false;
            if (mix.p->nSamplesPerSec == fs && isFloat32(mix.p)) {
                hr = initShared(ren.Get(), mix.p, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, true, renPeriod, dummy);
            } else {
                // Different rate: let Windows resample (adds a little latency).
                WAVEFORMATEXTENSIBLE f{};
                f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
                f.Format.nChannels = (WORD)outCh;
                f.Format.nSamplesPerSec = fs;
                f.Format.wBitsPerSample = 32;
                f.Format.nBlockAlign = (WORD)(4 * outCh);
                f.Format.nAvgBytesPerSec = fs * f.Format.nBlockAlign;
                f.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
                f.Samples.wValidBitsPerSample = 32;
                f.dwChannelMask = mix.p->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                                      ? reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix.p)->dwChannelMask
                                      : (outCh == 2 ? KSAUDIO_SPEAKER_STEREO : 0);
                f.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
                hr = ren->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                     AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                         AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                     200000, 0, &f.Format, nullptr);
                REFERENCE_TIME d = 0, m = 0;
                ren->GetDevicePeriod(&d, &m);
                renPeriod = (UINT32)(d * fs / 10000000);
            }
            if (FAILED(hr)) return fail(hrText("Initialize output", hr));
            ren->SetEventHandle(renEvent);
            ren->GetBufferSize(&renBufFrames);
            if (FAILED(hr = ren->GetService(IID_PPV_ARGS(&renClient)))) return fail(hrText("Output render client", hr));
        }

        {
            std::lock_guard lk(mtx_);
            info_.captureName = capName;
            info_.renderName = renName;
            info_.sampleRate = fs;
            info_.inChannels = inCh;
            info_.outChannels = outCh;
            info_.capturePeriodMs = 1000.0f * capPeriod / fs;
            info_.renderPeriodMs = renPeriod ? 1000.0f * renPeriod / fs : 0.0f;
            info_.lowLatencyCapture = lowLat;
        }

        // ------------------------------------------------------------ DSP
        auto chain = std::make_unique<VoiceChain>();
        chain->prepare(fs);
        VoiceParams params = defaultVoiceParams();
        uint32_t seq = 0;
        shared_->params.readIfChanged(params, seq);
        chain->setParams(params);
        shared_->tel.sampleRate = fs;

        // Mono FIFO between capture and render (sized for 1 s; normally holds < 1 period).
        std::vector<float> fifo(fs);
        uint64_t wr = 0, rd = 0;
        const uint64_t maxFill = 2ull * capPeriod + 2ull * renPeriod + fs / 200;
        std::vector<float> inBuf((size_t)std::max<UINT32>(capPeriod, 480) * 4 * inCh);
        std::vector<float> mono(inBuf.size());

        auto processFrames = [&](const float* in, UINT32 frames) {
            const bool vis = GetTickCount64() - shared_->uiHeartbeatMs.load(std::memory_order_relaxed) < 1000;
            SharedState* tel = vis ? shared_ : nullptr;
            const UINT32 chunk = (UINT32)(mono.size());
            for (UINT32 off = 0; off < frames; off += chunk) {
                const UINT32 n = std::min(chunk, frames - off);
                chain->process(in + (size_t)off * inCh, (int)inCh, mono.data(), 1, (int)n, tel);
                for (UINT32 i = 0; i < n; ++i) fifo[(wr + i) % fifo.size()] = mono[i];
                wr += n;
            }
            if (wr - rd > fifo.size()) rd = wr - fifo.size();
        };

        if (cap && FAILED(hr = cap->Start())) return fail(hrText("Start input", hr));
        if (ren) {
            // Pre-roll one period of silence so the first callback doesn't underrun.
            BYTE* d = nullptr;
            if (SUCCEEDED(renClient->GetBuffer(renPeriod, &d))) renClient->ReleaseBuffer(renPeriod, AUDCLNT_BUFFERFLAGS_SILENT);
            if (FAILED(hr = ren->Start())) return fail(hrText("Start output", hr));
        }

        HANDLE waits[3];
        DWORD nWaits = 0;
        waits[nWaits++] = stopEvent_;
        waits[nWaits++] = demo ? demoTimer : capEvent;
        if (ren) waits[nWaits++] = renEvent;
        std::vector<float> zeros;
        float latSmooth = 0.0f;

        for (;;) {
            const DWORD w = WaitForMultipleObjects(nWaits, waits, FALSE, 500);
            if (w == WAIT_OBJECT_0) break;

            if (shared_->params.readIfChanged(params, seq)) chain->setParams(params);
            chain->serviceControl(*shared_);

            // ---- input
            if (demo) {
                if (w == WAIT_OBJECT_0 + 1) {
                    const UINT32 frames = fs / 100;
                    demo->read(inBuf.data(), (int)frames);
                    processFrames(inBuf.data(), frames);
                }
            } else {
                UINT32 packet = 0;
                while (SUCCEEDED(hr = capClient->GetNextPacketSize(&packet)) && packet > 0) {
                    BYTE* data = nullptr;
                    UINT32 frames = 0;
                    DWORD flags = 0;
                    if (FAILED(hr = capClient->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                    if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++glitches_;
                    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                        if (zeros.size() < (size_t)frames * inCh) zeros.assign((size_t)frames * inCh, 0.0f);
                        processFrames(zeros.data(), frames);
                    } else {
                        processFrames(reinterpret_cast<const float*>(data), frames);
                    }
                    capClient->ReleaseBuffer(frames);
                }
                if (FAILED(hr)) return fail(hrText("Capture", hr));
            }

            // ---- output
            if (ren) {
                UINT32 padding = 0;
                if (FAILED(hr = ren->GetCurrentPadding(&padding))) return fail(hrText("Render", hr));
                uint64_t fill = wr - rd;
                if (fill > maxFill) {   // clock drift / stall: drop the backlog to keep latency low
                    rd = wr - (uint64_t)capPeriod;
                    fill = wr - rd;
                    ++overruns_;
                }
                const UINT32 space = renBufFrames - padding;
                UINT32 n = (UINT32)std::min<uint64_t>(space, fill);
                if (padding == 0 && n == 0 && space > 0) {
                    ++underruns_;
                    n = std::min(space, renPeriod);
                    BYTE* d = nullptr;
                    if (SUCCEEDED(renClient->GetBuffer(n, &d))) renClient->ReleaseBuffer(n, AUDCLNT_BUFFERFLAGS_SILENT);
                } else if (n > 0) {
                    BYTE* d = nullptr;
                    if (SUCCEEDED(hr = renClient->GetBuffer(n, &d))) {
                        float* o = reinterpret_cast<float*>(d);
                        for (UINT32 i = 0; i < n; ++i) {
                            const float v = fifo[(rd + i) % fifo.size()];
                            for (UINT32 c = 0; c < outCh; ++c) o[i * outCh + c] = v;
                        }
                        rd += n;
                        renClient->ReleaseBuffer(n, 0);
                    } else {
                        return fail(hrText("Render GetBuffer", hr));
                    }
                }
                const float lat = 1000.0f * ((float)capPeriod + (float)(padding + n) + (float)(wr - rd)) / fs +
                                  1000.0f * chain->latencySamples() / fs;
                latSmooth = latSmooth == 0.0f ? lat : 0.98f * latSmooth + 0.02f * lat;
            } else {
                rd = wr;
                latSmooth = 1000.0f * (capPeriod + chain->latencySamples()) / fs;
            }
            latencyMs_ = latSmooth;
            shared_->tel.latencyMs = 1000.0f * chain->latencySamples() / fs;
        }

        if (cap) cap->Stop();
        if (ren) ren->Stop();
    }();

    running_ = false;
    if (demoTimer) CloseHandle(demoTimer);
    CloseHandle(capEvent);
    CloseHandle(renEvent);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    CoUninitialize();
}

} // namespace gib
