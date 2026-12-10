// GibAudio - lightweight learned-profile noise reduction.
//
// 1. Learn: with the room quiet, measure the level of 10 octave-ish bands for a
//    few seconds -> per-band noise floor.
// 2. Run: each band's level is tracked continuously. A band near its floor
//    (only noise there right now) is turned down by up to `reduction` dB with a
//    peaking filter; a band where your voice is clearly above the floor is left
//    alone. Zero latency, ~20 biquads per sample, no FFT, no artifacts like the
//    "musical noise" of spectral subtraction. It's gentle by design: it reduces
//    steady noise (fans, hiss, hum), it doesn't remove keyboard clicks.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Params.h"

namespace gib {

class Denoiser {
public:
    void prepare(double fs);
    void reset();
    void setParams(const DenoiseParams& p);
    void process(float* x, int n);   // n <= kSubBlock

    // Learning (call from the audio thread). Analysis runs even when disabled.
    void startLearning(float seconds = 4.0f);
    bool learning() const { return learnLeft_ > 0; }
    float learnProgress() const;
    // Valid after learning finished: returns true once per completed run.
    bool takeLearnedProfile(float out[kDenoiseBands]);

    float bandDb(int b) const { return levelDb_[b]; }
    float bandGainDb(int b) const { return gainDb_[b]; }

private:
    double fs_ = 48000.0;
    DenoiseParams p_;
    int numBands_ = kDenoiseBands;
    Biquad analysis_[kDenoiseBands];
    Biquad apply_[kDenoiseBands];
    double cosw_[kDenoiseBands] = {}, alpha_[kDenoiseBands] = {};
    float ms_[kDenoiseBands] = {};       // mean-square envelope per band
    float levelDb_[kDenoiseBands] = {};
    float gainDb_[kDenoiseBands] = {};
    float appliedDb_[kDenoiseBands] = {};
    float envCoef_ = 0;

    int learnLeft_ = 0, learnTotal_ = 0, learnCount_ = 0;
    double learnSum_[kDenoiseBands] = {};
    bool learnReady_ = false;
};

} // namespace gib
