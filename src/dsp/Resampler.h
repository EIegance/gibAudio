// gibAudio - streaming fixed-ratio resampler (windowed sinc, interpolated polyphase table).
// Used around RNNoise, which only runs at 48 kHz. Output sample m is the input signal at
// input time m * inRate / outRate (no extra shift); producing it needs kHalf input samples
// past that point, so it comes out kHalf input samples "late" in a streaming setup.
#pragma once
#include <vector>

namespace gib {

class Resampler {
public:
    static constexpr int kHalf = 16;      // taps per side (32-tap kernel)
    static constexpr int kPhases = 256;   // table resolution (linear interpolation between phases)

    // Allocates (call off the audio thread). maxIn: most input samples per process() call.
    void prepare(double inRate, double outRate, int maxIn);
    void reset();
    bool identity() const { return identity_; }
    // Appends n input samples; writes every output sample that is now computable (at most
    // maxOut, which must cover n * outRate / inRate + 2) and returns how many it wrote.
    int process(const float* in, int n, float* out, int maxOut);

private:
    bool identity_ = true;
    double step_ = 1.0;                   // input samples per output sample
    std::vector<float> table_;            // (kPhases + 1) x (2 * kHalf)
    std::vector<float> buf_;              // pending input, buf_[0] = input time base_
    int len_ = 0;
    double pos_ = 0.0;                    // next output's input time, relative to buf_[0]
};

} // namespace gib
