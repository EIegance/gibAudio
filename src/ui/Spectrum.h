// GibAudio - FFT spectrum analyzer (runs on the UI thread only, never in audio).
#pragma once
#include <complex>
#include <vector>

namespace gib::ui {

class Spectrum {
public:
    static constexpr int N = 4096;

    Spectrum();
    // x: newest N samples (oldest first). dt: seconds since last update.
    void update(const float* x, float fs, float dt);
    // Smoothed level (dB, 0 = full-scale sine) over [f0, f1], tilted by tiltDbOct around 1 kHz.
    float levelDb(float f0, float f1, float tiltDbOct = 4.5f) const;
    bool valid() const { return fs_ > 0; }

private:
    void fft(std::complex<float>* a) const;
    std::vector<float> window_, smooth_;
    std::vector<std::complex<float>> buf_, tw_;
    std::vector<int> rev_;
    float fs_ = 0;
};

} // namespace gib::ui
