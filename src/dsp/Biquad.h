// gibAudio - biquad filters (RBJ cookbook designs, transposed direct form II, double precision).
#pragma once
#include <complex>

namespace gib {

struct BiquadCoeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;   // a0 normalized to 1
};

struct Biquad {
    BiquadCoeffs c;
    double z1 = 0, z2 = 0;

    inline double process(double x) {
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    void processBlock(float* x, int n) {
        for (int i = 0; i < n; ++i) x[i] = (float)process(x[i]);
    }
    void reset() { z1 = z2 = 0; }
};

namespace design {
BiquadCoeffs lowpass(double fs, double f, double q);
BiquadCoeffs highpass(double fs, double f, double q);
BiquadCoeffs bell(double fs, double f, double gainDb, double q);
BiquadCoeffs lowShelf(double fs, double f, double gainDb, double q);
BiquadCoeffs highShelf(double fs, double f, double gainDb, double q);
BiquadCoeffs notch(double fs, double f, double q);
BiquadCoeffs allpass(double fs, double f, double q);

// Q of section k (0-based) of an even-order Butterworth filter.
double butterworthQ(int order, int k);

std::complex<double> response(const BiquadCoeffs& c, double fs, double f);
double magnitudeDb(const BiquadCoeffs& c, double fs, double f);
} // namespace design

} // namespace gib
