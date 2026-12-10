#include "dsp/Compressor.h"
#include "dsp/DspCommon.h"

namespace gib {

float Compressor::staticCurveDb(const CompParams& p, float x) {
    // ---- downward section (soft knee)
    const float T = p.thresholdDb, R = std::max(1.0f, p.ratio), W = std::max(0.0f, p.kneeDb);
    const float d = x - T;
    float y;
    if (2.0f * d < -W) {
        y = x;
    } else if (W > 0.0f && 2.0f * std::fabs(d) <= W) {
        const float t = d + W * 0.5f;
        y = x + (1.0f / R - 1.0f) * t * t / (2.0f * W);
    } else {
        y = T + d / R;
    }

    // ---- upward section (leveler): lift quiet speech, but never the noise floor
    if (p.upEnabled && x < p.upThresholdDb) {
        const float Ru = std::max(1.0f, p.upRatio);
        float boost = std::min((p.upThresholdDb - x) * (1.0f - 1.0f / Ru), std::max(0.0f, p.maxBoostDb));
        if (x < p.floorDb) boost *= std::max(0.0f, 1.0f - (p.floorDb - x) / 6.0f);   // 6 dB fade below the floor
        y += boost;
    }
    return y;
}

float Compressor::effectiveMakeupDb(const CompParams& p) {
    if (!p.autoMakeup) return p.makeupDb;
    // Restore half of the reduction a 0 dBFS peak would get: keeps perceived level
    // roughly constant for speech without pushing the noise floor up too far.
    const float grAt0 = staticCurveDb(p, 0.0f);   // <= 0
    return -0.5f * grAt0 + p.makeupDb;
}

void Compressor::prepare(double fs) {
    fs_ = fs;
    setParams(p_);
    reset();
}

void Compressor::reset() {
    state_ = 0.0f;
    env_ = 0.0f;
    grPeak_ = 0.0f;
}

void Compressor::setParams(const CompParams& p) {
    p_ = p;
    attCoef_ = onePoleCoef(std::max(0.05f, p.attackMs), fs_);
    relCoef_ = onePoleCoef(std::max(1.0f, p.releaseMs), fs_);
    detCoef_ = onePoleCoef(std::clamp(p.detectorMs, 1.0f, 200.0f), fs_);
    makeupLin_ = dbToLin(effectiveMakeupDb(p));
}

void Compressor::process(float* x, int n) {
    const float mix = std::clamp(p_.mix, 0.0f, 1.0f);
    float grMin = 0.0f, grMax = 0.0f, inMax = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float in = x[i];
        const float a = std::fabs(in);
        inMax = std::max(inMax, a);
        // Peak envelope (instant attack, `detectorMs` release): a level, not a waveform,
        // so the upward section doesn't chase zero crossings.
        env_ = a > env_ ? a : env_ * detCoef_;
        const float xDb = 20.0f * std::log10(std::max(env_, 1e-6f));
        const float target = staticCurveDb(p_, xDb) - xDb;   // < 0 cut, > 0 boost
        // Gain going down (more reduction / less boost) uses attack, going up uses release.
        const float coef = target < state_ ? attCoef_ : relCoef_;
        state_ = coef * state_ + (1.0f - coef) * target;
        grMin = std::min(grMin, state_);
        grMax = std::max(grMax, state_);
        const float g = dbToLin(state_) * makeupLin_;
        x[i] = in * (mix * g + (1.0f - mix));
    }
    grPeak_ = grMin < -0.01f ? grMin : grMax;   // report reduction if any, else boost
    inPeakDb_ = linToDb(inMax);
}

} // namespace gib
