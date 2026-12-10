#include "dsp/Denoiser.h"
#include "dsp/DspCommon.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gib {

namespace {
constexpr float kDdAlpha = 0.98f;    // decision-directed smoothing (Ephraim-Malah)
constexpr float kTiny = 1e-20f;
float clampDb(float db) { return std::clamp(db, -150.0f, 20.0f); }
} // namespace

void Denoiser::prepare(double fs) {
    fs_ = fs;
    setSize(p_.quality ? 512 : 256);
    setParams(p_);
    reset();
}

void Denoiser::setSize(int n) {
    n_ = n;
    hop_ = n / 4;
    bins_ = n / 2 + 1;
    winPow_ = 0.0f;
    for (int i = 0; i < n; ++i) {   // periodic sqrt-Hann: analysis * synthesis = Hann
        win_[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2.0 * kPi * i / n));
        winPow_ += win_[i] * win_[i];
    }
    olaScale_ = (float)hop_ / (0.5f * (float)n) / (float)n;   // Hann at 75% overlap sums to 2; 1/N for the inverse FFT
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        bitrev_[i] = r;
    }
    for (int i = 0; i < n / 2; ++i) {
        cos_[i] = (float)std::cos(2.0 * kPi * i / n);
        sin_[i] = (float)std::sin(2.0 * kPi * i / n);
    }
    // Each bin belongs to the profile band nearest to it (log frequency).
    for (int k = 0; k < bins_; ++k) {
        const double f = std::max(1.0, k * fs_ / n);
        int best = 0;
        double bestD = 1e9;
        for (int b = 0; b < kDenoiseBands; ++b) {
            const double d = std::fabs(std::log(f / kDenoiseBandHz[b]));
            if (d < bestD) bestD = d, best = b;
        }
        binBand_[k] = best;
    }
}

void Denoiser::reset() {
    std::memset(in_, 0, sizeof(in_));
    std::memset(out_, 0, sizeof(out_));
    count_ = 0;
    for (int k = 0; k < kBins; ++k) {
        prevGain_[k] = 1.0f;
        prevPost_[k] = 1.0f;
        smooth_[k] = 1.0f;
    }
    for (int b = 0; b < kDenoiseBands; ++b) {
        levelDb_[b] = -120.0f;
        gainDb_[b] = 0.0f;
    }
}

void Denoiser::setParams(const DenoiseParams& p) {
    const bool resize = (p.quality ? 512 : 256) != n_;
    p_ = p;
    if (resize) {
        setSize(p.quality ? 512 : 256);
        reset();
    }
    const double frameSec = hop_ / fs_;
    attC_ = (float)std::exp(-frameSec / (std::max(0.1f, p.attackMs) * 1e-3));
    relC_ = (float)std::exp(-frameSec / (std::max(1.0f, p.releaseMs) * 1e-3));
    gMin_ = dbToLin(-std::clamp(p.reductionDb, 0.0f, 40.0f));
    updateNoise();
}

// Profile (dB per band, interpolated over log frequency) -> noise power per bin.
void Denoiser::updateNoise() {
    const float sens = std::pow(10.0f, std::clamp(p_.marginDb, -6.0f, 24.0f) / 10.0f);   // power factor
    for (int k = 0; k < bins_; ++k) {
        const float f = std::max(1.0f, (float)(k * fs_ / n_));
        float db;
        if (f <= kDenoiseBandHz[0]) db = p_.floorDb[0];
        else if (f >= kDenoiseBandHz[kDenoiseBands - 1]) db = p_.floorDb[kDenoiseBands - 1];
        else {
            int b = 0;
            while (b < kDenoiseBands - 2 && f > kDenoiseBandHz[b + 1]) ++b;
            const float t = std::log(f / kDenoiseBandHz[b]) / std::log(kDenoiseBandHz[b + 1] / kDenoiseBandHz[b]);
            db = p_.floorDb[b] + t * (p_.floorDb[b + 1] - p_.floorDb[b]);
        }
        noise_[k] = std::max(kTiny, std::pow(10.0f, db / 10.0f) * sens);
    }
}

void Denoiser::startLearning(float seconds) {
    learnTotal_ = learnLeft_ = std::max(1, (int)(seconds * fs_));
    learnFrames_ = 0;
    std::memset(learnSum_, 0, sizeof(learnSum_));
    learnReady_ = false;
}

float Denoiser::learnProgress() const {
    if (!learnTotal_) return 0.0f;
    return 1.0f - (float)learnLeft_ / (float)learnTotal_;
}

bool Denoiser::takeLearnedProfile(float out[kDenoiseBands]) {
    if (!learnReady_) return false;
    learnReady_ = false;
    std::memcpy(out, learned_, sizeof(learned_));
    return true;
}

void Denoiser::process(float* x, int n) {
    const bool act = active();
    if (act != wasActive_) {   // switching on/off: start from a clean state
        wasActive_ = act;
        reset();
    }
    if (!act && !learning()) return;

    for (int i = 0; i < n; ++i) {
        in_[n_ - hop_ + count_] = x[i];
        if (act) x[i] = out_[count_];
        if (++count_ == hop_) {
            count_ = 0;
            // Emitted part done: shift the accumulator, then add the new frame.
            std::memmove(out_, out_ + hop_, sizeof(float) * (size_t)(n_ - hop_));
            std::memset(out_ + n_ - hop_, 0, sizeof(float) * (size_t)hop_);
            frame(act);
            std::memmove(in_, in_ + hop_, sizeof(float) * (size_t)(n_ - hop_));
        }
    }

    if (learnLeft_ > 0) {
        learnLeft_ -= n;
        if (learnLeft_ <= 0) {
            learnLeft_ = 0;
            // Average power per bin -> per band (mean over the band's bins; a band
            // without bins takes the bin nearest to its centre).
            double sum[kDenoiseBands] = {};
            int cnt[kDenoiseBands] = {};
            const double frames = std::max(1, learnFrames_);
            for (int k = 1; k < bins_; ++k) {
                sum[binBand_[k]] += learnSum_[k] / frames;
                ++cnt[binBand_[k]];
            }
            for (int b = 0; b < kDenoiseBands; ++b) {
                double pw;
                if (cnt[b]) pw = sum[b] / cnt[b];
                else {
                    const int k = std::clamp((int)std::lround(kDenoiseBandHz[b] * n_ / fs_), 1, bins_ - 1);
                    pw = learnSum_[k] / frames;
                }
                learned_[b] = clampDb((float)(10.0 * std::log10(pw + 1e-30)));
            }
            learnReady_ = true;
        }
    }
}

void Denoiser::fft(float* re, float* im, bool inverse) const {
    const int n = n_;
    for (int i = 0; i < n; ++i) {
        const int j = bitrev_[i];
        if (j > i) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    const float sgn = inverse ? 1.0f : -1.0f;
    for (int len = 2; len <= n; len <<= 1) {
        const int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len) {
            for (int j = 0; j < half; ++j) {
                const float wr = cos_[j * step], wi = sgn * sin_[j * step];
                const int a = i + j, b = a + half;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

void Denoiser::frame(bool apply) {
    for (int i = 0; i < n_; ++i) {
        re_[i] = in_[i] * win_[i];
        im_[i] = 0.0f;
    }
    fft(re_, im_, false);

    const float norm = 1.0f / winPow_;   // white noise of variance s^2 -> s^2 per bin
    float bandP[kDenoiseBands] = {}, bandG[kDenoiseBands] = {};
    int bandN[kDenoiseBands] = {};
    const bool learn = learnLeft_ > 0;
    if (learn) ++learnFrames_;

    for (int k = 0; k < bins_; ++k) {
        const float pw = (re_[k] * re_[k] + im_[k] * im_[k]) * norm;
        if (learn) learnSum_[k] += pw;
        if (k) {
            bandP[binBand_[k]] += pw;
            ++bandN[binBand_[k]];
        }
        if (!apply) continue;
        // Wiener gain from the a-priori SNR (decision-directed estimate).
        const float post = std::min(pw / noise_[k], 1e6f);
        const float prio = kDdAlpha * prevGain_[k] * prevGain_[k] * prevPost_[k] + (1.0f - kDdAlpha) * std::max(post - 1.0f, 0.0f);
        float g = prio / (1.0f + prio);
        g = std::max(g, gMin_);
        prevGain_[k] = g;
        prevPost_[k] = post;
        // Opens fast (attack) when voice appears, closes at the release speed.
        const float c = g > smooth_[k] ? attC_ : relC_;
        smooth_[k] = g + c * (smooth_[k] - g);
    }

    if (apply) {
        // Light smoothing across neighbouring bins against isolated "musical" blips.
        for (int k = 0; k < bins_; ++k) {
            const float l = smooth_[k > 0 ? k - 1 : k + 1];
            const float r = smooth_[k < bins_ - 1 ? k + 1 : k - 1];
            const float g = std::max(gMin_, 0.25f * l + 0.5f * smooth_[k] + 0.25f * r);
            re_[k] *= g;
            im_[k] *= g;
            if (k > 0 && k < n_ - k) {   // mirror bin of the real signal
                re_[n_ - k] *= g;
                im_[n_ - k] *= g;
            }
            if (k) bandG[binBand_[k]] += g;
        }
        fft(re_, im_, true);
        for (int i = 0; i < n_; ++i) out_[i] += re_[i] * win_[i] * olaScale_;
    }

    for (int b = 0; b < kDenoiseBands; ++b) {
        if (bandN[b]) {
            levelDb_[b] = clampDb(10.0f * std::log10(bandP[b] / (float)bandN[b] + kTiny));
            gainDb_[b] = apply ? clampDb(20.0f * std::log10(bandG[b] / (float)bandN[b] + kTiny)) : 0.0f;
        } else {   // band narrower than a bin: borrow the nearest bin's band
            const int k = std::clamp((int)std::lround(kDenoiseBandHz[b] * n_ / fs_), 1, bins_ - 1);
            const int nb = binBand_[k];
            levelDb_[b] = bandN[nb] ? clampDb(10.0f * std::log10(bandP[nb] / (float)bandN[nb] + kTiny)) : -120.0f;
            gainDb_[b] = apply && bandN[nb] ? clampDb(20.0f * std::log10(bandG[nb] / (float)bandN[nb] + kTiny)) : 0.0f;
        }
    }
}

} // namespace gib
