#include "dsp/Biquad.h"
#include "dsp/DspCommon.h"

namespace gib::design {

namespace {
struct Pre {
    double cosw, sinw, alpha;
};
Pre pre(double fs, double f, double q) {
    f = std::clamp(f, 1.0, fs * 0.4999);
    q = std::max(q, 0.025);
    const double w0 = 2.0 * kPi * f / fs;
    return {std::cos(w0), std::sin(w0), std::sin(w0) / (2.0 * q)};
}
BiquadCoeffs norm(double b0, double b1, double b2, double a0, double a1, double a2) {
    const double inv = 1.0 / a0;
    return {b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv};
}
} // namespace

BiquadCoeffs lowpass(double fs, double f, double q) {
    auto [c, s, a] = pre(fs, f, q);
    return norm((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + a, -2 * c, 1 - a);
}

BiquadCoeffs highpass(double fs, double f, double q) {
    auto [c, s, a] = pre(fs, f, q);
    return norm((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + a, -2 * c, 1 - a);
}

BiquadCoeffs bell(double fs, double f, double gainDb, double q) {
    auto [c, s, a] = pre(fs, f, q);
    const double A = std::pow(10.0, gainDb / 40.0);
    return norm(1 + a * A, -2 * c, 1 - a * A, 1 + a / A, -2 * c, 1 - a / A);
}

BiquadCoeffs lowShelf(double fs, double f, double gainDb, double q) {
    auto [c, s, a] = pre(fs, f, q);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double sa = 2 * std::sqrt(A) * a;
    return norm(A * ((A + 1) - (A - 1) * c + sa), 2 * A * ((A - 1) - (A + 1) * c),
                A * ((A + 1) - (A - 1) * c - sa), (A + 1) + (A - 1) * c + sa,
                -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sa);
}

BiquadCoeffs highShelf(double fs, double f, double gainDb, double q) {
    auto [c, s, a] = pre(fs, f, q);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double sa = 2 * std::sqrt(A) * a;
    return norm(A * ((A + 1) + (A - 1) * c + sa), -2 * A * ((A - 1) + (A + 1) * c),
                A * ((A + 1) + (A - 1) * c - sa), (A + 1) - (A - 1) * c + sa,
                2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sa);
}

BiquadCoeffs notch(double fs, double f, double q) {
    auto [c, s, a] = pre(fs, f, q);
    return norm(1, -2 * c, 1, 1 + a, -2 * c, 1 - a);
}

BiquadCoeffs allpass(double fs, double f, double q) {
    auto [c, s, a] = pre(fs, f, q);
    return norm(1 - a, -2 * c, 1 + a, 1 + a, -2 * c, 1 - a);
}

double butterworthQ(int order, int k) {
    return 1.0 / (2.0 * std::sin((2.0 * k + 1.0) * kPi / (2.0 * order)));
}

std::complex<double> response(const BiquadCoeffs& c, double fs, double f) {
    const double w = 2.0 * kPi * f / fs;
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2.0 * w);
    return (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
}

double magnitudeDb(const BiquadCoeffs& c, double fs, double f) {
    return 20.0 * std::log10(std::max(std::abs(response(c, fs, f)), 1e-12));
}

} // namespace gib::design
