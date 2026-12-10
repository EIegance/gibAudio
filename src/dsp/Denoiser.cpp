#include "dsp/Denoiser.h"
#include "dsp/DspCommon.h"

namespace gib {

namespace {
constexpr double kQ = 1.41;   // ~1 octave
}

void Denoiser::prepare(double fs) {
    fs_ = fs;
    numBands_ = 0;
    for (int b = 0; b < kDenoiseBands; ++b) {
        if (kDenoiseBandHz[b] > fs * 0.42) break;
        const double w0 = 2.0 * kPi * kDenoiseBandHz[b] / fs;
        cosw_[b] = std::cos(w0);
        alpha_[b] = std::sin(w0) / (2.0 * kQ);
        // Constant 0 dB peak gain band-pass for analysis.
        const double a0 = 1.0 + alpha_[b];
        analysis_[b].c = {alpha_[b] / a0, 0.0, -alpha_[b] / a0, -2.0 * cosw_[b] / a0, (1.0 - alpha_[b]) / a0};
        apply_[b].c = BiquadCoeffs{};
        numBands_ = b + 1;
    }
    envCoef_ = 1.0f - onePoleCoef(15.0f, fs);   // ~15 ms mean-square smoothing
    reset();
}

void Denoiser::reset() {
    for (int b = 0; b < kDenoiseBands; ++b) {
        analysis_[b].reset();
        apply_[b].reset();
        apply_[b].c = BiquadCoeffs{};
        ms_[b] = 0.0f;
        levelDb_[b] = -120.0f;
        gainDb_[b] = 0.0f;
        appliedDb_[b] = 0.0f;
    }
}

void Denoiser::setParams(const DenoiseParams& p) { p_ = p; }

void Denoiser::startLearning(float seconds) {
    learnTotal_ = learnLeft_ = std::max(1, (int)(seconds * fs_ / kSubBlock));
    learnCount_ = 0;
    learnReady_ = false;
    for (auto& s : learnSum_) s = 0.0;
}

float Denoiser::learnProgress() const {
    return learnTotal_ ? 1.0f - (float)learnLeft_ / learnTotal_ : 0.0f;
}

bool Denoiser::takeLearnedProfile(float out[kDenoiseBands]) {
    if (!learnReady_) return false;
    for (int b = 0; b < kDenoiseBands; ++b)
        out[b] = b < numBands_ && learnCount_ ? (float)(learnSum_[b] / learnCount_) + 2.0f : -90.0f;
    learnReady_ = false;
    return true;
}

void Denoiser::process(float* x, int n) {
    const bool active = p_.enabled && p_.learned;
    if (!active && !learning()) return;

    // ---- analysis (on the unprocessed signal)
    for (int b = 0; b < numBands_; ++b) {
        Biquad& f = analysis_[b];
        float ms = ms_[b];
        for (int i = 0; i < n; ++i) {
            const float v = (float)f.process(x[i]);
            ms += (v * v - ms) * envCoef_;
        }
        ms_[b] = ms;
        levelDb_[b] = 10.0f * std::log10(std::max(ms * 2.0f, 1e-12f));   // sine-peak referenced
    }
    if (learning()) {
        for (int b = 0; b < numBands_; ++b) learnSum_[b] += levelDb_[b];
        ++learnCount_;
        if (--learnLeft_ == 0) learnReady_ = true;
    }
    if (!active) return;

    // ---- gain per band
    const float red = std::max(0.0f, p_.reductionDb);
    const float margin = std::max(0.5f, p_.marginDb);
    const float up = smoothStep(std::max(0.5f, p_.attackMs), fs_, n);
    const float down = smoothStep(std::max(5.0f, p_.releaseMs), fs_, n);
    for (int b = 0; b < numBands_; ++b) {
        const float over = levelDb_[b] - p_.floorDb[b];
        const float t = std::clamp(over / margin, 0.0f, 1.0f);
        const float target = -red * (1.0f - t * t * (3.0f - 2.0f * t));   // smoothstep knee
        float& g = gainDb_[b];
        g += (target - g) * (target > g ? up : down);

        // Rebuild the peaking filter only when the gain moved audibly.
        if (std::fabs(g - appliedDb_[b]) > 0.05f) {
            appliedDb_[b] = g;
            const double A = std::pow(10.0, g / 40.0), a = alpha_[b], c = cosw_[b];
            const double a0 = 1.0 + a / A;
            apply_[b].c = {(1.0 + a * A) / a0, -2.0 * c / a0, (1.0 - a * A) / a0, -2.0 * c / a0, (1.0 - a / A) / a0};
        }
        if (appliedDb_[b] < -0.05f) apply_[b].processBlock(x, n);
        else apply_[b].reset();   // ~unity: skip, and start clean when it engages again
    }
}

} // namespace gib
