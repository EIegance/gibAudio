// GibAudio - feed-forward compressor + leveler: soft-knee downward compression above
// the threshold, optional upward compression (leveler) between a floor and an upper
// threshold, smooth branching gain in the log domain.
#pragma once
#include "dsp/Params.h"

namespace gib {

class Compressor {
public:
    void prepare(double fs);
    void reset();
    void setParams(const CompParams& p);
    void process(float* x, int n);   // n <= kSubBlock

    // Static curve: output level (dB) for a given input level (dB), excluding makeup.
    static float staticCurveDb(const CompParams& p, float inDb);
    // The leveler's below-floor cut (dB, >= 0) at a given input level. Included in
    // staticCurveDb; processed with its own slow-closing smoothing.
    static float belowFloorCutDb(const CompParams& p, float inDb);
    static float effectiveMakeupDb(const CompParams& p);

    // Gain applied over the last sub-block (dB): < 0 compression, > 0 leveler boost.
    float gainReductionDb() const { return grPeak_; }
    float inputDb() const { return inPeakDb_; }

private:
    double fs_ = 48000.0;
    CompParams p_;
    float attCoef_ = 0, relCoef_ = 0, detCoef_ = 0;
    float makeupLin_ = 1;
    float state_ = 0;        // smoothed gain in dB (signed)
    float cut_ = 0;          // smoothed below-floor cut in dB (>= 0)
    float cutOpenCoef_ = 0, cutCloseCoef_ = 0;
    float env_ = 0;          // level detector
    float grPeak_ = 0, inPeakDb_ = -120;
};

} // namespace gib
