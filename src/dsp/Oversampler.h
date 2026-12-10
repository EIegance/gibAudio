// gibAudio - 2x/4x oversampling with polyphase halfband FIR filters.
// Linear phase, ~80 dB image rejection; latency 30.5 samples (2x) / 37.75 (4x) at the base rate.
#pragma once
#include <vector>

namespace gib {

class HalfbandFir {
public:
    void design(int taps, double kaiserBeta);  // taps must be 4M+3
    void reset();
    void up(const float* in, float* out, int n);     // n -> 2n
    void down(const float* in, float* out, int n);   // 2n -> n
    int centerDelay() const { return 2 * M_ + 1; }   // in high-rate samples

private:
    struct History {
        std::vector<float> buf;   // doubled ring: buf[pos + k] = sample k steps ago
        int pos = 0, len = 0;
        void init(int n) { len = n; buf.assign(2 * n, 0.0f); pos = 0; }
        void push(float v) { pos = (pos == 0 ? len : pos) - 1; buf[pos] = buf[pos + len] = v; }
        const float* data() const { return buf.data() + pos; }
    };
    std::vector<float> he_;   // even-indexed taps (the only non-trivial polyphase branch)
    int M_ = 0;
    History upHist_, dnOdd_, dnEven_;
};

class Oversampler {
public:
    // Allocates and designs filters. maxBlock = max base-rate samples per call.
    void prepare(int maxBlock);
    // 0 = off, 1 = 2x, 2 = 4x. Real-time safe (no allocation); resets filter state.
    void setFactor(int factorLog2);
    void reset();
    int factor() const { return 1 << log2_; }
    float latencySamples() const { return latencySamples(log2_); }   // at the base rate
    float latencySamples(int factorLog2) const;   // ...of another factor (after prepare)
    void up(const float* in, float* out, int n);     // out holds n * factor()
    void down(const float* in, float* out, int n);   // in holds n * factor()

private:
    int log2_ = 0;
    HalfbandFir s1_, s2_;
    std::vector<float> tmp_;
};

} // namespace gib
