// gibAudio - the voice chain: Input -> Denoise -> Gate -> AI Denoise -> EQ -> Compressor -> Color -> Output.
//
// The gate runs first so that (a) it judges the raw mic level and (b) once it has
// fully closed, everything after it is skipped: background noise between sentences
// costs almost no CPU.
#pragma once
#include "dsp/AiDenoise.h"
#include "dsp/Compressor.h"
#include "dsp/Denoiser.h"
#include "dsp/Equalizer.h"
#include "dsp/Gate.h"
#include "dsp/Saturator.h"
#include "engine/SharedState.h"

namespace gib {

class VoiceChain {
public:
    void prepare(double fs);
    void setParams(const VoiceParams& p);
    const VoiceParams& params() const { return p_; }

    // Interleaved float in/out, any channel counts. The mic channel is picked by
    // the input stage; the mono result is written to every output channel.
    // If `tel` is non-null, metering/scope/CPU data is published (UI visible).
    void process(const float* in, int inCh, float* out, int outCh, int frames, SharedState* tel);

    float latencySamples() const;
    bool idle() const { return idle_; }

    // Control-plane work that must run even while the UI is hidden: noise-profile
    // learning requests/results. Call once per host block from the audio thread.
    void serviceControl(SharedState& s);
    // Mark all pending control requests as seen without acting on them (APO
    // instances that don't own the control plane, or a fresh attach).
    void syncControl(const SharedState& s) { learnSeen_ = s.learnRequest.load(std::memory_order_relaxed); }

private:
    void processSub(float* x, int n, SharedState* tel);

    double fs_ = 48000.0;
    VoiceParams p_;
    float inGain_ = 1.0f, outGain_ = 1.0f;
    Denoiser denoise_;
    Gate gate_;
    AiDenoiser ai_;
    int closedRun_ = 0;   // samples since the gate fully closed
    Equalizer eq_;
    Compressor comp_;
    Saturator sat_;
    bool idle_ = false;
    float load_[kNumModules] = {};
    uint32_t learnSeen_ = 0, learnId_ = 0;
};

} // namespace gib
