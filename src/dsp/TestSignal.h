// gibAudio - synthetic voice-like test signal (bench, tests, UI demo mode).
// Buzzy glottal-ish source through two formant resonators, chopped into
// "syllables" and "sentences", on top of a constant background hiss.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/DspCommon.h"
#include <cstdint>

namespace gib {

class TestVoice {
public:
    void prepare(double fs, float noiseDb = -62.0f) {
        fs_ = fs;
        f1_.c = design::bell(fs, 700, 18, 4);
        f2_.c = design::bell(fs, 1800, 14, 5);
        tilt_.c = design::lowpass(fs, 3000, 0.5);
        noise_ = dbToLin(noiseDb);
    }
    float next() {
        t_ += 1.0 / fs_;
        // 2.2 s talking, 1.4 s pause; syllables every ~210 ms inside a sentence.
        const double cyc = std::fmod(t_, 3.6);
        const double syl = std::fmod(t_, 0.21) / 0.21;
        float env = 0.0f;
        if (cyc < 2.2) env = (float)std::pow(std::sin(kPi * syl), 0.6) * 0.9f;
        envS_ += (env - envS_) * 0.004f;
        const double f0 = 135.0 + 12.0 * std::sin(2 * kPi * 0.7 * t_) + 18.0 * std::sin(2 * kPi * 3.1 * t_);
        phase_ += f0 / fs_;
        if (phase_ >= 1.0) phase_ -= 1.0;
        const float saw = (float)(2.0 * phase_ - 1.0);
        float v = (float)tilt_.process(f2_.process(f1_.process(saw))) * 0.06f * envS_;
        return v + noise_ * white();
    }

private:
    float white() {
        seed_ = seed_ * 1664525u + 1013904223u;
        return (float)((int32_t)seed_) * (1.0f / 2147483648.0f);
    }
    double fs_ = 48000, t_ = 0, phase_ = 0;
    float envS_ = 0, noise_ = 0;
    uint32_t seed_ = 12345;
    Biquad f1_, f2_, tilt_;
};

} // namespace gib
