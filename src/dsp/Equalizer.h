// GibAudio - 8-band parametric EQ with smoothed parameters.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Params.h"

namespace gib {

class Equalizer {
public:
    static constexpr int kMaxSections = 4;   // 48 dB/oct cut = 4 biquads

    void prepare(double fs);
    void reset();
    void setParams(const EqParams& p);       // sets targets; smoothing happens in process
    void process(float* x, int n);           // n <= kSubBlock

    // Coefficients for one band (used by the UI to draw the exact curve).
    static int bandCoeffs(const EqBand& b, double fs, BiquadCoeffs out[kMaxSections]);
    // Total response of the enabled bands at frequency f, in dB.
    static double responseDb(const EqParams& p, double fs, double f);

private:
    struct Band {
        Biquad sec[kMaxSections];
        int numSections = 0;
        EqBand target;
        float logF = 0, gain = 0, q = 0;     // smoothed values
        bool active = false;
        bool dirty = true;
    };
    void updateBand(Band& b, float k);

    double fs_ = 48000.0;
    EqParams p_;
    Band bands_[kEqBands];
    float outGain_ = 1.0f;
};

} // namespace gib
