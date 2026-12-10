// gibAudio - state shared between the audio thread and the UI.
//
// Everything here is trivially relocatable / address-free so the same struct can
// later live in a cross-process file mapping (APO in audiodg.exe <-> UI process).
// Rules: one writer per field group, no locks, no pointers.
#pragma once
#include "dsp/Params.h"
#include <atomic>
#include <cstring>

namespace gib {

enum ModuleId : int { kModInput = 0, kModDenoise, kModGate, kModAi, kModEq, kModComp, kModColor, kModOutput, kNumModules };

// Seqlock-protected parameter block. Single writer (UI), any number of readers.
struct ParamBlock {
    std::atomic<uint32_t> seq{0};
    VoiceParams params;

    void write(const VoiceParams& p) {
        const uint32_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&params, &p, sizeof(p));
        seq.store(s + 2, std::memory_order_release);
    }
    // Copies into out if a new, consistent version exists. Never blocks.
    bool readIfChanged(VoiceParams& out, uint32_t& lastSeq) const {
        const uint32_t s1 = seq.load(std::memory_order_acquire);
        if (s1 == lastSeq || (s1 & 1)) return false;
        VoiceParams tmp;
        std::memcpy(&tmp, &params, sizeof(tmp));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) != s1) return false;   // torn: try next block
        out = tmp;
        lastSeq = s1;
        return true;
    }
};

// Lock-free "latest samples" ring for the spectrum analyzers. Torn reads only
// affect visuals, never audio.
template <typename T, uint32_t N> struct LatestRing {
    static_assert((N & (N - 1)) == 0, "power of two");
    std::atomic<uint64_t> written{0};
    T data[N];

    void push(const T* x, int n) {
        uint64_t w = written.load(std::memory_order_relaxed);
        for (int i = 0; i < n; ++i) data[(w + i) & (N - 1)] = x[i];
        written.store(w + n, std::memory_order_release);
    }
    void push(const T& v) { push(&v, 1); }
    // Copies the newest n items (oldest first). Returns the total written count.
    uint64_t latest(T* dst, uint32_t n) const {
        const uint64_t w = written.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i) {
            const int64_t idx = (int64_t)w - (int64_t)n + (int64_t)i;
            dst[i] = idx >= 0 ? data[(uint64_t)idx & (N - 1)] : T{};
        }
        return w;
    }
    // Copies items in [from, written) up to max; returns how many were copied.
    uint32_t since(uint64_t& from, T* dst, uint32_t max) const {
        const uint64_t w = written.load(std::memory_order_acquire);
        if (w - from > N / 2) from = w - N / 2;   // fell behind: skip ahead
        uint32_t n = 0;
        while (from < w && n < max) dst[n++] = data[(from++) & (N - 1)];
        return n;
    }
};

// One entry per 32-sample sub-block (~1500/s at 48 kHz).
struct HistoryEntry {
    float inDb = -120;        // after the input stage (what the gate sees, before its HPF)
    float gateDetDb = -120;   // gate detector (after sidechain HPF)
    float gateGainDb = 0;
    float compInDb = -120;
    float compGrDb = 0;
    float outDb = -120;
    uint32_t flags = 0;       // bit0 gate open, bit1 downstream idle
};

constexpr uint32_t kScopeSize = 16384;
constexpr uint32_t kHistorySize = 16384;

struct Telemetry {
    std::atomic<uint32_t> sampleRate{0};
    std::atomic<float> latencyMs{0};          // DSP latency only
    std::atomic<float> rawPeak[2]{};          // input endpoint L/R (linear), max-hold; UI exchanges to 0
    std::atomic<float> moduleLoad[kNumModules]{};   // fraction of real time, smoothed
    std::atomic<float> totalLoad{0};
    std::atomic<uint32_t> idle{0};

    // Denoiser: live per-band levels and noise-profile learning.
    std::atomic<float> denoiseBandDb[kDenoiseBands]{};    // current band level
    std::atomic<float> denoiseGainDb[kDenoiseBands]{};    // current band attenuation (<= 0)
    std::atomic<uint32_t> learnDone{0};                   // == learnRequest when finished
    std::atomic<float> aiVoice{0};                        // AI denoise: the network's voice probability, 0..1
    std::atomic<float> aiReductionDb{0};                  // AI denoise: output vs input of the last frame
    std::atomic<float> learnProgress{0};                  // 0..1 while learning
    std::atomic<float> learnedFloorDb[kDenoiseBands]{};   // result; UI copies into params
};

struct SharedState {
    static constexpr uint32_t kMagic = 0x47494233;   // "GIB3" (bump on layout change)
    uint32_t magic = kMagic;
    uint32_t size = sizeof(SharedState);

    ParamBlock params;
    std::atomic<uint64_t> uiHeartbeatMs{0};   // UI writes GetTickCount64() each frame
    // APO mode: several APO instances may run (one per capturing app). Only the
    // owner publishes telemetry / handles learning; ownership moves if it goes quiet.
    std::atomic<uint64_t> telOwner{0};
    std::atomic<uint64_t> telOwnerBeatMs{0};
    std::atomic<uint64_t> apoBeatMs{0};        // last APOProcess call (any instance)
    std::atomic<uint32_t> apoChannels{0};
    std::atomic<uint32_t> apoMaxFrames{0};
    std::atomic<uint32_t> learnRequest{0};    // UI increments to start a 4 s noise-profile capture
    Telemetry tel;
    LatestRing<float, kScopeSize> preScope;    // after the input stage
    LatestRing<float, kScopeSize> postScope;   // final output
    LatestRing<HistoryEntry, kHistorySize> history;
};

} // namespace gib
