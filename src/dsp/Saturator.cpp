#include "dsp/Saturator.h"
#include "dsp/DspCommon.h"

namespace gib {

namespace {

inline float fastTanh(float x) {
    // Pade-style approximation, exact at 0, C1-continuous clamp at |x| = 3.
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

template <SatStyle S> inline float shapeRaw(float x) {
    if constexpr (S == SatStyle::WarmTube) {
        return fastTanh(x);
    } else if constexpr (S == SatStyle::Tape) {
        return 0.63661977f * std::atan(1.57079633f * x);
    } else if constexpr (S == SatStyle::TubeDrive) {
        return x >= 0.0f ? 1.0f - std::exp(-x) : -(1.0f - std::exp(1.5f * x)) * (1.0f / 1.5f);
    } else if constexpr (S == SatStyle::SoftClip) {
        const float c = std::clamp(x, -1.0f, 1.0f);
        return c - c * c * c * (1.0f / 3.0f);
    } else if constexpr (S == SatStyle::HardClip) {
        return std::clamp(x, -1.0f, 1.0f);
    } else if constexpr (S == SatStyle::Foldback) {
        return std::sin(x);
    } else {
        return x;
    }
}

// Each style has a little built-in asymmetry; the user's bias adds to it.
inline float styleBias(SatStyle s, float bias) {
    switch (s) {
    case SatStyle::WarmTube: return 0.15f + 0.5f * bias;
    case SatStyle::TubeDrive: return 0.10f + 0.5f * bias;
    default: return 0.5f * bias;
    }
}

template <SatStyle S> inline float shapeBiased(float x, float b, float off) {
    return shapeRaw<S>(x + b) - off;
}

} // namespace

float Saturator::shape(SatStyle s, float x, float bias) {
    const float b = styleBias(s, bias);
    switch (s) {
    case SatStyle::WarmTube: return shapeRaw<SatStyle::WarmTube>(x + b) - shapeRaw<SatStyle::WarmTube>(b);
    case SatStyle::Tape: return shapeRaw<SatStyle::Tape>(x + b) - shapeRaw<SatStyle::Tape>(b);
    case SatStyle::TubeDrive: return shapeRaw<SatStyle::TubeDrive>(x + b) - shapeRaw<SatStyle::TubeDrive>(b);
    case SatStyle::SoftClip: return shapeRaw<SatStyle::SoftClip>(x + b) - shapeRaw<SatStyle::SoftClip>(b);
    case SatStyle::HardClip: return shapeRaw<SatStyle::HardClip>(x + b) - shapeRaw<SatStyle::HardClip>(b);
    case SatStyle::Foldback: return shapeRaw<SatStyle::Foldback>(x + b) - shapeRaw<SatStyle::Foldback>(b);
    default: return x;
    }
}

float Saturator::autoGainFor(const SatBand& b) {
    constexpr int N = 64;
    constexpr float amp = 0.125f;   // -18 dBFS peak: a typical speech level
    const float drive = dbToLin(b.driveDb);
    float out[N], mean = 0.0f, inSq = 0.0f;
    for (int i = 0; i < N; ++i) {
        const float s = amp * (float)std::sin(2.0 * kPi * i / N);
        inSq += s * s;
        out[i] = shape((SatStyle)b.style, s * drive, b.bias);
        mean += out[i];
    }
    mean /= N;
    float outSq = 0.0f;
    for (float v : out) outSq += (v - mean) * (v - mean);
    if (outSq < 1e-12f) return 1.0f;
    return std::clamp(std::sqrt(inSq / outSq), 0.0625f, 4.0f);
}

void Saturator::prepare(double fs, int maxBlock) {
    fs_ = fs;
    maxBlock_ = maxBlock;
    const size_t cap = (size_t)maxBlock * kMaxOversample;
    up_.assign(cap, 0.0f);
    rest_.assign(cap, 0.0f);
    band_.assign(cap, 0.0f);
    sum_.assign(cap, 0.0f);
    os_.prepare(maxBlock);
    osLog2_ = -1;   // force rebuild
    dcR_ = 1.0f - (float)(2.0 * kPi * 5.0 / fs);
    setParams(p_);
    reset();
}

void Saturator::reset() {
    os_.reset();
    for (auto& x : xo_) x.reset();
    for (auto& row : comp_)
        for (auto& c : row) c.reset();
    for (auto& t : tapeLp_) t = 0.0f;
    dcX1_ = dcY1_ = 0.0f;
}

void Saturator::rebuild() {
    osFs_ = fs_ * os_.factor();
    const int nb = std::clamp(p_.numBands, 1, kSatMaxBands);
    float prev = 20.0f;
    for (int k = 0; k < nb - 1; ++k) {
        // Keep crossovers ordered and at least 1/6 octave apart.
        const float f = std::clamp(p_.crossoverHz[k], prev * 1.12f, 20000.0f);
        prev = f;
        xo_[k].set(osFs_, f);
        for (int b = 0; b < k; ++b) comp_[b][k].c = design::allpass(osFs_, f, 0.70710678);
    }
    tapeCoef_ = (float)std::exp(-2.0 * kPi * 16000.0 / osFs_);
}

void Saturator::setParams(const SatParams& p) {
    const bool topologyChanged = p.numBands != p_.numBands || p.oversampling != osLog2_;
    bool xoChanged = topologyChanged;
    for (int k = 0; k < kSatMaxBands - 1; ++k) xoChanged |= p.crossoverHz[k] != p_.crossoverHz[k];
    p_ = p;
    if (p.oversampling != osLog2_) {
        osLog2_ = std::clamp(p.oversampling, 0, 2);
        os_.setFactor(osLog2_);
    }
    if (xoChanged) rebuild();
    if (topologyChanged) {
        for (auto& x : xo_) x.reset();
        for (auto& row : comp_)
            for (auto& c : row) c.reset();
    }
    for (int b = 0; b < kSatMaxBands; ++b) {
        driveLin_[b] = dbToLin(p.bands[b].driveDb);
        outLin_[b] = dbToLin(p.bands[b].outputDb);
        autoLin_[b] = p.autoGain ? autoGainFor(p.bands[b]) : 1.0f;
    }
    globalOut_ = dbToLin(p.outputDb);
}

void Saturator::processBands(float* os, int m) {
    const int nb = std::clamp(p_.numBands, 1, kSatMaxBands);
    float* rest = rest_.data();
    float* band = band_.data();
    float* sum = sum_.data();
    std::copy(os, os + m, rest);
    std::fill(sum, sum + m, 0.0f);

    for (int b = 0; b < nb; ++b) {
        if (b < nb - 1) {
            LR4& xo = xo_[b];
            for (int i = 0; i < m; ++i) {
                const double v = rest[i];
                band[i] = (float)xo.lp2.process(xo.lp1.process(v));
                rest[i] = (float)xo.hp2.process(xo.hp1.process(v));
            }
            for (int k = b + 1; k < nb - 1; ++k) comp_[b][k].processBlock(band, m);
        } else {
            std::copy(rest, rest + m, band);
        }

        const SatBand& sb = p_.bands[b];
        if (!sb.enabled) {
            for (int i = 0; i < m; ++i) sum[i] += band[i];
            continue;
        }
        const SatStyle style = (SatStyle)std::clamp(sb.style, 0, (int)SatStyle::Count - 1);
        const float drive = driveLin_[b], gain = autoLin_[b] * outLin_[b], out = outLin_[b];
        const float mix = std::clamp(sb.mix, 0.0f, 1.0f);
        const float bias = styleBias(style, sb.bias);
        float& lp = tapeLp_[b];
        const float tc = tapeCoef_;

        auto run = [&]<SatStyle S>() {
            const float off = shapeRaw<S>(bias);
            for (int i = 0; i < m; ++i) {
                const float v = band[i];
                float y = shapeBiased<S>(v * drive, bias, off) * gain;
                if constexpr (S == SatStyle::Tape) { lp = y + tc * (lp - y); y = lp; }
                sum[i] += v * out + (y - v * out) * mix;
            }
        };
        switch (style) {
        case SatStyle::WarmTube: run.template operator()<SatStyle::WarmTube>(); break;
        case SatStyle::Tape: run.template operator()<SatStyle::Tape>(); break;
        case SatStyle::TubeDrive: run.template operator()<SatStyle::TubeDrive>(); break;
        case SatStyle::SoftClip: run.template operator()<SatStyle::SoftClip>(); break;
        case SatStyle::HardClip: run.template operator()<SatStyle::HardClip>(); break;
        case SatStyle::Foldback: run.template operator()<SatStyle::Foldback>(); break;
        default: break;
        }
    }

    const float gm = std::clamp(p_.mix, 0.0f, 1.0f);
    for (int i = 0; i < m; ++i) os[i] = (os[i] + (sum[i] - os[i]) * gm) * globalOut_;
}

void Saturator::process(float* x, int n) {
    const int m = n * os_.factor();
    float* os = up_.data();
    os_.up(x, os, n);
    processBands(os, m);
    os_.down(os, x, n);
    for (int i = 0; i < n; ++i) {   // DC blocker: bias creates a DC offset
        const float y = x[i] - dcX1_ + dcR_ * dcY1_;
        dcX1_ = x[i];
        dcY1_ = y;
        x[i] = y;
    }
}

} // namespace gib
