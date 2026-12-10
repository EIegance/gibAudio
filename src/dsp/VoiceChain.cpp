#include "dsp/VoiceChain.h"
#include "dsp/DspCommon.h"
#include <chrono>

namespace gib {

namespace {
using Clock = std::chrono::steady_clock;

inline float softClip(float x) {
    // Transparent below 0.8 (-1.9 dBFS), then a tanh knee that never exceeds 1.0.
    const float a = std::fabs(x);
    if (a <= 0.8f) return x;
    const float t = (a - 0.8f) * 5.0f;
    const float y = 0.8f + 0.2f * (t * (27.0f + t * t) / (27.0f + 9.0f * t * t));
    return std::copysign(std::min(y, 1.0f), x);
}

inline float peakOf(const float* x, int n) {
    float p = 0.0f;
    for (int i = 0; i < n; ++i) p = std::max(p, std::fabs(x[i]));
    return p;
}
} // namespace

void VoiceChain::prepare(double fs) {
    fs_ = fs;
    denoise_.prepare(fs);
    gate_.prepare(fs);
    ai_.prepare(fs, kSubBlock);
    eq_.prepare(fs);
    comp_.prepare(fs);
    sat_.prepare(fs, kSubBlock);
    setParams(p_);
    idle_ = false;
}

void VoiceChain::setParams(const VoiceParams& p) {
    const bool satWasOn = p_.sat.enabled != 0;
    p_ = p;
    inGain_ = dbToLin(p.input.gainDb) * (p.input.invertPolarity ? -1.0f : 1.0f);
    outGain_ = dbToLin(p.output.gainDb);
    denoise_.setParams(p.denoise);
    gate_.setParams(p.gate);
    ai_.setParams(p.ai);
    eq_.setParams(p.eq);
    comp_.setParams(p.comp);
    sat_.setParams(p.sat);
    if (p.sat.enabled && !satWasOn) sat_.reset();
}

float VoiceChain::latencySamples() const {
    if (p_.bypassAll) return 0.0f;
    return (p_.sat.enabled ? sat_.latencySamples() : 0.0f) + (float)denoise_.latencySamples() + (float)ai_.latencySamples();
}

void VoiceChain::process(const float* in, int inCh, float* out, int outCh, int frames, SharedState* tel) {
    ScopedFlushDenormals ftz;
    const int mode = p_.input.channelMode;
    const int chA = (mode == (int)ChannelMode::MonoRight && inCh > 1) ? 1 : 0;
    const bool sum = mode == (int)ChannelMode::MonoSum && inCh > 1;

    float x[kSubBlock];
    for (int off = 0; off < frames; off += kSubBlock) {
        const int n = std::min(kSubBlock, frames - off);
        const float* src = in + (size_t)off * inCh;

        if (tel) {
            float pk[2] = {0.0f, 0.0f};
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < std::min(inCh, 2); ++c) pk[c] = std::max(pk[c], std::fabs(src[i * inCh + c]));
            for (int c = 0; c < 2; ++c)
                if (pk[c] > tel->tel.rawPeak[c].load(std::memory_order_relaxed))
                    tel->tel.rawPeak[c].store(pk[c], std::memory_order_relaxed);
        }

        if (sum)
            for (int i = 0; i < n; ++i) x[i] = 0.5f * (src[i * inCh] + src[i * inCh + 1]);
        else
            for (int i = 0; i < n; ++i) x[i] = src[i * inCh + chA];

        if (p_.bypassAll) {
            if (tel) {
                tel->preScope.push(x, n);
                tel->postScope.push(x, n);
            }
        } else {
            processSub(x, n, tel);
        }

        float* dst = out + (size_t)off * outCh;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < outCh; ++c) dst[i * outCh + c] = x[i];
    }
}

void VoiceChain::processSub(float* x, int n, SharedState* tel) {
    Clock::time_point t[kNumModules + 1];
    const bool timing = tel != nullptr;
    if (timing) t[0] = Clock::now();

    for (int i = 0; i < n; ++i) x[i] *= inGain_;
    HistoryEntry h;
    if (tel) {
        tel->preScope.push(x, n);
        h.inDb = linToDb(peakOf(x, n));
        t[kModInput + 1] = Clock::now();
    }

    denoise_.process(x, n);   // no-op unless enabled+learned or learning
    if (timing) t[kModDenoise + 1] = Clock::now();
    if (p_.gate.enabled) gate_.process(x, n);
    if (timing) t[kModGate + 1] = Clock::now();

    const bool closed = p_.gate.enabled && gate_.fullyClosed();
    closedRun_ = closed ? std::min(closedRun_ + n, 1 << 30) : 0;
    // The AI stage skips its network while the gate is closed...
    ai_.process(x, n, !closed);
    if (timing) t[kModAi + 1] = Clock::now();
    // ...and delays the audio, so what comes out of it still carries the gate's last
    // ~30 ms: keep the rest of the chain awake until that has passed too.
    const bool idleNow = closed && closedRun_ > ai_.latencySamples();
    if (!idleNow && idle_) {   // waking up: downstream state is stale
        eq_.reset();
        comp_.reset();
        sat_.reset();
    }
    idle_ = idleNow;

    if (!idle_ && p_.eq.enabled) eq_.process(x, n);
    if (timing) t[kModEq + 1] = Clock::now();
    if (!idle_ && p_.comp.enabled) comp_.process(x, n);
    if (timing) t[kModComp + 1] = Clock::now();
    if (!idle_ && p_.sat.enabled) sat_.process(x, n);
    if (timing) t[kModColor + 1] = Clock::now();

    for (int i = 0; i < n; ++i) x[i] *= outGain_;
    if (p_.output.softClip)
        for (int i = 0; i < n; ++i) x[i] = softClip(x[i]);
    if (!timing) return;
    t[kModOutput + 1] = Clock::now();

    // ---- telemetry (only while the UI is visible)
    h.gateDetDb = p_.gate.enabled ? gate_.detectorDb() : h.inDb;
    h.gateGainDb = p_.gate.enabled ? gate_.gainDb() : 0.0f;
    h.compInDb = p_.comp.enabled && !idle_ ? comp_.inputDb() : -120.0f;
    h.compGrDb = p_.comp.enabled && !idle_ ? comp_.gainReductionDb() : 0.0f;
    h.outDb = linToDb(peakOf(x, n));
    h.flags = (gate_.isOpen() || !p_.gate.enabled ? 1u : 0u) | (idle_ ? 2u : 0u);
    tel->history.push(h);
    tel->postScope.push(x, n);

    const double budget = n / fs_;
    float total = 0.0f;
    for (int m = 0; m < kNumModules; ++m) {
        const double dt = std::chrono::duration<double>(t[m + 1] - t[m]).count();
        load_[m] = 0.99f * load_[m] + 0.01f * (float)(dt / budget);
        tel->tel.moduleLoad[m].store(load_[m], std::memory_order_relaxed);
        total += load_[m];
    }
    tel->tel.totalLoad.store(total, std::memory_order_relaxed);
    tel->tel.idle.store(idle_ ? 1u : 0u, std::memory_order_relaxed);
    tel->tel.aiVoice.store(ai_.voiceProbability(), std::memory_order_relaxed);
    tel->tel.aiReductionDb.store(ai_.reductionDb(), std::memory_order_relaxed);
    for (int b = 0; b < kDenoiseBands; ++b) {
        tel->tel.denoiseBandDb[b].store(denoise_.bandDb(b), std::memory_order_relaxed);
        tel->tel.denoiseGainDb[b].store(denoise_.bandGainDb(b), std::memory_order_relaxed);
    }
}

void VoiceChain::serviceControl(SharedState& s) {
    const uint32_t req = s.learnRequest.load(std::memory_order_acquire);
    if (req != learnSeen_) {
        learnSeen_ = req;
        learnId_ = req;
        denoise_.startLearning(4.0f);
    }
    if (denoise_.learning()) s.tel.learnProgress.store(denoise_.learnProgress(), std::memory_order_relaxed);
    float prof[kDenoiseBands];
    if (denoise_.takeLearnedProfile(prof)) {
        for (int b = 0; b < kDenoiseBands; ++b) s.tel.learnedFloorDb[b].store(prof[b], std::memory_order_relaxed);
        s.tel.learnProgress.store(1.0f, std::memory_order_relaxed);
        s.tel.learnDone.store(learnId_, std::memory_order_release);
    }
}

} // namespace gib
