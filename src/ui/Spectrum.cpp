#include "ui/Spectrum.h"
#include <algorithm>
#include <cmath>

namespace gib::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

Spectrum::Spectrum() : window_(N), smooth_(N / 2 + 1, -140.0f), buf_(N), tw_(N / 2), rev_(N) {
    for (int i = 0; i < N; ++i) window_[i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / (N - 1)));
    for (int i = 0; i < N / 2; ++i) tw_[i] = std::polar(1.0f, (float)(-2.0 * kPi * i / N));
    int bits = 0;
    while ((1 << bits) < N) ++bits;
    for (int i = 0; i < N; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        rev_[i] = r;
    }
}

void Spectrum::fft(std::complex<float>* a) const {
    for (int i = 0; i < N; ++i)
        if (i < rev_[i]) std::swap(a[i], a[rev_[i]]);
    for (int len = 2; len <= N; len <<= 1) {
        const int half = len / 2, step = N / len;
        for (int i = 0; i < N; i += len)
            for (int j = 0; j < half; ++j) {
                const std::complex<float> u = a[i + j], v = a[i + j + half] * tw_[j * step];
                a[i + j] = u + v;
                a[i + j + half] = u - v;
            }
    }
}

void Spectrum::update(const float* x, float fs, float dt) {
    fs_ = fs;
    for (int i = 0; i < N; ++i) buf_[i] = {x[i] * window_[i], 0.0f};
    fft(buf_.data());
    const float norm = 4.0f / N;            // full-scale sine -> 0 dB with a Hann window
    const float fall = 36.0f * dt;          // dB per frame of release
    for (int k = 0; k <= N / 2; ++k) {
        const float mag = std::abs(buf_[k]) * norm;
        const float db = 20.0f * std::log10(std::max(mag, 1e-7f));
        float& s = smooth_[k];
        s = db > s ? s + (db - s) * 0.6f : std::max(db, s - fall);
    }
}

float Spectrum::levelDb(float f0, float f1, float tilt) const {
    if (!valid()) return -140.0f;
    const float binHz = fs_ / N;
    const float fc = std::sqrt(f0 * f1);
    float v;
    const float k0 = f0 / binHz, k1 = f1 / binHz;
    if (k1 - k0 < 1.0f) {   // narrower than a bin: interpolate (low end of a log axis)
        const float k = std::clamp(fc / binHz, 0.0f, (float)(N / 2 - 1));
        const int i = (int)k;
        const float t = k - i;
        v = smooth_[i] * (1 - t) + smooth_[i + 1] * t;
    } else {
        v = -140.0f;
        for (int i = std::max(0, (int)std::ceil(k0)); i <= std::min(N / 2, (int)k1); ++i) v = std::max(v, smooth_[i]);
    }
    return v + tilt * std::log2(std::max(fc, 1.0f) / 1000.0f);
}

} // namespace gib::ui
