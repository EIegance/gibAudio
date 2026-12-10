#include "dsp/Compressor.h"
#include "dsp/DspCommon.h"

namespace gib {

float Compressor::belowFloorCutDb(const CompParams& p, float x) {
    if (!p.upEnabled || x >= p.floorDb || p.belowRatio <= 1.0f) return 0.0f;
    return std::min((p.floorDb - x) * (p.belowRatio - 1.0f), std::max(0.0f, p.belowRangeDb));
}

static float curveWithoutCut(const CompParams& p, float x);

float Compressor::staticCurveDb(const CompParams& p, float x) { return curveWithoutCut(p, x) - Compressor::belowFloorCutDb(p, x); }

static float curveWithoutCut(const CompParams& p, float x) {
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
    cut_ = 0.0f;
    env_ = 0.0f;
    grPeak_ = 0.0f;
}

void Compressor::setParams(const CompParams& p) {
    p_ = p;
    attCoef_ = onePoleCoef(std::max(0.05f, p.attackMs), fs_);
    relCoef_ = onePoleCoef(std::max(1.0f, p.releaseMs), fs_);
    detCoef_ = onePoleCoef(std::clamp(p.detectorMs, 1.0f, 200.0f), fs_);
    // The below-floor cut lets go as fast as the attack when speech comes back, and
    // settles in at the release speed (never faster than 40 ms), so word tails fade
    // instead of being chopped like a gate.
    cutOpenCoef_ = onePoleCoef(std::max(0.5f, p.attackMs), fs_);
    cutCloseCoef_ = onePoleCoef(std::max(40.0f, p.releaseMs), fs_);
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
        const float target = curveWithoutCut(p_, xDb) - xDb;   // < 0 cut, > 0 boost
        // Gain going down (more reduction / less boost) uses attack, going up uses release.
        const float coef = target < state_ ? attCoef_ : relCoef_;
        state_ = coef * state_ + (1.0f - coef) * target;
        const float cutTarget = belowFloorCutDb(p_, xDb);
        const float cc = cutTarget > cut_ ? cutCloseCoef_ : cutOpenCoef_;
        cut_ = cc * cut_ + (1.0f - cc) * cutTarget;
        const float total = state_ - cut_;
        grMin = std::min(grMin, total);
        grMax = std::max(grMax, total);
        const float g = dbToLin(total) * makeupLin_;
        x[i] = in * (mix * g + (1.0f - mix));
    }
    grPeak_ = grMin < -0.01f ? grMin : grMax;   // report reduction if any, else boost
    inPeakDb_ = linToDb(inMax);
}

} // namespace gib
