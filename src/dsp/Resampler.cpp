#include "dsp/Resampler.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gib {

namespace {
double besselI0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 30; ++k) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
    }
    return s;
}
} // namespace

void Resampler::prepare(double inRate, double outRate, int maxIn) {
    identity_ = std::fabs(inRate - outRate) < 0.5;
    step_ = inRate / outRate;
    // cutoff (cycles per input sample): just under the lower Nyquist, so nothing aliases
    const double fc = 0.5 * std::min(1.0, outRate / inRate) * 0.93;
    const double beta = 7.0;   // Kaiser window: ~70 dB stopband for this length
    const int taps = 2 * kHalf;
    table_.assign((size_t)(kPhases + 1) * taps, 0.0f);
    for (int ph = 0; ph <= kPhases; ++ph) {
        const double frac = (double)ph / kPhases;   // output sits frac past input sample i0
        double sum = 0.0;
        for (int k = 0; k < taps; ++k) {
            const double x = (double)(k - kHalf + 1) - frac;   // tap k reads input i0 - kHalf + 1 + k
            const double sinc = x == 0.0 ? 1.0 : std::sin(2.0 * 3.141592653589793 * fc * x) / (3.141592653589793 * x) / (2.0 * fc);
            const double r = x / kHalf;
            const double w = std::fabs(r) >= 1.0 ? 0.0 : besselI0(beta * std::sqrt(1.0 - r * r)) / besselI0(beta);
            table_[(size_t)ph * taps + k] = (float)(sinc * w);
            sum += sinc * w;
        }
        for (int k = 0; k < taps; ++k) table_[(size_t)ph * taps + k] = (float)(table_[(size_t)ph * taps + k] / sum);   // unity DC gain
    }
    buf_.assign((size_t)maxIn + 4 * kHalf + 8, 0.0f);
    reset();
}

void Resampler::reset() {
    // kHalf - 1 zeros of history so the first output (input time 0) can use them
    std::fill(buf_.begin(), buf_.end(), 0.0f);
    len_ = kHalf - 1;
    pos_ = kHalf - 1;
}

int Resampler::process(const float* in, int n, float* out, int maxOut) {
    if (identity_) {
        const int c = std::min(n, maxOut);
        std::memcpy(out, in, sizeof(float) * (size_t)c);
        return c;
    }
    std::memcpy(buf_.data() + len_, in, sizeof(float) * (size_t)n);
    len_ += n;
    const int taps = 2 * kHalf;
    int produced = 0;
    while (produced < maxOut) {
        const int i0 = (int)pos_;
        if (i0 + kHalf >= len_) break;   // needs input up to i0 + kHalf
        const double ph = (pos_ - i0) * kPhases;
        const int p0 = std::min((int)ph, kPhases - 1);
        const float t = (float)(ph - p0);
        const float* a = &table_[(size_t)p0 * taps];
        const float* b = a + taps;
        const float* x = &buf_[(size_t)(i0 - kHalf + 1)];
        float acc = 0.0f;
        for (int k = 0; k < taps; ++k) acc += x[k] * (a[k] + t * (b[k] - a[k]));
        out[produced++] = acc;
        pos_ += step_;
    }
    // drop input no future output needs (keep kHalf - 1 samples before floor(pos))
    const int drop = std::max(0, (int)pos_ - (kHalf - 1));
    if (drop > 0) {
        std::memmove(buf_.data(), buf_.data() + drop, sizeof(float) * (size_t)(len_ - drop));
        len_ -= drop;
        pos_ -= drop;
    }
    return produced;
}

} // namespace gib
