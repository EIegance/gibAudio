// gibAudio - noise gate with sidechain high-pass, hysteresis, hold and range.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Params.h"

namespace gib {

class Gate {
public:
    void prepare(double fs);
    void reset();
    void setParams(const GateParams& p);
    void process(float* x, int n);   // n <= kSubBlock

    // True once the gate has settled at its floor: downstream modules may idle.
    bool fullyClosed() const { return !open_ && gain_ <= floorGain_ * 1.001f; }
    bool isOpen() const { return open_; }

    // Telemetry for the last processed sub-block.
    float detectorDb() const { return detPeakDb_; }
    float gainDb() const;

private:
    double fs_ = 48000.0;
    GateParams p_;
    Biquad scHp_;
    float openLin_ = 0, closeLin_ = 0, floorGain_ = 0;
    float attCoef_ = 0, relCoef_ = 0, detRel_ = 0;
    int holdSamples_ = 0;

    float env_ = 0.0f;
    float gain_ = 0.0f;
    bool open_ = false;
    int holdLeft_ = 0;
    float detPeakDb_ = -120.0f;
};

} // namespace gib
