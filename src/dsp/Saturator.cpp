#include "dsp/Saturator.h"
#include "dsp/DspCommon.h"
#include <cstring>

namespace gib {

// Every style, in enum order. X(enum id, loop-gain bound used to keep feedback stable)
#define GIB_SAT_STYLES(X)                                                                           \
    X(WarmTube, 1.0f) X(Tape, 1.0f) X(TubeDrive, 1.0f) X(SoftClip, 1.0f) X(HardClip, 1.0f)           \
    X(Foldback, 1.0f) X(CleanTube, 1.0f) X(BrokenTube, 1.0f) X(WarmTape, 1.2f) X(WornTape, 2.0f)     \
    X(SoftIron, 1.0f) X(HeavyIron, 1.0f) X(CleanAmp, 1.0f) X(CrunchAmp, 2.7f) X(LeadAmp, 5.5f)       \
    X(Fuzz, 3.0f) X(DiodeClip, 1.0f) X(HalfRectify, 1.0f) X(Octave, 1.0f) X(Exciter, 2.3f)           \
    X(BitCrush, 1.0f) X(RateCrush, 1.0f) X(Radio, 1.7f) X(Telephone, 1.8f) X(Megaphone, 6.0f)        \
    X(BrokenSpeaker, 2.0f) X(Robot, 1.4f)

namespace {

using S = SatStyle;

// ---------------------------------------------------------------- style table
// cost: CPU of a band running the style, per oversampled sample, relative to Tube Warm (drive_tests --bench prints them).
const SatStyleInfo kInfo[(int)S::Count] = {
    {"Tube Warm", SatFamily::Tube, true, 1.0f, "more harmonics",
     "Smooth, slightly asymmetric tube stage. The all-round choice for warmth and body."},
    {"Tape Clean", SatFamily::Tape, true, 1.9f, "more compression",
     "Soft, rounded tape saturation with a gentle top-end roll-off. Subtle glue."},
    {"Tube Drive", SatFamily::Tube, true, 1.5f, "more bite",
     "A tube stage pushed hard: asymmetric, thick, with a forward midrange."},
    {"Soft Clip", SatFamily::Clip, true, 1.0f, "more density",
     "Rounds the peaks off. Makes a voice denser and louder without obvious distortion."},
    {"Hard Clip", SatFamily::Clip, true, 1.0f, "harder clipping",
     "Flat-tops the peaks. Loud, gritty and aggressive."},
    {"Foldback", SatFamily::Shape, true, 1.2f, "more folds",
     "Peaks fold back on themselves instead of clipping: hollow, metallic, synthetic."},
    {"Tube Glow", SatFamily::Tube, true, 1.1f, "more glow",
     "A very clean tube stage with twice the headroom: mostly second harmonic, for a little shine."},
    {"Tube Sputter", SatFamily::Tube, true, 1.7f, "more break-up",
     "A dying tube with a sagging supply: loud syllables choke and sputter."},
    {"Tape Mellow", SatFamily::Tape, true, 2.0f, "more compression",
     "Tape that saturates the highs first: tames sharp S sounds and rounds the top end."},
    {"Tape Worn", SatFamily::Tape, true, 2.2f, "more wear",
     "An old cassette: narrow band, squashed, dull highs and a slight flutter."},
    {"Iron Soft", SatFamily::Iron, true, 1.8f, "thicker lows",
     "A transformer: the lows saturate first, the rest stays clean. Thickens a thin voice."},
    {"Iron Heavy", SatFamily::Iron, true, 1.8f, "thicker, grittier",
     "An overloaded transformer: fat, compressed lows and a dense, gritty midrange."},
    {"Amp Edge", SatFamily::Amp, true, 1.6f, "more break-up",
     "A clean guitar amp at the edge of break-up, with a speaker's soft top end."},
    {"Amp Crunch", SatFamily::Amp, true, 2.2f, "more crunch",
     "Two gain stages and a speaker: crunchy, mid-forward, the classic distorted vocal."},
    {"Amp Hot", SatFamily::Amp, true, 2.7f, "more gain",
     "Three gain stages, tight lows: saturated and aggressive, but smooth on top."},
    {"Fuzz Box", SatFamily::Amp, true, 1.7f, "more fuzz",
     "A fuzz pedal: buzzy, square and asymmetric with a dark speaker tone."},
    {"Knee Clip", SatFamily::Clip, true, 1.1f, "harder clipping",
     "Clean up to half scale, then a short knee into a hard ceiling. Between Soft and Hard Clip."},
    {"Half Wave", SatFamily::Shape, true, 1.5f, "more rasp",
     "Cuts most of the lower half of the wave away: raspy and nasal, with strong even harmonics."},
    {"Octave Up", SatFamily::Shape, true, 1.3f, "more octave",
     "Flips the lower half of the wave up: adds a buzzing octave above the voice. Blend it in with MIX."},
    {"Air Exciter", SatFamily::Shape, true, 1.7f, "more sparkle",
     "Leaves the voice clean and adds new harmonics made from its top end only: presence and air."},
    {"Bit Crush", SatFamily::LoFi, false, 1.2f, "fewer bits",
     "Fewer and fewer volume steps: gritty digital noise, and quiet sounds drop out."},
    {"Rate Crush", SatFamily::LoFi, false, 1.7f, "lower sample rate",
     "Sample rate reduction from 16 kHz down to 700 Hz: ringing, bell-like digital artifacts."},
    {"Radio", SatFamily::LoFi, true, 2.1f, "more overload",
     "A small AM radio: 280 Hz to 3.6 kHz, driven into a soft overload."},
    {"Telephone", SatFamily::LoFi, true, 1.9f, "more overload",
     "A phone line: narrow, boxy and clipped."},
    {"Megaphone", SatFamily::LoFi, true, 2.7f, "louder horn",
     "A horn speaker: honky resonance, hard asymmetric overload."},
    {"Torn Speaker", SatFamily::LoFi, true, 1.6f, "from sputter to fuzz",
     "A speaker with a torn cone: quiet sounds cut out, loud ones rattle. Low drive sputters, high drive is a ragged fuzz."},
    {"Robot Ring", SatFamily::LoFi, false, 1.7f, "higher carrier pitch",
     "Ring modulation with a 30 to 670 Hz tone: the classic metallic robot voice."},
};

const S kOrder[(int)S::Count] = {
    S::CleanTube, S::WarmTube, S::TubeDrive, S::BrokenTube,
    S::Tape, S::WarmTape, S::WornTape,
    S::SoftIron, S::HeavyIron,
    S::CleanAmp, S::CrunchAmp, S::LeadAmp, S::Fuzz,
    S::SoftClip, S::DiodeClip, S::HardClip,
    S::Exciter, S::HalfRectify, S::Octave, S::Foldback,
    S::Radio, S::Telephone, S::Megaphone, S::BrokenSpeaker, S::BitCrush, S::RateCrush, S::Robot,
};

const float kSlope[(int)S::Count] = {
#define X(id, slope) slope,
    GIB_SAT_STYLES(X)
#undef X
};

// ---------------------------------------------------------------- shapers
inline float fastTanh(float x) {
    // Pade-style approximation, exact at 0, C1-continuous clamp at |x| = 3.
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
inline float cubic(float x) {
    const float c = std::clamp(x, -1.0f, 1.0f);
    return c - c * c * c * (1.0f / 3.0f);
}
inline float knee(float x) {   // linear to 0.5, quadratic knee, flat from 1.5
    const float a = std::fabs(x);
    if (a <= 0.5f) return x;
    if (a >= 1.5f) return x > 0.0f ? 1.0f : -1.0f;
    const float y = a - 0.5f * (a - 0.5f) * (a - 0.5f);
    return x > 0.0f ? y : -y;
}

template <S s> constexpr bool isTape2 = s == S::WarmTape || s == S::WornTape;
template <S s> constexpr bool isIron = s == S::SoftIron || s == S::HeavyIron;
template <S s> constexpr bool isAmp = s == S::CleanAmp || s == S::CrunchAmp || s == S::LeadAmp || s == S::Fuzz;
template <S s> constexpr bool isRect = s == S::HalfRectify || s == S::Octave;
template <S s> constexpr bool isBandLim = s == S::Radio || s == S::Telephone || s == S::Megaphone;
// Styles that work on the undriven signal (DRIVE sets something else than gain).
template <S s> constexpr bool isUnity = s == S::BitCrush || s == S::RateCrush || s == S::Robot;

// The memoryless core of a style.
template <S s> inline float nl(float x) {
    if constexpr (s == S::WarmTube) {
        return fastTanh(x);
    } else if constexpr (s == S::Tape) {
        return 0.63661977f * std::atan(1.57079633f * x);
    } else if constexpr (s == S::TubeDrive) {
        return x >= 0.0f ? 1.0f - std::exp(-x) : -(1.0f - std::exp(1.5f * x)) * (1.0f / 1.5f);
    } else if constexpr (s == S::SoftClip) {
        return cubic(x);
    } else if constexpr (s == S::HardClip) {
        return std::clamp(x, -1.0f, 1.0f);
    } else if constexpr (s == S::Foldback) {
        return std::sin(x);
    } else if constexpr (s == S::CleanTube) {
        return 2.0f * fastTanh(0.5f * x);
    } else if constexpr (s == S::BrokenTube) {
        return x >= 0.0f ? fastTanh(x) : 0.4f * fastTanh(2.5f * x);
    } else if constexpr (isTape2<s>) {
        return x / std::sqrt(1.0f + x * x);
    } else if constexpr (isIron<s> || s == S::Exciter) {
        return fastTanh(x);
    } else if constexpr (s == S::CleanAmp) {
        return x >= 0.0f ? fastTanh(x) : fastTanh(0.7f * x) * (1.0f / 0.7f);
    } else if constexpr (s == S::CrunchAmp) {
        return 0.24491866f - fastTanh(0.25f - 1.8f * fastTanh(1.5f * x));        // tanh(0.25)
    } else if constexpr (s == S::LeadAmp) {
        const float s2 = fastTanh(0.3f - 2.0f * fastTanh(2.0f * x)) - 0.29131261f;   // tanh(0.3)
        return fastTanh(-1.5f * s2);
    } else if constexpr (s == S::Fuzz) {
        return x >= 0.0f ? fastTanh(3.0f * x) : 0.7f * fastTanh(4.0f * x);
    } else if constexpr (s == S::DiodeClip || s == S::Telephone) {
        return knee(x);
    } else if constexpr (s == S::HalfRectify) {
        return x >= 0.0f ? fastTanh(x) : 0.15f * fastTanh(x);
    } else if constexpr (s == S::Octave) {
        return fastTanh(std::fabs(x));
    } else if constexpr (s == S::Radio) {
        return fastTanh(1.2f * x);
    } else if constexpr (s == S::Megaphone) {
        return x >= 0.0f ? 1.0f - std::exp(-2.0f * x) : -(1.0f - std::exp(3.0f * x)) * (1.0f / 1.5f);
    } else if constexpr (s == S::BrokenSpeaker) {
        return cubic(2.0f * (x - std::clamp(x, -0.1f, 0.1f)));
    } else {
        return x;
    }
}

// Each style has a little built-in asymmetry; the user's bias adds to it.
inline float styleBias(S s, float bias) {
    switch (s) {
    case S::WarmTube: return 0.15f + 0.5f * bias;
    case S::TubeDrive: return 0.10f + 0.5f * bias;
    case S::CleanTube: return 0.25f + 0.5f * bias;
    case S::BitCrush:
    case S::RateCrush:
    case S::Robot: return 0.0f;
    default: return 0.5f * bias;
    }
}

// ---------------------------------------------------------------- kernels
inline float lpK(double f, double fs) { return (float)(1.0 - std::exp(-2.0 * kPi * std::min(f, 0.45 * fs) / fs)); }
inline void svfCoef(float* c, double f, double q, double fs) {   // trapezoidal state-variable filter
    const double g = std::tan(kPi * std::min(f, 0.45 * fs) / fs), k = 1.0 / q;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    c[0] = (float)a1;
    c[1] = (float)(g * a1);
    c[2] = (float)(g * g * a1);
    c[3] = (float)k;
}
// Returns the lowpass output; hp gets the highpass output.
inline float svf(float* s, const float* c, float x, float& hp) {
    const float v3 = x - s[1];
    const float v1 = c[0] * s[0] + c[1] * v3;
    const float v2 = s[1] + c[1] * s[0] + c[2] * v3;
    s[0] = 2.0f * v1 - s[0];
    s[1] = 2.0f * v2 - s[1];
    hp = x - c[3] * v1 - v2;
    return v2;
}

void makeCoef(S style, double fs, float* c) {
    std::fill(c, c + Saturator::kCoefFloats, 0.0f);
    switch (style) {
    case S::Tape: c[0] = (float)std::exp(-2.0 * kPi * 16000.0 / fs); break;
    case S::BrokenTube:
        c[0] = lpK(8.0, fs);     // supply sag, ~20 ms
        c[1] = lpK(50.0, fs);    // removes the thump the sag causes
        break;
    case S::WarmTape:
    case S::WornTape: {
        const bool worn = style == S::WornTape;
        const double fe = worn ? 2200.0 : 3000.0;
        const float e = worn ? 1.2f : 0.5f;      // how much harder the highs hit the tape
        c[0] = lpK(fe, fs);
        c[1] = e;
        c[2] = lpK(fe / (1.0 + e), fs);          // exact inverse of the emphasis, after the shaper
        c[3] = 1.0f / (1.0f + e);
        c[4] = lpK(worn ? 4800.0 : 12000.0, fs);
        c[5] = lpK(worn ? 100.0 : 12.0, fs);
        c[6] = worn ? (float)(6.3 / fs) : 0.0f;  // flutter
        c[7] = worn ? 0.06f : 0.0f;
        c[8] = worn ? 1.6f : 1.0f;
        break;
    }
    case S::SoftIron: c[0] = lpK(160.0, fs); c[1] = 2.2f; c[2] = 1.0f / 2.2f; c[3] = 2.0f; c[4] = 0.5f; break;
    case S::HeavyIron: c[0] = lpK(280.0, fs); c[1] = 4.0f; c[2] = 0.25f; c[3] = 1.0f; c[4] = 1.0f; break;
    case S::CleanAmp: c[0] = lpK(90.0, fs); c[1] = lpK(6500.0, fs); c[2] = 1.0f; break;
    case S::CrunchAmp: c[0] = lpK(180.0, fs); c[1] = lpK(5200.0, fs); c[2] = lpK(9000.0, fs); break;
    case S::LeadAmp: c[0] = lpK(300.0, fs); c[1] = lpK(4200.0, fs); c[2] = lpK(6500.0, fs); break;
    case S::Fuzz: c[0] = lpK(70.0, fs); c[1] = lpK(3600.0, fs); c[2] = lpK(8000.0, fs); break;
    case S::HalfRectify:
    case S::Octave: c[0] = lpK(45.0, fs); break;
    case S::Exciter: c[0] = lpK(2200.0, fs); break;
    case S::BitCrush: c[0] = 1.0f / 256.0f; break;
    case S::RateCrush: c[0] = (float)(16000.0 / fs); break;
    case S::Robot: c[0] = (float)(30.0 / fs); break;
    case S::Radio: svfCoef(c, 280.0, 0.8, fs); svfCoef(c + 4, 3600.0, 1.0, fs); c[8] = 1.0f; break;
    case S::Telephone: svfCoef(c, 420.0, 1.0, fs); svfCoef(c + 4, 3000.0, 1.2, fs); c[8] = 1.0f; break;
    case S::Megaphone: svfCoef(c, 650.0, 1.3, fs); svfCoef(c + 4, 3000.0, 2.0, fs); c[8] = 1.0f; break;
    case S::BrokenSpeaker: c[0] = lpK(140.0, fs); c[1] = lpK(4500.0, fs); break;
    default: break;
    }
}

// One sample of a style. d = driven input (+ feedback), b = bias, off = the shaper's
// output for an input of exactly b (so silence stays silence), drv = the drive gain.
template <S s> inline float kern(float* st, const float* c, float d, float b, float off, float drv) {
    (void)st; (void)c; (void)drv;
    if constexpr (s == S::Tape) {
        const float y = nl<s>(d + b) - off;
        st[0] = y + c[0] * (st[0] - y);
        return st[0];
    } else if constexpr (s == S::BrokenTube) {
        float y = nl<s>(d + b - 1.2f * st[0]) - off;
        st[0] += c[0] * (std::min(std::fabs(d), 2.0f) * 0.4f - st[0]);
        st[1] += c[1] * (y - st[1]);
        return y - st[1];
    } else if constexpr (isTape2<s>) {
        st[0] += c[0] * (d - st[0]);
        float y = nl<s>(c[8] * (d + c[1] * (d - st[0])) + b) - off;
        st[1] += c[2] * (y - st[1]);
        y = (y + c[1] * st[1]) * c[3];
        st[2] += c[4] * (y - st[2]);
        y = st[2];
        st[3] += c[5] * (y - st[3]);
        y -= st[3];
        if constexpr (s == S::WornTape) {
            st[4] += c[6];
            if (st[4] >= 1.0f) st[4] -= 1.0f;
            y *= 1.0f - c[7] * (4.0f * std::fabs(st[4] - 0.5f));
        }
        return y;
    } else if constexpr (isIron<s>) {
        st[0] += c[0] * (d - st[0]);
        const float y = d - st[0] + (fastTanh(c[1] * st[0] + b) - off) * c[2];
        return c[3] * fastTanh(y * c[4]);
    } else if constexpr (isAmp<s>) {
        st[0] += c[0] * (d - st[0]);
        const float y = nl<s>(d - st[0] + b) - off;
        st[1] += c[1] * (y - st[1]);
        st[2] += c[2] * (st[1] - st[2]);
        return st[2];
    } else if constexpr (isRect<s>) {
        float y = nl<s>(d + b) - off;
        st[0] += c[0] * (y - st[0]);
        y -= st[0];
        st[1] += c[0] * (y - st[1]);
        return y - st[1];
    } else if constexpr (s == S::Exciter) {
        st[0] += c[0] * (d - st[0]);
        float h = d - st[0];
        st[1] += c[0] * (h - st[1]);
        h -= st[1];
        return 2.0f * fastTanh(0.5f * d) + 0.5f * (fastTanh(2.5f * h + b) - off);
    } else if constexpr (s == S::BitCrush) {
        const float q = c[0] * drv;
        const float t = d / (q * drv);
        const float r = (float)(int)(t + (t >= 0.0f ? 0.5f : -0.5f));
        return std::clamp(r * q, -2.0f, 2.0f);
    } else if constexpr (s == S::RateCrush) {
        st[1] += c[0] * std::sqrt(std::sqrt(drv)) / drv;
        if (st[1] >= 1.0f) {
            st[1] -= 1.0f;
            if (st[1] >= 1.0f) st[1] = 0.0f;
            st[0] = d / drv;
        }
        return st[0];
    } else if constexpr (s == S::Robot) {
        st[0] += c[0] * drv / std::sqrt(std::sqrt(drv));
        if (st[0] >= 1.0f) st[0] -= std::floor(st[0]);
        const float t = 2.0f * st[0] - 1.0f;
        return d / drv * (4.0f * t * (1.0f - std::fabs(t))) * 1.4f;
    } else if constexpr (isBandLim<s>) {
        float hp, hp2;
        svf(st, c, d, hp);
        const float y = nl<s>(c[8] * hp + b) - off;
        return svf(st + 2, c + 4, y, hp2);
    } else if constexpr (s == S::BrokenSpeaker) {
        st[0] += c[0] * (d - st[0]);
        const float y = nl<s>(d - st[0] + b) - off;
        st[1] += c[1] * (y - st[1]);
        return st[1];
    } else {
        return nl<s>(d + b) - off;
    }
}

struct KIn {
    const float* in;
    float* y;
    int m;
    float drv, dDrv, b, dB, off, dOff;
};
struct FbIo {
    float* dl;
    int mask, w;
    float delay, dDelay, g, dG, lp, lpK;
};

template <S s> void runStyle(float* stp, const float* c, const KIn& k, FbIo* fb) {
    float st[Saturator::kStateFloats];
    std::memcpy(st, stp, sizeof(st));
    float drv = k.drv, b = k.b, off = k.off;
    if (!fb) {
        for (int i = 0; i < k.m; ++i) {
            k.y[i] = kern<s>(st, c, k.in[i] * drv, b, off, drv);
            drv += k.dDrv;
            b += k.dB;
            off += k.dOff;
        }
    } else {
        float delay = fb->delay, g = fb->g, lp = fb->lp;
        int w = fb->w;
        const int mask = fb->mask;
        float* dl = fb->dl;
        for (int i = 0; i < k.m; ++i) {
            const float rd = (float)(w + mask + 1) - delay;
            const int i0 = (int)rd;
            const float fr = rd - (float)i0;
            const float a = dl[i0 & mask];
            const float v = a + fr * (dl[(i0 + 1) & mask] - a);
            const float y = kern<s>(st, c, k.in[i] * drv + g * v, b, off, drv);
            k.y[i] = y;
            const float tap = std::clamp(isUnity<s> ? y * drv : y, -2.0f, 2.0f);
            lp += fb->lpK * (tap - lp);
            dl[w & mask] = lp;
            w = (w + 1) & mask;
            drv += k.dDrv;
            b += k.dB;
            off += k.dOff;
            delay += fb->dDelay;
            g += fb->dG;
        }
        fb->w = w;
        fb->lp = lp;
    }
    std::memcpy(stp, st, sizeof(st));
}

void runAny(S style, float* st, const float* c, const KIn& k, FbIo* fb) {
    switch (style) {
#define X(id, slope) case S::id: runStyle<S::id>(st, c, k, fb); break;
        GIB_SAT_STYLES(X)
#undef X
    default: std::copy(k.in, k.in + k.m, k.y); break;
    }
}

// The shaper's output at rest for a bias of b (see kern).
float offOf(S style, float b) {
    switch (style) {
    case S::SoftIron:
    case S::HeavyIron:
    case S::Exciter: return fastTanh(b);
    case S::BitCrush:
    case S::RateCrush:
    case S::Robot: return 0.0f;
#define X(id, slope) case S::id: return nl<S::id>(b);
        X(WarmTube, 0) X(Tape, 0) X(TubeDrive, 0) X(SoftClip, 0) X(HardClip, 0) X(Foldback, 0) X(CleanTube, 0) X(BrokenTube, 0)
        X(WarmTape, 0) X(WornTape, 0) X(CleanAmp, 0) X(CrunchAmp, 0) X(LeadAmp, 0) X(Fuzz, 0) X(DiodeClip, 0) X(HalfRectify, 0)
        X(Octave, 0) X(Radio, 0) X(Telephone, 0) X(Megaphone, 0) X(BrokenSpeaker, 0)
#undef X
    default: return 0.0f;
    }
}

inline S clampStyle(int s) { return (S)std::clamp(s, 0, (int)S::Count - 1); }

// One period (256 samples at 48 kHz) of the 21 harmonics of 187.5 Hz.
struct SineTable {
    float v[256];
    SineTable() {
        for (int i = 0; i < 256; ++i) v[i] = (float)std::sin(2.0 * kPi * i / 256.0);
    }
};
const SineTable kSine;

} // namespace

const SatStyleInfo& satStyleInfo(SatStyle s) { return kInfo[(int)clampStyle((int)s)]; }
const SatStyle* satStyleOrder() { return kOrder; }
const char* toString(SatFamily f) {
    static const char* const names[] = {"TUBE", "TAPE", "IRON", "AMP", "CLIP", "SHAPE", "LO-FI"};
    return (int)f >= 0 && (int)f < (int)SatFamily::Count ? names[(int)f] : "?";
}

bool Saturator::timeBased(SatStyle s) { return s == S::RateCrush || s == S::Robot; }

float Saturator::shape(SatStyle s, float x, float bias) {
    const float b = styleBias(s, bias);
    switch (s) {
    // Transformers saturate the lows only: draw a half-and-half mix of both paths.
    case S::SoftIron: return 2.0f * fastTanh(0.5f * (0.5f * x + 0.5f * (fastTanh(2.2f * x + b) - fastTanh(b)) * (1.0f / 2.2f)));
    case S::HeavyIron: return fastTanh(0.5f * x + 0.5f * (fastTanh(4.0f * x + b) - fastTanh(b)) * 0.25f);
    case S::Exciter: return 2.0f * fastTanh(0.5f * x) + 0.5f * (fastTanh(2.5f * x + b) - fastTanh(b));
    case S::BitCrush:
    case S::RateCrush:
    case S::Robot: return x;
#define X(id, slope) case S::id: return nl<S::id>(x + b) - nl<S::id>(b);
        X(WarmTube, 0) X(Tape, 0) X(TubeDrive, 0) X(SoftClip, 0) X(HardClip, 0) X(Foldback, 0) X(CleanTube, 0) X(BrokenTube, 0)
        X(WarmTape, 0) X(WornTape, 0) X(CleanAmp, 0) X(CrunchAmp, 0) X(LeadAmp, 0) X(Fuzz, 0) X(DiodeClip, 0) X(HalfRectify, 0)
        X(Octave, 0) X(Radio, 0) X(Telephone, 0) X(Megaphone, 0) X(BrokenSpeaker, 0)
#undef X
    default: return x;
    }
}

float Saturator::autoGainFor(const SatBand& b, float loHz, float hiHz) {
    // Voice-like tone: the harmonics of 187.5 Hz that fall inside the band, falling
    // 6 dB per octave, at the RMS of a -18 dBFS sine. Run through the real kernel at 48 kHz.
    constexpr int N = 256, H = 21, kSettle = 3;
    constexpr double f0 = 187.5;
    float sig[N] = {};
    int used = 0;
    for (int h = 1; h <= H; ++h) {
        if (h * f0 < loHz || h * f0 > hiHz) continue;
        ++used;
        const int ph = (h * h * 37) & 255;   // spread phases: low crest factor
        const float a = 1.0f / (float)h;
        for (int i = 0; i < N; ++i) sig[i] += a * kSine.v[(i * h + ph) & 255];
    }
    if (!used) {
        const int h = std::clamp((int)(std::sqrt((double)loHz * hiHz) / f0 + 0.5), 1, H);
        for (int i = 0; i < N; ++i) sig[i] = kSine.v[(i * h) & 255];
    }
    float inSq = 0.0f;
    for (float v : sig) inSq += v * v;
    const float norm = 0.125f * 0.70710678f / std::sqrt(inSq / N);
    for (float& v : sig) v *= norm;
    inSq = N * 0.125f * 0.125f * 0.5f;

    const S style = clampStyle(b.style);
    if (style == S::Robot) return 1.0f;   // a ring modulator keeps the level by itself (and its carrier is slower than this test)
    float st[kStateFloats] = {}, c[kCoefFloats], out[N];
    makeCoef(style, 48000.0, c);
    const float bias = styleBias(style, b.bias);
    KIn k{sig, out, N, dbToLin(b.driveDb), 0.0f, bias, 0.0f, offOf(style, bias), 0.0f};
    for (int r = 0; r <= kSettle; ++r) runAny(style, st, c, k, nullptr);
    float mean = 0.0f, outSq = 0.0f;
    for (float v : out) mean += v;
    mean /= N;
    for (float v : out) outSq += (v - mean) * (v - mean);
    if (outSq < 1e-12f) return 1.0f;
    return std::clamp(std::sqrt(inSq / outSq), 0.0625f, 4.0f);
}

SatCost Saturator::costEstimate(const SatParams& p) {
    // Fitted to drive_tests --bench. One unit = a band running Tube Warm without oversampling
    // (about 0.012 % of one core at 48 kHz on a 2020s desktop CPU).
    SatCost c;
    const int nb = std::clamp(p.numBands, 1, kSatMaxBands);
    const float osf = (float)(1 << std::clamp(p.oversampling, 0, 2));
    bool mod = false;
    for (int b = 0; b < nb; ++b) {
        const SatBand& sb = p.bands[b];
        float w = 0.1f;                                               // summing
        if (b < nb - 1) w += 1.8f + 1.1f * (float)(nb - 2 - b);       // crossover + allpass compensation
        if (sb.enabled) {
            w += satStyleInfo(clampStyle(sb.style)).cost;
            if (sb.feedback > 0.0f) w += 1.0f;
            bool m = sb.dynamics != 0.0f;
            for (int t = 0; t < kSatModTargets; ++t) m |= sb.lfoDepth[t] != 0.0f || sb.envDepth[t] != 0.0f;
            if (m) c.modulation += 0.4f;
            mod |= m;
        }
        if (nb > 1 && p.mix < 1.0f) w += 0.15f;                       // phase-matched dry sum
        c.band[b] = w * osf;
    }
    if (mod) c.modulation += 0.1f;
    c.oversampling = p.oversampling <= 0 ? 0.0f : p.oversampling == 1 ? 5.2f : 10.8f;
    c.base = 2.1f + 0.6f * osf;
    return c;
}

// ---------------------------------------------------------------- setup
void Saturator::prepare(double fs, int maxBlock) {
    fs_ = fs;
    maxBlock_ = maxBlock;
    const size_t cap = (size_t)maxBlock * kMaxOversample;
    for (auto* v : {&up_, &rest_, &bandBuf_, &sum_, &dry_, &y_, &y2_}) v->assign(cap, 0.0f);
    size_t dlLen = 256;
    while ((double)dlLen < fs * kMaxOversample / 40.0 + 8.0) dlLen *= 2;   // lowest feedback pitch: 40 Hz
    for (auto& b : band_) b.dl.assign(dlLen, 0.0f);
    os_.prepare(maxBlock);
    osLog2_ = -1;   // force a rebuild
    dcR_ = 1.0f - (float)(2.0 * kPi * 5.0 / fs);
    lfoPhase_ = 0.0;
    setParams(p_);
    reset();
}

void Saturator::makeSlot(Slot& s, int style) {
    s.style = (int)clampStyle(style);
    std::fill(s.st, s.st + kStateFloats, 0.0f);
    makeCoef((S)s.style, osFs_, s.coef);
}

void Saturator::rebuildCrossovers() {
    for (int k = 0; k < nb_ - 1; ++k) {
        const float f = xoCur_[k];
        xo_[k].set(osFs_, f);
        for (int b = 0; b < k; ++b) comp_[b][k].c = design::allpass(osFs_, f, 0.70710678);
    }
    for (int b = 0; b < nb_; ++b) {
        Band& bd = band_[b];
        bd.loHz = b > 0 ? xoCur_[b - 1] : 20.0f;
        bd.hiHz = b < nb_ - 1 ? xoCur_[b] : 20000.0f;
        bd.toneK = lpK(std::clamp(std::sqrt((double)bd.loHz * bd.hiHz), 200.0, 5000.0), osFs_);
    }
}

// Switches to the requested band count / oversampling. Clears all signal state.
void Saturator::applyTopology() {
    nb_ = std::clamp(p_.numBands, 1, kSatMaxBands);
    const int os = std::clamp(p_.oversampling, 0, 2);
    if (os != osLog2_) {
        osLog2_ = os;
        os_.setFactor(os);
    }
    osFs_ = fs_ * os_.factor();
    float prev = 20.0f;
    for (int k = 0; k < kSatMaxBands - 1; ++k) {
        // Keep crossovers ordered and at least 1/6 octave apart.
        xoCur_[k] = prev = std::clamp(p_.crossoverHz[k], prev * 1.12f, 20000.0f);
    }
    rebuildCrossovers();
    os_.reset();
    for (auto& x : xo_) x.reset();
    for (auto& row : comp_)
        for (auto& c : row) c.reset();
    for (auto& bd : band_) {
        makeSlot(bd.a, bd.wantStyle);
        bd.xf = 0.0f;
        bd.toneLp = bd.fbLp = 0.0f;
        bd.dynEnvDb = -90.0f;
        bd.on = bd.fbOn = false;
    }
    dcX1_ = dcY1_ = 0.0f;
    envOut_ = 0.0f;
    fresh_ = true;
}

void Saturator::reset() {
    applyTopology();
    fade_ = 1.0f;
}

void Saturator::updateAutoGain(int b) {
    Band& bd = band_[b];
    const SatBand& sb = p_.bands[b];
    if (!p_.autoGain) {
        bd.agStyle = -1;
        bd.autoWant = 1.0f;
        return;
    }
    // Band edges of the requested layout.
    const int nb = std::clamp(p_.numBands, 1, kSatMaxBands);
    float lo = 20.0f, hi = 20000.0f, prev = 20.0f;
    for (int k = 0; k < nb - 1; ++k) {
        prev = std::clamp(p_.crossoverHz[k], prev * 1.12f, 20000.0f);
        if (k == b - 1) lo = prev;
        if (k == b) hi = prev;
    }
    if (bd.agStyle == bd.wantStyle && bd.agDrive == sb.driveDb && bd.agBias == sb.bias && bd.agLo == lo && bd.agHi == hi) return;
    bd.agStyle = bd.wantStyle;
    bd.agDrive = sb.driveDb;
    bd.agBias = sb.bias;
    bd.agLo = lo;
    bd.agHi = hi;
    SatBand t = sb;
    t.style = bd.wantStyle;
    bd.autoWant = autoGainFor(t, lo, hi);
}

void Saturator::setParams(const SatParams& p) {
    p_ = p;
    const int nb = std::clamp(p.numBands, 1, kSatMaxBands);
    for (int b = 0; b < kSatMaxBands; ++b) {
        band_[b].wantStyle = (int)clampStyle(p.bands[b].style);
        if (b < nb) updateAutoGain(b);
    }
}

// ---------------------------------------------------------------- processing
// Control-rate work, once per process() call: modulation sources and crossover glide.
void Saturator::control(int n, float inPeak) {
    ctlN_ = n;
    // LFO
    const double rate = std::clamp(p_.lfoRateHz, 0.01f, 40.0f);
    lfoPhase_ += rate * n / fs_;
    if (lfoPhase_ >= 1.0) {
        lfoPhase_ -= std::floor(lfoPhase_);
        rng_ = rng_ * 1664525u + 1013904223u;
        lfoRandA_ = lfoRandB_;
        lfoRandB_ = (float)((int32_t)rng_) * (1.0f / 2147483648.0f);
    }
    const float ph = (float)lfoPhase_;
    switch ((SatLfoShape)p_.lfoShape) {
    case SatLfoShape::Triangle: lfoRaw_ = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; break;
    case SatLfoShape::Square: lfoRaw_ = ph < 0.5f ? 1.0f : -1.0f; break;
    case SatLfoShape::Random: lfoRaw_ = lfoRandA_ + (lfoRandB_ - lfoRandA_) * ph; break;
    default: lfoRaw_ = (float)std::sin(2.0 * kPi * lfoPhase_); break;
    }
    lfoOut_ += (lfoRaw_ - lfoOut_) * (fresh_ ? 1.0f : smoothStep(3.0f, fs_, n));   // slews the square's edges
    // Envelope follower: input peak, -48..-6 dBFS -> 0..1
    const float target = std::clamp((linToDb(inPeak) + 48.0f) * (1.0f / 42.0f), 0.0f, 1.0f);
    const float ms = target > envOut_ ? std::max(p_.envAttackMs, 0.1f) : std::max(p_.envReleaseMs, 1.0f);
    envOut_ += (target - envOut_) * smoothStep(ms, fs_, n);

    // Crossovers glide to where the user dragged them.
    bool moved = false;
    float prev = 20.0f;
    const float k = smoothStep(25.0f, fs_, n);
    for (int i = 0; i < nb_ - 1; ++i) {
        const float t = prev = std::clamp(p_.crossoverHz[i], prev * 1.12f, 20000.0f);
        if (xoCur_[i] == t) continue;
        xoCur_[i] += (t - xoCur_[i]) * k;
        if (std::fabs(xoCur_[i] - t) < 0.0005f * t) xoCur_[i] = t;
        moved = true;
    }
    if (moved) rebuildCrossovers();
}

void Saturator::runSlot(Band& bd, Slot& s, const float* in, float* y, int m, bool isCurrent, float drive1, float bias1, float off1, float fb1,
                        float delay1) {
    const float inv = 1.0f / (float)m;
    float& rB = isCurrent ? bd.rBias : bd.rBiasB;
    float& rO = isCurrent ? bd.rOff : bd.rOffB;
    const KIn k{in, y, m, bd.rDrive, (drive1 - bd.rDrive) * inv, rB, (bias1 - rB) * inv, rO, (off1 - rO) * inv};
    rB = bias1;
    rO = off1;
    const bool fbOn = isCurrent && (fb1 > 0.0f || bd.rFb > 0.0f);
    if (isCurrent && fbOn != bd.fbOn) {
        bd.fbOn = fbOn;
        if (fbOn) {   // nothing stale from the last time feedback was in use
            std::fill(bd.dl.begin(), bd.dl.end(), 0.0f);
            bd.fbLp = 0.0f;
        }
    }
    if (fbOn) {
        FbIo fb{bd.dl.data(), (int)bd.dl.size() - 1, bd.fbW, bd.rDelay, (delay1 - bd.rDelay) * inv, bd.rFb, (fb1 - bd.rFb) * inv, bd.fbLp,
                lpK(7000.0, osFs_)};
        runAny((S)s.style, s.st, s.coef, k, &fb);
        bd.fbW = fb.w;
        bd.fbLp = fb.lp;
    } else {
        runAny((S)s.style, s.st, s.coef, k, nullptr);
    }
}

void Saturator::processBands(float* os, int m) {
    const int n = ctlN_;
    float* rest = rest_.data();
    float* band = bandBuf_.data();
    float* sum = sum_.data();
    float* y = y_.data();
    const float inv = 1.0f / (float)m;
    const float ks = fresh_ ? 1.0f : smoothStep(15.0f, fs_, n);

    // Global mix / output.
    mixCur_ += (std::clamp(p_.mix, 0.0f, 1.0f) - mixCur_) * ks;
    outCurDb_ += (p_.outputDb - outCurDb_) * ks;
    const float gMix1 = mixCur_, gOut1 = dbToLin(outCurDb_);
    if (fresh_) { rGMix_ = gMix1; rGOut_ = gOut1; }
    const bool needDry = nb_ > 1 && (gMix1 < 0.9999f || rGMix_ < 0.9999f);
    float* dry = nb_ > 1 ? dry_.data() : os;   // one band: nothing is phase-shifted, the input is the dry signal
    if (needDry) std::fill(dry, dry + m, 0.0f);

    std::copy(os, os + m, rest);
    std::fill(sum, sum + m, 0.0f);

    for (int b = 0; b < nb_; ++b) {
        if (b < nb_ - 1) {
            LR4& xo = xo_[b];
            for (int i = 0; i < m; ++i) {
                const double v = rest[i];
                band[i] = (float)xo.lp2.process(xo.lp1.process(v));
                rest[i] = (float)xo.hp2.process(xo.hp1.process(v));
            }
            for (int k = b + 1; k < nb_ - 1; ++k) comp_[b][k].processBlock(band, m);
        } else {
            std::copy(rest, rest + m, band);
        }
        if (needDry)
            for (int i = 0; i < m; ++i) dry[i] += band[i];

        Band& bd = band_[b];
        const SatBand& sb = p_.bands[b];
        const bool en = sb.enabled != 0;

        // ---- base values glide towards the knobs
        bd.mix += ((en ? std::clamp(sb.mix, 0.0f, 1.0f) : 0.0f) - bd.mix) * ks;
        bd.outDb += ((en ? sb.outputDb : 0.0f) - bd.outDb) * ks;
        if (!en && bd.mix < 1e-4f && std::fabs(bd.outDb) < 0.01f) {   // settled at clean: fast path
            bd.mix = bd.outDb = 0.0f;
            bd.rMix = 0.0f;
            bd.rOut = 1.0f;
            bd.on = false;
            for (int i = 0; i < m; ++i) sum[i] += band[i];
            continue;
        }
        const bool start = !bd.on || fresh_;   // (re)starting: no ramps from stale values, clean state
        if (!bd.on) {
            makeSlot(bd.a, bd.wantStyle);
            bd.xf = 0.0f;
            bd.toneLp = bd.fbLp = 0.0f;
            bd.dynEnvDb = -90.0f;
            bd.fbOn = false;
            bd.on = true;
        }
        const float kp = start ? 1.0f : ks;
        bd.driveDb += (sb.driveDb - bd.driveDb) * kp;
        bd.bias += (std::clamp(sb.bias, -1.0f, 1.0f) - bd.bias) * kp;
        bd.tone += (std::clamp(sb.tone, -1.0f, 1.0f) - bd.tone) * kp;
        bd.fb += (std::clamp(sb.feedback, 0.0f, 1.0f) - bd.fb) * kp;
        const float delayT = std::clamp((float)osFs_ / std::clamp(sb.feedbackHz, 40.0f, 4000.0f), 2.0f, (float)bd.dl.size() - 4.0f);
        bd.fbDelay += (delayT - bd.fbDelay) * (start ? 1.0f : smoothStep(60.0f, fs_, n));

        // ---- style change: the old kernel keeps running in slot b while it fades out
        if (bd.a.style != bd.wantStyle && (bd.xf <= 0.0f || start)) {
            if (start) {
                makeSlot(bd.a, bd.wantStyle);
            } else {
                bd.b = bd.a;
                bd.rBiasB = bd.rBias;
                bd.rOffB = bd.rOff;
                makeSlot(bd.a, bd.wantStyle);
                bd.a.autoCur = bd.autoWant;
                bd.rBias = styleBias((S)bd.a.style, bd.bias);
                bd.rOff = offOf((S)bd.a.style, bd.rBias);
                bd.rGain = bd.autoWant;
                bd.xf = 1.0f;
            }
        }
        const S style = (S)bd.a.style;

        // ---- dynamics: the band's own level moves the drive
        float driveDb = bd.driveDb;
        if (sb.dynamics != 0.0f) {
            float pk = 0.0f;
            for (int i = 0; i < m; ++i) pk = std::max(pk, std::fabs(band[i]));
            const float db = std::max(linToDb(pk), -70.0f);
            bd.dynEnvDb += (db - bd.dynEnvDb) * smoothStep(db > bd.dynEnvDb ? 3.0f : 120.0f, fs_, n);
            driveDb += std::clamp(-0.75f * sb.dynamics * (bd.dynEnvDb + 24.0f), -24.0f, 12.0f);
        }
        // ---- modulation
        float mod[kSatModTargets];
        for (int t = 0; t < kSatModTargets; ++t) mod[t] = sb.lfoDepth[t] * lfoOut_ + sb.envDepth[t] * envOut_;
        const float drive1 = dbToLin(std::clamp(driveDb + 18.0f * mod[kSatModDrive], -24.0f, 48.0f));
        const float hi1 = dbToLin(6.0f * std::clamp(bd.tone + mod[kSatModTone], -1.0f, 1.0f)), lo1 = 1.0f / hi1;
        const float mix1 = en ? std::clamp(bd.mix + mod[kSatModMix], 0.0f, 1.0f) : bd.mix;
        const float out1 = dbToLin(bd.outDb + (en ? 12.0f * mod[kSatModLevel] : 0.0f));
        const float bias1 = styleBias(style, bd.bias), off1 = offOf(style, bias1);
        const float fb1 = bd.fb * 0.92f / kSlope[(int)style];
        // The auto gain glides in dB at the drive's own pace, so the two stay in step while DRIVE moves.
        if (bd.a.style == bd.wantStyle && bd.a.autoCur != bd.autoWant) {
            const float r = bd.autoWant / bd.a.autoCur;
            bd.a.autoCur = kp >= 1.0f || std::fabs(r - 1.0f) < 1e-4f ? bd.autoWant : bd.a.autoCur * std::pow(r, kp);
        }
        const float gain1 = bd.a.autoCur;
        if (start) {
            bd.rDrive = drive1; bd.rBias = bias1; bd.rOff = off1; bd.rGain = gain1; bd.rOut = out1; bd.rMix = mix1;
            bd.rLo = lo1; bd.rHi = hi1; bd.rFb = fb1; bd.rDelay = bd.fbDelay;
        }

        // ---- kernels
        float xf0 = bd.xf, xf1 = 0.0f;
        if (xf0 > 0.0f) {
            xf1 = std::max(0.0f, xf0 - (float)n / (0.02f * (float)fs_));
            const S old = (S)bd.b.style;
            const float bB = styleBias(old, bd.bias);
            runSlot(bd, bd.b, band, y2_.data(), m, false, drive1, bB, offOf(old, bB), 0.0f, 0.0f);
        }
        runSlot(bd, bd.a, band, y, m, true, drive1, bias1, off1, fb1, bd.fbDelay);

        // ---- auto gain, crossfade, tone, mix, level
        {
            float g = bd.rGain, o = bd.rOut, mx = bd.rMix, lo = bd.rLo, hi = bd.rHi, lp = bd.toneLp, xf = xf0;
            const float dG = (gain1 - g) * inv, dO = (out1 - o) * inv, dM = (mix1 - mx) * inv, dLo = (lo1 - lo) * inv, dHi = (hi1 - hi) * inv;
            const float dXf = (xf1 - xf0) * inv, gB = bd.b.autoCur, tk = bd.toneK;
            const float* y2 = y2_.data();
            const bool fading = xf0 > 0.0f;
            for (int i = 0; i < m; ++i) {
                float v = y[i] * g;
                if (fading) v += (y2[i] * gB - v) * xf;
                lp += tk * (v - lp);
                v = lo * lp + hi * (v - lp);
                const float d = band[i];
                sum[i] += (d + (v - d) * mx) * o;
                g += dG; o += dO; mx += dM; lo += dLo; hi += dHi; xf += dXf;
            }
            bd.toneLp = lp;
        }
        bd.xf = xf1;
        bd.rDrive = drive1; bd.rGain = gain1; bd.rOut = out1; bd.rMix = mix1; bd.rLo = lo1; bd.rHi = hi1; bd.rFb = fb1; bd.rDelay = bd.fbDelay;
    }

    {
        float gm = rGMix_, go = rGOut_;
        const float dM = (gMix1 - gm) * inv, dO = (gOut1 - go) * inv;
        if (gMix1 < 0.9999f || rGMix_ < 0.9999f) {
            for (int i = 0; i < m; ++i) {
                os[i] = (dry[i] + (sum[i] - dry[i]) * gm) * go;
                gm += dM; go += dO;
            }
        } else {
            for (int i = 0; i < m; ++i) {
                os[i] = sum[i] * go;
                go += dO;
            }
        }
        rGMix_ = gMix1;
        rGOut_ = gOut1;
    }
}

void Saturator::process(float* x, int n) {
    if (n <= 0) return;
    ScopedFlushDenormals ftz;
    // Never let a broken sample into the filters.
    float inPeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        float v = x[i];
        if (!(v > -16.0f && v < 16.0f)) v = v != v ? 0.0f : (v > 0.0f ? 16.0f : -16.0f);
        x[i] = v;
        inPeak = std::max(inPeak, std::fabs(v));
    }

    // A change of band count or oversampling: fade out, switch, fade back in.
    bool topo = std::clamp(p_.numBands, 1, kSatMaxBands) != nb_ || std::clamp(p_.oversampling, 0, 2) != osLog2_;
    if (topo && fresh_) {
        applyTopology();
        topo = false;
    }

    control(n, inPeak);
    const int m = n * os_.factor();
    float* os = up_.data();
    os_.up(x, os, n);
    processBands(os, m);
    os_.down(os, x, n);
    fresh_ = false;

    const float fadeStep = 1.0f / (0.004f * (float)fs_);
    bool bad = false;
    for (int i = 0; i < n; ++i) {   // DC blocker: bias creates a DC offset
        float y = x[i] - dcX1_ + dcR_ * dcY1_;
        dcX1_ = x[i];
        dcY1_ = y;
        if (topo) fade_ = std::max(0.0f, fade_ - fadeStep);
        else if (fade_ < 1.0f) fade_ = std::min(1.0f, fade_ + fadeStep);
        y *= fade_;
        bad |= !(y > -64.0f && y < 64.0f);
        x[i] = std::clamp(y, -16.0f, 16.0f);
    }
    if (bad) {   // can't happen with finite input; if it ever does, drop the block and start clean
        std::fill(x, x + n, 0.0f);
        const float f = fade_;
        applyTopology();
        fade_ = f;
    } else if (topo && fade_ <= 0.0f) {
        applyTopology();
    }
}

} // namespace gib
