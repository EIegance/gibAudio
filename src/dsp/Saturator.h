// gibAudio - "Drive": multiband distortion and saturation (1-6 bands), oversampled.
//
// Signal flow (all at the oversampled rate):
//   up -> LR4 crossover tree (+ allpass phase compensation so the unprocessed sum is flat)
//      -> per band: drive (+ dynamics, + modulation, + feedback) -> style kernel (with bias)
//                   -> auto-gain -> tone tilt -> band mix -> band level
//      -> sum -> global mix with the (phase-matched) dry -> down -> DC blocker
//
// 27 styles in 7 families (see satStyleInfo). A style is a small "kernel": a
// memoryless shaper plus, for many styles, a few one-pole / state-variable filters
// around it (amp voicing, tape emphasis, band-limiting, sag, sample-and-hold...).
//
// Everything a user can change is smoothed: values glide (about 15 ms) and are
// ramped per sample inside a block, a style change crossfades the old and the new
// kernel, crossover moves glide, and a change of band count or oversampling does a
// short fade-out / switch / fade-in.
//
// Modulation: one LFO and one envelope follower (of the module's input level) for
// the whole module; every band has its own depths to drive, tone, mix and level.
// Both run at control rate (once per process() call), so they cost next to nothing.
//
// CPU grows roughly linearly with bands x oversampling factor, and differs per
// style; see costEstimate() and dsp_bench / dsp_tests.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Oversampler.h"
#include "dsp/Params.h"
#include <algorithm>
#include <vector>

namespace gib {

enum class SatFamily : int32_t { Tube = 0, Tape, Iron, Amp, Clip, Shape, LoFi, Count };

struct SatStyleInfo {
    const char* name;
    SatFamily family;
    bool usesBias;        // false: the BIAS control does nothing for this style
    float cost;           // relative CPU per oversampled sample (Warm Tube = 1)
    const char* drive;    // what DRIVE does for this style, in a few words
    const char* about;    // one sentence for the style picker
};
const SatStyleInfo& satStyleInfo(SatStyle s);
const char* toString(SatFamily f);
// Styles in display order (grouped by family). Count entries.
const SatStyle* satStyleOrder();

// Where the module's CPU goes, as relative weights (only the proportions matter).
struct SatCost {
    float band[kSatMaxBands] = {};   // split + kernel + feedback of each band (0 beyond numBands)
    float oversampling = 0.0f;       // the up/down filters
    float modulation = 0.0f;         // LFO + envelope follower + per-band control maths
    float base = 0.0f;               // everything else (smoothing, mix, DC blocker)
    float total() const {
        float t = oversampling + modulation + base;
        for (float b : band) t += b;
        return t;
    }
};

class Saturator {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    void setParams(const SatParams& p);
    void process(float* x, int n);      // n <= maxBlock
    // Latency of the requested oversampling setting, in samples at the base rate.
    float latencySamples() const { return os_.latencySamples(std::clamp(p_.oversampling, 0, 2)); }

    // Memoryless picture of a style for the curve plot: input already multiplied by
    // drive. Styles with filters or time-based effects show their shaper only.
    static float shape(SatStyle s, float x, float bias);
    // True for styles whose effect can't be drawn as a curve (rate crush, ring modulation).
    static bool timeBased(SatStyle s);
    // Gain that keeps the loudness of a voice-like test tone (-21 dBFS RMS, limited to
    // loHz..hiHz) through the band's drive + style.
    static float autoGainFor(const SatBand& b, float loHz = 20.0f, float hiHz = 20000.0f);
    static SatCost costEstimate(const SatParams& p);

    // Current modulation source values, for tests (LFO -1..1, envelope 0..1).
    float lfoValue() const { return lfoOut_; }
    float envValue() const { return envOut_; }

    static constexpr int kStateFloats = 10, kCoefFloats = 14;

private:
    struct LR4 {   // 4th order Linkwitz-Riley = two cascaded Butterworth biquads
        Biquad lp1, lp2, hp1, hp2;
        void set(double fs, double f) {
            lp1.c = lp2.c = design::lowpass(fs, f, 0.70710678);
            hp1.c = hp2.c = design::highpass(fs, f, 0.70710678);
        }
        void reset() { lp1.reset(); lp2.reset(); hp1.reset(); hp2.reset(); }
    };
    struct Slot {   // one running style kernel
        int style = 0;
        float st[kStateFloats] = {};
        float coef[kCoefFloats] = {};
        float autoCur = 1.0f;
    };
    struct Band {
        Slot a, b;                 // a = current style, b = the previous one while crossfading
        float xf = 0.0f;           // weight of slot b, 1 -> 0
        int wantStyle = 0;
        bool on = false;           // false: settled at "clean", takes the fast path
        bool fbOn = false;         // feedback path running
        float autoWant = 1.0f;     // auto gain of the requested style
        // smoothed base values (before dynamics / modulation)
        float driveDb = 0, bias = 0, tone = 0, mix = 0, outDb = 0, fb = 0, fbDelay = 64;
        // values at the end of the previous block (ramp start points)
        float rDrive = 1, rBias = 0, rOff = 0, rGain = 1, rOut = 1, rMix = 0, rLo = 1, rHi = 1, rFb = 0, rDelay = 64, rOffB = 0, rBiasB = 0;
        float toneLp = 0.0f, toneK = 0.1f;
        float dynEnvDb = -90.0f;
        float fbLp = 0.0f;
        int fbW = 0;
        std::vector<float> dl;     // feedback delay line (power-of-two length)
        float loHz = 20, hiHz = 20000;
        // what the auto gain was last measured for
        int agStyle = -1;
        float agDrive = -1e9f, agBias = -1e9f, agLo = 0, agHi = 0;
    };

    void applyTopology();
    void rebuildCrossovers();
    void makeSlot(Slot& s, int style);
    void updateAutoGain(int b);
    void control(int n, float inPeak);
    void processBands(float* os, int m);
    void runSlot(Band& bd, Slot& s, const float* in, float* y, int m, bool isCurrent, float drive1, float bias1, float off1, float fb1, float delay1);

    double fs_ = 48000.0, osFs_ = 96000.0;
    int maxBlock_ = 0;
    SatParams p_;
    int nb_ = 1, osLog2_ = -1;          // the running topology (p_ holds the requested one)
    bool fresh_ = true;                 // nothing processed since reset: changes apply at once
    float fade_ = 1.0f;                 // output fade for topology changes
    Oversampler os_;
    LR4 xo_[kSatMaxBands - 1];
    // comp_[b][k]: allpass on band b compensating crossover k (k > b)
    Biquad comp_[kSatMaxBands][kSatMaxBands - 1];
    float xoCur_[kSatMaxBands - 1] = {};
    Band band_[kSatMaxBands];
    std::vector<float> up_, rest_, bandBuf_, sum_, dry_, y_, y2_;
    float mixCur_ = 1.0f, outCurDb_ = 0.0f, rGMix_ = 1.0f, rGOut_ = 1.0f;
    float dcX1_ = 0, dcY1_ = 0, dcR_ = 0.999f;
    // modulation sources
    double lfoPhase_ = 0.0;
    float lfoOut_ = 0.0f, lfoRaw_ = 0.0f, lfoRandA_ = 0.0f, lfoRandB_ = 0.0f, envOut_ = 0.0f;
    uint32_t rng_ = 0x1234567u;
    int ctlN_ = 0;                      // block length of the current control tick
};

} // namespace gib
