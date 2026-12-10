#include "dsp/Equalizer.h"
#include "dsp/DspCommon.h"

namespace gib {

namespace {
bool hasGain(EqType t) { return t == EqType::Bell || t == EqType::LowShelf || t == EqType::HighShelf; }
}

int Equalizer::bandCoeffs(const EqBand& b, double fs, BiquadCoeffs out[kMaxSections]) {
    const double f = std::clamp((double)b.freq, 10.0, fs * 0.49);
    const double q = std::clamp((double)b.q, 0.1, 40.0);
    switch ((EqType)b.type) {
    case EqType::Bell: out[0] = design::bell(fs, f, b.gainDb, q); return 1;
    case EqType::LowShelf: out[0] = design::lowShelf(fs, f, b.gainDb, q); return 1;
    case EqType::HighShelf: out[0] = design::highShelf(fs, f, b.gainDb, q); return 1;
    case EqType::Notch: out[0] = design::notch(fs, f, q); return 1;
    case EqType::LowCut:
    case EqType::HighCut: {
        const int order = std::clamp(b.slopeDbOct / 6, 2, 8) & ~1;
        const int n = order / 2;
        const bool hp = (EqType)b.type == EqType::LowCut;
        for (int k = 0; k < n; ++k) {
            // 12 dB/oct uses the band's Q (resonant cut); steeper slopes are Butterworth.
            const double sq = n == 1 ? q : design::butterworthQ(order, k);
            out[k] = hp ? design::highpass(fs, f, sq) : design::lowpass(fs, f, sq);
        }
        return n;
    }
    default: return 0;
    }
}

double Equalizer::responseDb(const EqParams& p, double fs, double f) {
    double db = 0.0;
    BiquadCoeffs c[kMaxSections];
    for (const auto& b : p.bands) {
        if (!b.enabled) continue;
        const int n = bandCoeffs(b, fs, c);
        for (int k = 0; k < n; ++k) db += design::magnitudeDb(c[k], fs, f);
    }
    return db + p.outputDb;
}

void Equalizer::prepare(double fs) {
    fs_ = fs;
    for (auto& b : bands_) b.dirty = true;
    setParams(p_);
    for (auto& b : bands_) {   // jump straight to targets on prepare
        b.logF = std::log(b.target.freq);
        b.gain = b.target.gainDb;
        b.q = b.target.q;
        updateBand(b, 1.0f);
    }
    reset();
}

void Equalizer::reset() {
    for (auto& b : bands_)
        for (auto& s : b.sec) s.reset();
}

void Equalizer::setParams(const EqParams& p) {
    p_ = p;
    for (int i = 0; i < kEqBands; ++i) {
        Band& b = bands_[i];
        const EqBand& t = p.bands[i];
        // Type/slope changes can't be smoothed: snap and rebuild the cascade.
        if (t.type != b.target.type || t.slopeDbOct != b.target.slopeDbOct || t.enabled != b.target.enabled) {
            b.logF = std::log(t.freq);
            b.gain = t.gainDb;
            b.q = t.q;
            b.dirty = true;
            if (!b.target.enabled && t.enabled)
                for (auto& s : b.sec) s.reset();
        }
        b.target = t;
    }
    outGain_ = dbToLin(p.outputDb);
}

void Equalizer::updateBand(Band& b, float k) {
    const float tLogF = std::log(std::max(1.0f, b.target.freq));
    const float dF = tLogF - b.logF, dG = b.target.gainDb - b.gain, dQ = b.target.q - b.q;
    const bool moving = std::fabs(dF) > 1e-4f || std::fabs(dG) > 1e-3f || std::fabs(dQ) > 1e-4f;
    if (!moving && !b.dirty) return;
    if (moving) {
        b.logF += dF * k;
        b.gain += dG * k;
        b.q += dQ * k;
        if (k >= 1.0f || (std::fabs(dF) < 1e-4f && std::fabs(dG) < 1e-3f && std::fabs(dQ) < 1e-4f)) {
            b.logF = tLogF;
            b.gain = b.target.gainDb;
            b.q = b.target.q;
        }
    }
    EqBand cur = b.target;
    cur.freq = std::exp(b.logF);
    cur.gainDb = b.gain;
    cur.q = b.q;
    BiquadCoeffs c[kMaxSections];
    const int n = bandCoeffs(cur, fs_, c);
    for (int i = 0; i < n; ++i) b.sec[i].c = c[i];
    b.numSections = n;
    // A bell/shelf at 0 dB is a no-op: skip it entirely to save CPU.
    const bool wasActive = b.active;
    b.active = b.target.enabled && !(hasGain((EqType)cur.type) && std::fabs(cur.gainDb) < 0.01f &&
                                    std::fabs(b.target.gainDb) < 0.01f);
    if (b.active && !wasActive)
        for (auto& s : b.sec) s.reset();   // state is stale after being skipped
    b.dirty = false;
}

void Equalizer::process(float* x, int n) {
    const float k = smoothStep(25.0f, fs_, n);
    for (auto& b : bands_) {
        if (!b.target.enabled) continue;
        updateBand(b, k);
        if (!b.active) continue;
        for (int s = 0; s < b.numSections; ++s) b.sec[s].processBlock(x, n);
    }
    if (outGain_ != 1.0f)
        for (int i = 0; i < n; ++i) x[i] *= outGain_;
}

} // namespace gib
