// gibAudio - "Color": multiband saturation (1-6 bands), oversampled.
//
// Signal flow (all at the oversampled rate):
//   up -> LR4 crossover tree (+ allpass phase compensation so the unprocessed sum is flat)
//      -> per band: drive -> style shaper (with bias) -> auto-gain -> band mix -> band level
//      -> sum -> global mix with the (upsampled) dry -> down -> DC blocker
// CPU grows roughly linearly with bands x oversampling factor; see dsp_bench.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Oversampler.h"
#include "dsp/Params.h"
#include <vector>

namespace gib {

class Saturator {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    void setParams(const SatParams& p);
    void process(float* x, int n);      // n <= maxBlock
    float latencySamples() const { return os_.latencySamples(); }

    // Shaper for a style, input already multiplied by drive (used by the UI curve plot).
    static float shape(SatStyle s, float x, float bias);
    // Gain that matches a -18 dBFS sine's RMS before/after the band's drive+shaper.
    static float autoGainFor(const SatBand& b);

private:
    struct LR4 {   // 4th order Linkwitz-Riley = two cascaded Butterworth biquads
        Biquad lp1, lp2, hp1, hp2;
        void set(double fs, double f) {
            lp1.c = lp2.c = design::lowpass(fs, f, 0.70710678);
            hp1.c = hp2.c = design::highpass(fs, f, 0.70710678);
        }
        void reset() { lp1.reset(); lp2.reset(); hp1.reset(); hp2.reset(); }
    };

    void rebuild();
    void processBands(float* os, int m);

    double fs_ = 48000.0, osFs_ = 96000.0;
    int maxBlock_ = 0;
    SatParams p_;
    int osLog2_ = -1;
    Oversampler os_;
    LR4 xo_[kSatMaxBands - 1];
    // comp_[b][k]: allpass on band b compensating crossover k (k > b)
    Biquad comp_[kSatMaxBands][kSatMaxBands - 1];
    std::vector<float> up_, rest_, band_, sum_;
    float driveLin_[kSatMaxBands] = {}, outLin_[kSatMaxBands] = {}, autoLin_[kSatMaxBands] = {};
    float tapeLp_[kSatMaxBands] = {};   // per-band one-pole state for the Tape style
    float tapeCoef_ = 0.0f;
    float globalOut_ = 1.0f;
    float dcX1_ = 0, dcY1_ = 0, dcR_ = 0.999f;
};

} // namespace gib
