// GibAudio - small DSP helpers shared by all modules.
#pragma once
#include <algorithm>
#include <cmath>
#include <xmmintrin.h>
#include <pmmintrin.h>

namespace gib {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSubBlock = 32;          // parameter smoothing / telemetry granularity
constexpr int kMaxOversample = 4;

inline float dbToLin(float db) { return std::exp(db * 0.11512925464970229f); }   // ln(10)/20
inline float linToDb(float lin) { return 20.0f * std::log10(std::max(lin, 1e-9f)); }

// One-pole coefficient for time constant tau (ms) at sample rate fs.
inline float onePoleCoef(float ms, double fs) {
    if (ms <= 0.0f) return 0.0f;
    return (float)std::exp(-1.0 / (0.001 * ms * fs));
}

// Fraction to move toward a target per block of n samples for a time constant in ms.
inline float smoothStep(float ms, double fs, int n) {
    return 1.0f - (float)std::exp(-(double)n / (0.001 * ms * fs));
}

// Flush denormals to zero for the lifetime of the object (restores MXCSR after).
// Hosts like audiodg.exe own the thread, so we must put the old mode back.
class ScopedFlushDenormals {
public:
    ScopedFlushDenormals() : saved_(_mm_getcsr()) { _mm_setcsr(saved_ | 0x8040); } // FTZ | DAZ
    ~ScopedFlushDenormals() { _mm_setcsr(saved_); }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;
private:
    unsigned int saved_;
};

} // namespace gib
