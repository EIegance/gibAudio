#include "dsp/Oversampler.h"
#include "dsp/DspCommon.h"

namespace gib {

namespace {
double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}
} // namespace

void HalfbandFir::design(int taps, double beta) {
    M_ = (taps - 3) / 4;
    const int L = 4 * M_ + 3;
    const int c = (L - 1) / 2;
    const int ne = (L + 1) / 2;
    he_.assign(ne, 0.0f);
    double sum = 0.0;
    std::vector<double> h(ne);
    for (int k = 0; k < ne; ++k) {
        const int j = 2 * k;
        const double t = (j - c) * 0.5;   // half-integer offsets
        const double sinc = std::sin(kPi * t) / (kPi * t);
        const double r = 2.0 * j / (L - 1) - 1.0;
        const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / besselI0(beta);
        h[k] = 0.5 * sinc * w;
        sum += h[k];
    }
    for (int k = 0; k < ne; ++k) he_[k] = (float)(h[k] * 0.5 / sum);  // even branch sums to 0.5
    upHist_.init(ne);
    dnOdd_.init(ne);
    dnEven_.init(M_ + 1);
}

void HalfbandFir::reset() {
    upHist_.init(upHist_.len);
    dnOdd_.init(dnOdd_.len);
    dnEven_.init(dnEven_.len);
}

void HalfbandFir::up(const float* in, float* out, int n) {
    const int ne = (int)he_.size();
    const float* h = he_.data();
    for (int i = 0; i < n; ++i) {
        upHist_.push(in[i]);
        const float* x = upHist_.data();
        float acc = 0.0f;
        for (int k = 0; k < ne; ++k) acc += h[k] * x[k];
        out[2 * i] = 2.0f * acc;
        out[2 * i + 1] = x[M_];   // centre tap 0.5, times the interpolation gain of 2
    }
}

void HalfbandFir::down(const float* in, float* out, int n) {
    const int ne = (int)he_.size();
    const float* h = he_.data();
    for (int i = 0; i < n; ++i) {
        dnEven_.push(in[2 * i]);
        dnOdd_.push(in[2 * i + 1]);
        const float* o = dnOdd_.data();
        float acc = 0.0f;
        for (int k = 0; k < ne; ++k) acc += h[k] * o[k];
        out[i] = acc + 0.5f * dnEven_.data()[M_];
    }
}

void Oversampler::setFactor(int factorLog2) {
    log2_ = std::clamp(factorLog2, 0, 2);
    reset();
}

void Oversampler::prepare(int maxBlock) {
    s1_.design(63, 8.0);
    s2_.design(31, 7.0);   // second stage has a much wider relative transition band
    tmp_.assign((size_t)maxBlock * 2, 0.0f);
}

void Oversampler::reset() {
    s1_.reset();
    s2_.reset();
}

float Oversampler::latencySamples(int factorLog2) const {
    // Up delays by the filter's centre c, down by c - 1 (its output lands on the even sample),
    // both counted at the stage's high rate: (2c - 1) / 2 samples at the stage's low rate.
    if (factorLog2 <= 0) return 0.0f;
    float l = (float)s1_.centerDelay() - 0.5f;
    if (factorLog2 >= 2) l += ((float)s2_.centerDelay() - 0.5f) * 0.5f;
    return l;
}

void Oversampler::up(const float* in, float* out, int n) {
    if (log2_ == 0) { std::copy(in, in + n, out); return; }
    if (log2_ == 1) { s1_.up(in, out, n); return; }
    s1_.up(in, tmp_.data(), n);
    s2_.up(tmp_.data(), out, 2 * n);
}

void Oversampler::down(const float* in, float* out, int n) {
    if (log2_ == 0) { std::copy(in, in + n, out); return; }
    if (log2_ == 1) { s1_.down(in, out, n); return; }
    s2_.down(in, tmp_.data(), 2 * n);
    s1_.down(tmp_.data(), out, n);
}

} // namespace gib
