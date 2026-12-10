#include "dsp/AiDenoise.h"

#include <rnnoise.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gib {

AiDenoiser::~AiDenoiser() {
    if (st_) rnnoise_destroy(st_);
}

void AiDenoiser::prepare(double fs, int maxBlock) {
    fs_ = fs;
    if (!st_) st_ = rnnoise_create(nullptr);   // the built-in model
    toNet_.prepare(fs, 48000.0, maxBlock);
    fromNet_.prepare(48000.0, fs, kFrame);
    const double r = fs / 48000.0;
    tmp48_.assign((size_t)std::ceil(maxBlock / r) + 8, 0.0f);
    tmpFs_.assign((size_t)std::ceil(kFrame * r) + 8, 0.0f);
    // Prefill: enough host-rate samples that the output never runs dry while the next frame
    // is collected (one frame) and both resamplers wait for their look-ahead taps.
    const int frameFs = (int)std::ceil(kFrame * r);
    prefill_ = frameFs + (toNet_.identity() ? 0 : Resampler::kHalf + (int)std::ceil(Resampler::kHalf * r) + 3);
    // Output sample j is input time j - prefill - two frames inside RNNoise (the overlap-add
    // window, plus one frame of look-ahead: RNNoise 0.2 applies the gains it computes from
    // frame t to frame t - 1).
    latency_ = prefill_ + (int)std::lround(2 * kFrame * r);
    fifo_.assign((size_t)(prefill_ + 2 * frameFs + maxBlock + 16), 0.0f);
    dry_.assign((size_t)latency_ + 1, 0.0f);
    reset();
}

void AiDenoiser::reset() {
    if (st_) rnnoise_init(st_, nullptr);
    toNet_.reset();
    fromNet_.reset();
    in48n_ = 0;
    std::memset(prev48_, 0, sizeof(prev48_));
    std::memset(prev2_, 0, sizeof(prev2_));
    frameAwake_ = lastNet_ = false;
    std::fill(fifo_.begin(), fifo_.end(), 0.0f);
    fifoR_ = 0;
    fifoN_ = prefill_;
    std::fill(dry_.begin(), dry_.end(), 0.0f);
    dryW_ = 0;
    strength_ = std::clamp(p_.strength, 0.0f, 1.0f);
    vad_ = 0.0f;
    redDb_ = 0.0f;
}

void AiDenoiser::setParams(const AiDenoiseParams& p) {
    const bool was = enabled();
    p_ = p;
    if (!std::isfinite(p_.strength)) p_.strength = 1.0f;
    p_.strength = std::clamp(p_.strength, 0.0f, 1.0f);
    if (enabled() && !was) reset();   // fresh pipeline: its latency starts now
}

void AiDenoiser::runFrame() {
    // The network's output for this call is two input frames back (overlap-add + look-ahead),
    // so the bypass output is prev2_: both paths stay sample-aligned and can crossfade.
    const bool net = frameAwake_ || lastNet_;   // one more network frame to fade out of
    float out[kFrame];
    if (net && st_) {
        float in[kFrame];
        for (int i = 0; i < kFrame; ++i) in[i] = in48_[i] * 32768.0f;   // RNNoise works in 16-bit units
        vad_ = rnnoise_process_frame(st_, net48_, in);
        for (int i = 0; i < kFrame; ++i) net48_[i] *= 1.0f / 32768.0f;
        ++netFrames_;
        if (frameAwake_ && lastNet_) {
            std::memcpy(out, net48_, sizeof(out));
        } else {   // crossfade bypass <-> network over the frame
            for (int i = 0; i < kFrame; ++i) {
                const float t = (i + 0.5f) / kFrame, g = frameAwake_ ? t : 1.0f - t;
                out[i] = net48_[i] * g + prev2_[i] * (1.0f - g);
            }
        }
        double ei = 1e-12, eo = 1e-12;
        for (int i = 0; i < kFrame; ++i) {
            ei += (double)prev2_[i] * prev2_[i];
            eo += (double)out[i] * out[i];
        }
        redDb_ = (float)std::min(0.0, 10.0 * std::log10(eo / ei));
    } else {
        std::memcpy(out, prev2_, sizeof(out));
        ++skipFrames_;
        vad_ = 0.0f;
        redDb_ = 0.0f;
    }
    lastNet_ = frameAwake_;
    std::memcpy(prev2_, prev48_, sizeof(prev2_));
    std::memcpy(prev48_, in48_, sizeof(prev48_));
    in48n_ = 0;
    frameAwake_ = false;

    const int m = fromNet_.process(out, kFrame, tmpFs_.data(), (int)tmpFs_.size());
    const int cap = (int)fifo_.size();
    for (int i = 0; i < m && fifoN_ < cap; ++i) {
        fifo_[(size_t)((fifoR_ + fifoN_) % cap)] = tmpFs_[(size_t)i];
        ++fifoN_;
    }
}

void AiDenoiser::process(float* x, int n, bool awake) {
    if (!enabled() || n <= 0) return;
    // 1. into the 48 kHz frame collector
    const int m = toNet_.process(x, n, tmp48_.data(), (int)tmp48_.size());
    if (awake) frameAwake_ = true;
    for (int i = 0; i < m; ++i) {
        in48_[in48n_++] = tmp48_[(size_t)i];
        if (in48n_ == kFrame) {
            runFrame();
            if (awake && i + 1 < m) frameAwake_ = true;   // the rest of this block is awake too
        }
    }
    // 2. out of the FIFO, mixed with the equally delayed dry signal
    const int cap = (int)fifo_.size(), dl = (int)dry_.size();
    const float target = p_.strength, k = 1.0f - std::exp(-1.0f / (0.02f * (float)fs_));
    for (int i = 0; i < n; ++i) {
        const float in = x[i];
        const float dry = dry_[(size_t)((dryW_ + 1) % dl)];   // written latency_ samples ago
        dry_[(size_t)dryW_] = in;
        dryW_ = (dryW_ + 1) % dl;
        float wet = 0.0f;
        if (fifoN_ > 0) {
            wet = fifo_[(size_t)fifoR_];
            fifoR_ = (fifoR_ + 1) % cap;
            --fifoN_;
        } else {
            ++underruns_;
        }
        strength_ += (target - strength_) * k;
        x[i] = wet * strength_ + dry * (1.0f - strength_);
    }
}

} // namespace gib
