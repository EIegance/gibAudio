#include "dsp/Gate.h"
#include "dsp/DspCommon.h"

namespace gib {

void Gate::prepare(double fs) {
    fs_ = fs;
    detRel_ = onePoleCoef(10.0f, fs);  // detector release: smooths peaks, ~10 ms
    setParams(p_);
    reset();
}

void Gate::reset() {
    scHp_.reset();
    env_ = 0.0f;
    open_ = false;
    holdLeft_ = 0;
    gain_ = floorGain_;
}

void Gate::setParams(const GateParams& p) {
    p_ = p;
    openLin_ = dbToLin(p.thresholdDb);
    closeLin_ = dbToLin(p.thresholdDb - std::max(0.0f, p.hysteresisDb));
    floorGain_ = dbToLin(std::min(0.0f, p.rangeDb));
    // Attack/release are specified as the time to (almost) complete the move:
    // one-pole time constants are a fraction of that.
    attCoef_ = 1.0f - onePoleCoef(std::max(0.05f, p.attackMs) / 2.2f, fs_);
    relCoef_ = 1.0f - onePoleCoef(std::max(1.0f, p.releaseMs) / 4.6f, fs_);
    holdSamples_ = (int)(std::max(0.0f, p.holdMs) * 0.001 * fs_);
    scHp_.c = design::highpass(fs_, std::clamp(p.sidechainHpHz, 20.0f, 2000.0f), 0.707);
}

float Gate::gainDb() const { return linToDb(gain_); }

void Gate::process(float* x, int n) {
    float peak = 0.0f;
    const bool useHp = p_.sidechainHpEnabled != 0;
    for (int i = 0; i < n; ++i) {
        const float in = x[i];
        const float sc = useHp ? (float)scHp_.process(in) : in;
        const float a = std::fabs(sc);
        env_ = a > env_ ? a : env_ * detRel_;
        peak = std::max(peak, env_);

        if (open_) {
            if (env_ >= closeLin_) holdLeft_ = holdSamples_;
            else if (holdLeft_ > 0) --holdLeft_;
            else open_ = false;
        } else if (env_ >= openLin_) {
            open_ = true;
            holdLeft_ = holdSamples_;
        }

        const float target = open_ ? 1.0f : floorGain_;
        gain_ += (target - gain_) * (open_ ? attCoef_ : relCoef_);
        x[i] = in * gain_;
    }
    if (!open_ && gain_ < floorGain_ * 1.001f) gain_ = floorGain_;  // settle exactly
    detPeakDb_ = linToDb(peak);
}

} // namespace gib
