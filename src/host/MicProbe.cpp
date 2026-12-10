#include "host/MicProbe.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gib {

void MicProbe::close() {
    for (auto& m : mics_) {
        if (auto* ac = static_cast<IAudioClient*>(m.client)) {
            ac->Stop();
            ac->Release();
        }
        if (auto* cc = static_cast<IAudioCaptureClient*>(m.capture)) cc->Release();
    }
    mics_.clear();
}

void MicProbe::open(const std::vector<std::wstring>& ids) {
    close();
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) {
        mics_.resize(ids.size());
        return;
    }
    for (const auto& id : ids) {
        Mic m;
        m.id = id;
        IMMDevice* dev = nullptr;
        IAudioClient* ac = nullptr;
        IAudioCaptureClient* cc = nullptr;
        WAVEFORMATEX* wf = nullptr;
        if (SUCCEEDED(en->GetDevice(id.c_str(), &dev)) && SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) &&
            SUCCEEDED(ac->GetMixFormat(&wf)) &&
            SUCCEEDED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000 /* 100 ms */, 0, wf, nullptr)) &&
            SUCCEEDED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc)) && SUCCEEDED(ac->Start())) {
            m.channels = wf->nChannels;
            m.bits = wf->wBitsPerSample;
            m.isFloat = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
            if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
                m.isFloat = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(wf)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            m.client = ac;
            m.capture = cc;
            ac = nullptr;
            cc = nullptr;
        }
        if (wf) CoTaskMemFree(wf);
        if (cc) cc->Release();
        if (ac) ac->Release();
        if (dev) dev->Release();
        mics_.push_back(m);
    }
    en->Release();
}

void MicProbe::pump(float dt) {
    for (auto& m : mics_) {
        auto* cc = static_cast<IAudioCaptureClient*>(m.capture);
        float pk[2] = {0.0f, 0.0f};
        if (cc) {
            BYTE* data;
            UINT32 n;
            DWORD flags;
            for (int k = 0; k < 64 && cc->GetBuffer(&data, &n, &flags, nullptr, nullptr) == S_OK; ++k) {
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data && m.channels > 0) {
                    for (UINT32 f = 0; f < n; ++f)
                        for (int c = 0; c < std::min(m.channels, 2); ++c) {
                            const size_t idx = (size_t)f * m.channels + c;
                            float v = 0.0f;
                            if (m.isFloat && m.bits == 32) v = reinterpret_cast<const float*>(data)[idx];
                            else if (m.bits == 16) v = reinterpret_cast<const int16_t*>(data)[idx] / 32768.0f;
                            else if (m.bits == 32) v = reinterpret_cast<const int32_t*>(data)[idx] / 2147483648.0f;
                            pk[c] = std::max(pk[c], std::fabs(v));
                        }
                }
                cc->ReleaseBuffer(n);
            }
            if (m.channels == 1) pk[1] = pk[0];
        }
        for (int c = 0; c < 2; ++c) {
            const float db = 20.0f * std::log10(std::max(pk[c], 1e-6f));
            m.db[c] = db > m.db[c] ? db : std::max(db, m.db[c] - 30.0f * dt);
            m.energy[c] += (pk[c] - m.energy[c]) * std::min(1.0f, dt * 0.7f);
        }
    }
}

float MicProbe::levelDb(int i, int c) const {
    return i >= 0 && i < (int)mics_.size() ? mics_[(size_t)i].db[c & 1] : -120.0f;
}
float MicProbe::energy(int i, int c) const {
    return i >= 0 && i < (int)mics_.size() ? mics_[(size_t)i].energy[c & 1] : 0.0f;
}
bool MicProbe::opened(int i) const { return i >= 0 && i < (int)mics_.size() && mics_[(size_t)i].capture != nullptr; }

} // namespace gib
