// GibAudio - learned-profile spectral noise reduction.
//
// 1. Learn: with the room quiet, average the noise power spectrum for a few
//    seconds and store it as a 1/3-octave-ish profile (kDenoiseBands bands).
// 2. Run: a short-time Fourier transform (sqrt-Hann, 75% overlap) splits the
//    voice into ~250 narrow bins. Each bin gets a Wiener gain from its estimated
//    signal-to-noise ratio (decision-directed, which keeps "musical noise" down),
//    smoothed over time (attack/release) and across neighbouring bins, and
//    floored at -reduction dB. Voice harmonics sit in a few strong bins while
//    the noise is spread over all of them, so noise is reduced *under* speech and
//    in word tails too, not only in pauses like a gate.
// Latency: one FFT frame (256 samples ~5 ms, or 512 ~11 ms at 48 kHz) while active.
#pragma once
#include "dsp/Params.h"

namespace gib {

class Denoiser {
public:
    static constexpr int kMaxN = 512;

    void prepare(double fs);
    void reset();
    void setParams(const DenoiseParams& p);
    void process(float* x, int n);   // any n; in place

    // Latency in samples while it is processing audio (0 when bypassed).
    int latencySamples() const { return active() ? n_ : 0; }

    // Learning (call from the audio thread). Analysis runs even when disabled.
    void startLearning(float seconds = 4.0f);
    bool learning() const { return learnLeft_ > 0; }
    float learnProgress() const;
    // Valid after learning finished: returns true once per completed run.
    bool takeLearnedProfile(float out[kDenoiseBands]);

    float bandDb(int b) const { return levelDb_[b]; }
    float bandGainDb(int b) const { return gainDb_[b]; }

private:
    bool active() const { return p_.enabled && p_.learned; }
    void setSize(int n);
    void frame(bool apply);
    void fft(float* re, float* im, bool inverse) const;
    void updateNoise();

    double fs_ = 48000.0;
    DenoiseParams p_;
    int n_ = 512, hop_ = 128, bins_ = 257;
    bool wasActive_ = false;

    float win_[kMaxN] = {};
    float winPow_ = 1.0f;                 // sum of window^2 (power normalization)
    float olaScale_ = 0.5f;
    int bitrev_[kMaxN] = {};
    float cos_[kMaxN / 2] = {}, sin_[kMaxN / 2] = {};

    float in_[kMaxN] = {};                // last N input samples
    float out_[kMaxN] = {};               // overlap-add accumulator
    int count_ = 0;                       // samples collected for the next frame
    float re_[kMaxN] = {}, im_[kMaxN] = {};

    static constexpr int kBins = kMaxN / 2 + 1;
    float noise_[kBins] = {};             // noise power per bin (incl. sensitivity)
    float prevGain_[kBins] = {};          // decision-directed state
    float prevPost_[kBins] = {};
    float smooth_[kBins] = {};            // time-smoothed gain
    int binBand_[kBins] = {};             // bin -> profile band
    float attC_ = 0, relC_ = 0, gMin_ = 0.3f;

    float levelDb_[kDenoiseBands] = {};
    float gainDb_[kDenoiseBands] = {};

    int learnLeft_ = 0, learnTotal_ = 0, learnFrames_ = 0;
    double learnSum_[kBins] = {};
    bool learnReady_ = false;
    float learned_[kDenoiseBands] = {};
};

} // namespace gib
