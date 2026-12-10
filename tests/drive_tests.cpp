// gibAudio - tests and CPU benchmark of the Drive module (Saturator). Exit code = number of failures.
//
//   drive_tests            run the tests, then a short benchmark
//   drive_tests --bench    benchmark only (longer, for the numbers in the docs)
//   drive_tests --styles   per-style report: loudness and peak on the test voice at several drives
#include "dsp/Saturator.h"
#include "dsp/TestSignal.h"
#include "dsp/VoiceChain.h"
#include "engine/ParamsIO.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace gib;

static int g_fail = 0;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ++g_fail;                                                          \
            std::printf("  FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond);      \
            std::printf(__VA_ARGS__);                                          \
            std::printf("\n");                                                 \
        }                                                                      \
    } while (0)

static const char* name(int style) { return satStyleInfo((SatStyle)style).name; }
static const int kStyles = (int)SatStyle::Count;

struct Rng {
    uint32_t s = 1;
    float next() {
        s = s * 1664525u + 1013904223u;
        return (float)((int32_t)s) * (1.0f / 2147483648.0f);
    }
};

// The synthetic talking voice without hiss, loudest syllables at peakDb.
static std::vector<float> makeVoice(double fs, double seconds, float peakDb) {
    TestVoice tv;
    tv.prepare(fs, -300.0f);
    std::vector<float> v((size_t)(fs * seconds));
    float pk = 0.0f;
    for (auto& x : v) {
        x = tv.next();
        pk = std::max(pk, std::fabs(x));
    }
    const float g = dbToLin(peakDb) / std::max(pk, 1e-9f);
    for (auto& x : v) x *= g;
    return v;
}

static void run(Saturator& s, std::vector<float>& buf, int block = kSubBlock) {
    for (size_t off = 0; off < buf.size(); off += (size_t)block) s.process(buf.data() + off, (int)std::min((size_t)block, buf.size() - off));
}

static double rmsDb(const std::vector<float>& v, size_t from = 0) {
    double sq = 0;
    for (size_t i = from; i < v.size(); ++i) sq += (double)v[i] * v[i];
    return 10.0 * std::log10(std::max(sq / (double)std::max<size_t>(1, v.size() - from), 1e-30));
}
static float peakOf(const std::vector<float>& v, size_t from = 0) {
    float p = 0.0f;
    for (size_t i = from; i < v.size(); ++i) p = std::max(p, std::fabs(v[i]));
    return p;
}

static SatParams oneBand(int style, float driveDb) {
    SatParams p;
    p.enabled = 1;
    p.oversampling = 0;
    p.bands[0].style = style;
    p.bands[0].driveDb = driveDb;
    return p;
}

// ------------------------------------------------------------------ tests

static void testStyleTable() {
    std::printf("style table: every style named, ordered once, in a family\n");
    bool seen[64] = {};
    for (int i = 0; i < kStyles; ++i) {
        const SatStyle s = satStyleOrder()[i];
        CHECK((int)s >= 0 && (int)s < kStyles && !seen[(int)s], "order entry %d", i);
        seen[(int)s] = true;
        const SatStyleInfo& info = satStyleInfo(s);
        CHECK(info.name && info.name[0] && info.about && info.about[0] && info.drive && info.cost > 0.0f, "info of style %d", (int)s);
        CHECK((int)info.family >= 0 && (int)info.family < (int)SatFamily::Count, "family of %s", info.name);
        if (i > 0) CHECK((int)info.family >= (int)satStyleInfo(satStyleOrder()[i - 1]).family, "%s: families are grouped", info.name);
    }
    // The first six keep their numbers: presets made before the rework store them.
    static_assert((int)SatStyle::WarmTube == 0 && (int)SatStyle::Tape == 1 && (int)SatStyle::TubeDrive == 2 && (int)SatStyle::SoftClip == 3 &&
                      (int)SatStyle::HardClip == 4 && (int)SatStyle::Foldback == 5, "legacy style numbers");
}

static void testLegacyStylesUnchanged() {
    std::printf("the original six styles still compute what they did\n");
    const double fs = 48000;
    for (int st = 0; st < 6; ++st) {
        for (float bias : {0.0f, 0.4f}) {
            SatParams p = oneBand(st, 14.0f);
            p.autoGain = 0;
            p.bands[0].bias = bias;
            Saturator s;
            s.prepare(fs, kSubBlock);
            s.setParams(p);
            std::vector<float> x(4800), ref(4800);
            for (size_t i = 0; i < x.size(); ++i) x[i] = 0.3f * (float)std::sin(2 * kPi * 440.0 * (double)i / fs) * (0.2f + 0.8f * (float)i / 4800.0f);
            // Reference: drive -> biased shaper -> (Tape: 16 kHz one-pole) -> 5 Hz DC blocker.
            const float drive = dbToLin(14.0f), tc = (float)std::exp(-2.0 * kPi * 16000.0 / fs), r = 1.0f - (float)(2.0 * kPi * 5.0 / fs);
            float lp = 0, x1 = 0, y1 = 0;
            for (size_t i = 0; i < x.size(); ++i) {
                float y = Saturator::shape((SatStyle)st, x[i] * drive, bias);
                if (st == (int)SatStyle::Tape) { lp = y + tc * (lp - y); y = lp; }
                const float o = y - x1 + r * y1;
                x1 = y;
                y1 = o;
                ref[i] = o;
            }
            run(s, x);
            float err = 0;
            for (size_t i = 0; i < x.size(); ++i) err = std::max(err, std::fabs(x[i] - ref[i]));
            CHECK(err < 2e-5f, "%s bias %.1f: max error %.2g", name(st), bias, err);
        }
    }
}

static void testFiniteAndBounded() {
    std::printf("every style: finite and bounded at extreme settings, all sample rates\n");
    float worst = 0.0f;
    for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
        for (int st = 0; st < kStyles; ++st) {
            for (int cfg = 0; cfg < 3; ++cfg) {
                if (fs > 50000 && cfg == 2) continue;   // 6 bands at 4x at 192 kHz: covered by the chain test, slow here
                SatParams p;
                p.enabled = 1;
                p.numBands = cfg == 0 ? 1 : 6;
                p.oversampling = cfg;
                p.outputDb = 12;
                p.lfoRateHz = 20;
                p.lfoShape = (int)SatLfoShape::Square;
                for (auto& b : p.bands) {
                    b.style = st;
                    b.driveDb = 36;
                    b.bias = cfg == 1 ? -1.0f : 1.0f;
                    b.tone = 1;
                    b.dynamics = cfg == 0 ? 1.0f : -1.0f;
                    b.feedback = 1;
                    b.feedbackHz = cfg == 0 ? 40.0f : 4000.0f;
                    b.outputDb = 12;
                    for (int t = 0; t < kSatModTargets; ++t) b.lfoDepth[t] = b.envDepth[t] = 1;
                }
                Saturator s;
                s.prepare(fs, kSubBlock);
                s.setParams(p);
                Rng rng;
                std::vector<float> x((size_t)(fs * 0.25));
                for (size_t i = 0; i < x.size(); ++i) x[i] = i < x.size() / 2 ? rng.next() : 0.9f * (float)std::sin(2 * kPi * 150.0 * (double)i / fs);
                run(s, x);
                bool finite = true;
                for (float v : x) finite &= std::isfinite(v);
                const float pk = peakOf(x);
                worst = std::max(worst, pk);
                CHECK(finite && pk <= 16.0f, "%s fs=%.0f cfg=%d: finite=%d peak=%.2f", name(st), fs, cfg, (int)finite, pk);
            }
        }
    }
    std::printf("  highest peak seen: %.2f (%.1f dBFS) with every gain at maximum; the module's hard limit is 16\n", worst, linToDb(worst));
}

static void testBadInput() {
    std::printf("NaN / Inf / denormal input never gets through or sticks\n");
    const double fs = 48000;
    for (int st = 0; st < kStyles; ++st) {
        SatParams p = oneBand(st, 20.0f);
        p.numBands = 3;
        p.oversampling = 1;
        for (auto& b : p.bands) { b.style = st; b.driveDb = 20; b.feedback = 0.8f; b.dynamics = 0.5f; }
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        std::vector<float> x(48000);
        for (size_t i = 0; i < x.size(); ++i) x[i] = 0.2f * (float)std::sin(2 * kPi * 300.0 * (double)i / fs);
        x[1000] = std::numeric_limits<float>::quiet_NaN();
        x[2000] = std::numeric_limits<float>::infinity();
        x[3000] = -std::numeric_limits<float>::infinity();
        x[4000] = 1e30f;
        for (size_t i = 6000; i < 9000; ++i) x[i] = (i & 1) ? 1e-39f : -3e-42f;   // denormals
        run(s, x);
        bool finite = true;
        for (float v : x) finite &= std::isfinite(v);
        CHECK(finite, "%s: output finite", name(st));
        // ...and half a second later it is back to normal: same as an instance that never saw the bad samples.
        Saturator ref;
        ref.prepare(fs, kSubBlock);
        ref.setParams(p);
        std::vector<float> y(48000);
        for (size_t i = 0; i < y.size(); ++i) y[i] = 0.2f * (float)std::sin(2 * kPi * 300.0 * (double)i / fs);
        run(ref, y);
        const double a = rmsDb(x, 40000), b = rmsDb(y, 40000);
        CHECK(std::fabs(a - b) < 0.5, "%s: recovered (%.2f vs %.2f dB)", name(st), a, b);
    }
}

static void testSilence() {
    std::printf("silence in = silence out; a burst dies away with feedback at maximum\n");
    const double fs = 48000;
    for (int st = 0; st < kStyles; ++st) {
        SatParams p;
        p.enabled = 1;
        p.numBands = 2;
        p.oversampling = 1;
        p.lfoRateHz = 7;
        for (auto& b : p.bands) {
            b.style = st;
            b.driveDb = 36;
            b.bias = 0.7f;
            b.tone = 0.5f;
            b.feedback = 1.0f;
            b.feedbackHz = 250.0f;
            b.dynamics = 1.0f;   // quiet = even more drive
            b.lfoDepth[kSatModDrive] = 1.0f;
        }
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        std::vector<float> z(4800, 0.0f);
        run(s, z);
        CHECK(peakOf(z) == 0.0f, "%s: output for silence %.3g", name(st), peakOf(z));

        Rng rng;
        std::vector<float> x((size_t)fs * 2, 0.0f);
        for (size_t i = 0; i < 9600; ++i) x[i] = 0.5f * rng.next();
        run(s, x);
        const float tail = peakOf(x, (size_t)fs * 3 / 2);
        CHECK(tail < 1e-4f, "%s: tail 1.3 s after the burst %.1f dBFS", name(st), linToDb(tail));
    }
}

// Largest sample-to-sample step of a signal section.
static float maxStep(const std::vector<float>& v, size_t a, size_t b) {
    float m = 0.0f;
    for (size_t i = std::max<size_t>(a, 1); i < b && i < v.size(); ++i) m = std::max(m, std::fabs(v[i] - v[i - 1]));
    return m;
}

// Runs a steady 220 Hz sine, switches from params `a` to `b` half way, and compares the
// biggest step around the switch with the biggest steps the two settings make on their own.
static void checkSwitch(const char* what, const SatParams& a, const SatParams& b, float allow = 1.6f, float margin = 0.004f) {
    const double fs = 48000;
    const size_t n = 48000, sw = 24000;
    Saturator s;
    s.prepare(fs, kSubBlock);
    s.setParams(a);
    std::vector<float> x(n);
    for (size_t i = 0; i < n; ++i) x[i] = 0.25f * (float)std::sin(2 * kPi * 220.0 * (double)i / fs);
    for (size_t off = 0; off < n; off += kSubBlock) {
        if (off == sw) s.setParams(b);
        s.process(x.data() + off, kSubBlock);
    }
    const float before = maxStep(x, sw - 9600, sw), after = maxStep(x, n - 9600, n);
    const float during = maxStep(x, sw, sw + 9600);
    CHECK(during <= allow * std::max(before, after) + margin, "%s: step %.4f during the change, %.4f before, %.4f after", what, during, before, after);
}

static void testSmoothChanges() {
    std::printf("parameter changes are click-free (style, drive, mix, bands, oversampling, crossover)\n");
    char what[96];
    for (int st = 0; st < kStyles; ++st) {
        // The crushers make big steps by design: compare against their own steady state (allow covers phase luck).
        const bool steppy = st == (int)SatStyle::BitCrush || st == (int)SatStyle::RateCrush;
        for (int ref : {(int)SatStyle::WarmTube, (int)SatStyle::HardClip}) {
            if (ref == st) continue;
            std::snprintf(what, sizeof(what), "%s -> %s", name(ref), name(st));
            checkSwitch(what, oneBand(ref, 18), oneBand(st, 18), steppy ? 2.5f : 1.6f);
            std::snprintf(what, sizeof(what), "%s -> %s", name(st), name(ref));
            checkSwitch(what, oneBand(st, 18), oneBand(ref, 18), steppy ? 2.5f : 1.6f);
        }
        if (steppy) continue;
        SatParams a = oneBand(st, 0), b = oneBand(st, 30);
        std::snprintf(what, sizeof(what), "%s drive 0 -> 30 dB", name(st));
        checkSwitch(what, a, b);
        a = b;
        b.bands[0].mix = 0.0f;
        b.bands[0].outputDb = -12.0f;
        b.bands[0].bias = 1.0f;
        b.bands[0].tone = -1.0f;
        std::snprintf(what, sizeof(what), "%s mix/level/bias/tone jump", name(st));
        checkSwitch(what, a, b);
        b = a;
        b.bands[0].enabled = 0;
        std::snprintf(what, sizeof(what), "%s band off", name(st));
        checkSwitch(what, a, b);
        std::snprintf(what, sizeof(what), "%s band on", name(st));
        checkSwitch(what, b, a);
        b = a;
        b.bands[0].feedback = 1.0f;
        b.bands[0].feedbackHz = 900.0f;
        std::snprintf(what, sizeof(what), "%s feedback on", name(st));
        checkSwitch(what, a, b, 2.5f);
    }
    SatParams a = oneBand((int)SatStyle::WarmTube, 12), b = a;
    b.numBands = 4;
    checkSwitch("1 -> 4 bands", a, b);
    checkSwitch("4 -> 1 bands", b, a);
    b = a;
    b.oversampling = 2;
    checkSwitch("oversampling off -> 4x", a, b);
    checkSwitch("oversampling 4x -> off", b, a);
    a.numBands = b.numBands = 2;
    a.oversampling = b.oversampling = 1;
    a.bands[1].style = b.bands[1].style = (int)SatStyle::HardClip;
    a.crossoverHz[0] = 150;
    b.crossoverHz[0] = 3000;
    checkSwitch("crossover 150 Hz -> 3 kHz", a, b);
    b = a;
    b.mix = 0.0f;
    b.outputDb = -12.0f;
    checkSwitch("global mix / output jump", a, b);
}

static void testLatency() {
    std::printf("latency: zero without oversampling, reported honestly with it\n");
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        for (int os = 0; os <= 2; ++os) {
            for (int bands : {1, 3}) {
                SatParams p = oneBand((int)SatStyle::CleanTube, 0);
                p.oversampling = os;
                p.numBands = bands;
                p.autoGain = 0;
                Saturator s;
                s.prepare(fs, kSubBlock);
                s.setParams(p);
                // Phase delay of a steady tone (48 samples per cycle), from its Fourier coefficients.
                const int n = 9600, w = 4800;
                std::vector<float> x(n);
                for (int i = 0; i < n; ++i) x[i] = 0.01f * (float)std::sin(2 * kPi * i / 48.0);
                run(s, x);
                double sn = 0, cs = 0;
                for (int i = n - w; i < n; ++i) {
                    sn += x[i] * std::sin(2 * kPi * i / 48.0);
                    cs += x[i] * std::cos(2 * kPi * i / 48.0);
                }
                double lag = -std::atan2(cs, sn) / (2 * kPi) * 48.0;
                if (lag < -0.5) lag += 48.0;
                const float rep = s.latencySamples();
                if (os == 0) CHECK(rep == 0.0f, "no oversampling reports %.2f", rep);
                // With several bands the crossovers' allpass phase adds a frequency-dependent shift on top:
                // that is phase, not latency (the same as any EQ), so only the single band is measured.
                // (0.08: the 5 Hz DC blocker leads by a few hundredths of a sample at this frequency.)
                if (bands == 1) CHECK(std::fabs(lag - rep) <= 0.08, "fs=%.0f os=%d: measured %.3f, reported %.3f samples", fs, os, lag, rep);
                if (os == 0 && bands == 1) {
                    Saturator s2;
                    s2.prepare(fs, kSubBlock);
                    s2.setParams(p);
                    float imp[kSubBlock] = {};
                    imp[0] = 0.01f;
                    s2.process(imp, kSubBlock);
                    CHECK(std::fabs(imp[0]) > 0.005f, "the first output sample already carries the first input sample: %.4f", imp[0]);
                }
            }
        }
    }
}

static void testBlockSize() {
    std::printf("same result whatever the block size\n");
    const double fs = 48000;
    const auto voice = makeVoice(fs, 1.0, -9.0f);
    for (int st = 0; st < kStyles; ++st) {
        SatParams p;
        p.enabled = 1;
        p.numBands = 3;
        p.oversampling = 1;
        for (auto& b : p.bands) { b.style = st; b.driveDb = 15; b.bias = 0.3f; b.tone = 0.4f; b.feedback = 0.5f; }
        std::vector<float> ref;
        for (int mode = 0; mode < 3; ++mode) {
            Saturator s;
            s.prepare(fs, kSubBlock);
            s.setParams(p);
            std::vector<float> x = voice;
            Rng rng;
            for (size_t off = 0; off < x.size();) {
                int n = mode == 0 ? kSubBlock : mode == 1 ? 1 : 1 + (int)((rng.next() * 0.5f + 0.5f) * (kSubBlock - 1));
                n = (int)std::min((size_t)n, x.size() - off);
                s.process(x.data() + off, n);
                off += (size_t)n;
            }
            if (mode == 0) { ref = x; continue; }
            float err = 0;
            for (size_t i = 0; i < x.size(); ++i) err = std::max(err, std::fabs(x[i] - ref[i]));
            CHECK(err < 2e-4f, "%s: block mode %d differs by %.2g", name(st), mode, err);
        }
    }
}

static double voiceChangeDb(const SatParams& p, const std::vector<float>& voice, double fs, float* peak = nullptr) {
    Saturator s;
    s.prepare(fs, kSubBlock);
    s.setParams(p);
    std::vector<float> x = voice;
    run(s, x);
    if (peak) *peak = peakOf(x);
    return rmsDb(x) - rmsDb(voice);
}

static void testAutoGain(bool report) {
    std::printf("auto gain keeps a voice at its level, every style and drive\n");
    const double fs = 48000;
    const auto voice = makeVoice(fs, 7.2, -9.0f);
    if (report) std::printf("  %-14s %28s   %s\n", "style", "level change at 6/12/24/36 dB", "peak at 24 dB (voice peaks at -9 dBFS)");
    for (int i = 0; i < kStyles; ++i) {
        const int st = (int)satStyleOrder()[i];
        double d[4];
        float pk = 0;
        int k = 0;
        for (float drive : {6.0f, 12.0f, 24.0f, 36.0f}) {
            d[k] = voiceChangeDb(oneBand(st, drive), voice, fs, drive == 24.0f ? &pk : nullptr);
            CHECK(std::fabs(d[k]) < (drive > 30.0f ? 4.0 : 3.0), "%s at %.0f dB drive: level changes by %.2f dB", name(st), drive, d[k]);
            ++k;
        }
        if (report) std::printf("  %-14s %+6.2f %+6.2f %+6.2f %+6.2f dB   %6.1f dBFS\n", name(st), d[0], d[1], d[2], d[3], linToDb(pk));
    }
}

static void testModulation() {
    std::printf("modulation: LFO and envelope follower move the targets; zero depth changes nothing\n");
    const double fs = 48000;
    std::vector<float> sine((size_t)fs * 2);
    for (size_t i = 0; i < sine.size(); ++i) sine[i] = 0.1f * (float)std::sin(2 * kPi * 300.0 * (double)i / fs);
    auto envelope = [&](const SatParams& p, float& lo, float& hi) {   // 20 ms RMS windows over the second half
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        std::vector<float> x = sine;
        run(s, x);
        lo = 1e9f;
        hi = -1e9f;
        for (size_t off = x.size() / 2; off + 960 <= x.size(); off += 960) {
            double sq = 0;
            for (size_t i = 0; i < 960; ++i) sq += (double)x[off + i] * x[off + i];
            const float db = (float)(10.0 * std::log10(sq / 960 + 1e-20));
            lo = std::min(lo, db);
            hi = std::max(hi, db);
        }
    };
    SatParams p = oneBand((int)SatStyle::WarmTube, 6);
    p.lfoRateHz = 4;
    float lo, hi;
    envelope(p, lo, hi);
    CHECK(hi - lo < 0.05f, "no depth: level steady (%.3f dB)", hi - lo);
    p.bands[0].lfoDepth[kSatModLevel] = 0.5f;   // +-6 dB
    envelope(p, lo, hi);
    CHECK(hi - lo > 10.0f && hi - lo < 12.5f, "LFO -> level 50 %%: swing %.2f dB", hi - lo);
    for (int shape = 0; shape < (int)SatLfoShape::Count; ++shape) {
        p.lfoShape = shape;
        envelope(p, lo, hi);
        CHECK(hi - lo > 3.0f, "LFO shape %d moves the level: %.2f dB", shape, hi - lo);
    }
    p = oneBand((int)SatStyle::WarmTube, 6);
    p.bands[0].lfoDepth[kSatModMix] = -1.0f;
    p.bands[0].mix = 0.5f;
    p.bands[0].outputDb = 0;
    p.autoGain = 0;
    p.bands[0].driveDb = 30;
    envelope(p, lo, hi);
    CHECK(hi - lo > 6.0f, "LFO -> mix: swing %.2f dB", hi - lo);

    // Envelope follower: 0 for silence, near 1 for a loud input, and it reaches the drive.
    p = oneBand((int)SatStyle::HardClip, 0);
    p.autoGain = 0;
    p.bands[0].envDepth[kSatModDrive] = 1.0f;   // up to +18 dB
    Saturator s;
    s.prepare(fs, kSubBlock);
    s.setParams(p);
    std::vector<float> quiet(sine.size() / 2), loud(sine.size() / 2);
    for (size_t i = 0; i < quiet.size(); ++i) { quiet[i] = sine[i] * 0.05f; loud[i] = sine[i] * 5.0f; }
    const double qIn = rmsDb(quiet), lIn = rmsDb(loud);
    run(s, quiet);
    CHECK(s.envValue() < 0.15f, "envelope for a -46 dBFS tone: %.2f", s.envValue());
    const double qGain = rmsDb(quiet, quiet.size() / 2) - qIn;
    run(s, loud);
    CHECK(s.envValue() > 0.9f, "envelope for a -6 dBFS tone: %.2f", s.envValue());
    CHECK(qGain > 0.5 && qGain < 3.5, "quiet tone: small drive increase (%.2f dB)", qGain);
    CHECK(peakOf(loud, loud.size() / 2) > 0.95f && rmsDb(loud, loud.size() / 2) - lIn > 3.0, "loud tone is driven into the clipper");
    std::vector<float> zeros((size_t)fs, 0.0f);
    run(s, zeros);
    CHECK(s.envValue() < 0.01f, "envelope falls back: %.3f", s.envValue());

    // Dynamics: negative keeps quiet parts cleaner than loud parts, positive evens the level out.
    auto gainAt = [&](float dyn, float amp) {
        SatParams q = oneBand((int)SatStyle::HardClip, 12);
        q.autoGain = 0;
        q.bands[0].dynamics = dyn;
        Saturator d;
        d.prepare(fs, kSubBlock);
        d.setParams(q);
        std::vector<float> x(sine.size() / 2);
        for (size_t i = 0; i < x.size(); ++i) x[i] = sine[i] * amp * 10.0f;
        const double in = rmsDb(x);
        run(d, x);
        return rmsDb(x, x.size() / 2) - in;
    };
    const double exLo = gainAt(-1.0f, 0.01f), exHi = gainAt(-1.0f, 0.2f), coLo = gainAt(1.0f, 0.01f), coHi = gainAt(1.0f, 0.2f);
    CHECK(exLo < exHi - 6.0, "dynamics -100 %%: quiet gets less drive (%.1f vs %.1f dB)", exLo, exHi);
    CHECK(coLo > coHi + 6.0, "dynamics +100 %%: quiet gets more drive (%.1f vs %.1f dB)", coLo, coHi);
}

static void testGlobalMixIsPhaseMatched() {
    std::printf("global mix blends with a phase-matched dry signal (no notches at the crossovers)\n");
    const double fs = 48000;
    SatParams p;
    p.enabled = 1;
    p.numBands = 4;
    p.oversampling = 1;
    p.autoGain = 0;
    p.mix = 0.5f;
    for (auto& b : p.bands) { b.style = (int)SatStyle::CleanTube; b.driveDb = 0; }
    for (double f : {120.0, 200.0, 800.0, 1400.0, 2500.0, 6000.0}) {
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        std::vector<float> x(24000);
        for (size_t i = 0; i < x.size(); ++i) x[i] = 0.01f * (float)std::sin(2 * kPi * f * (double)i / fs);
        const double in = rmsDb(x, 12000);
        run(s, x);
        const double g = rmsDb(x, 12000) - in;
        CHECK(std::fabs(g) < 0.3, "f=%.0f: %.2f dB", f, g);
    }
}

static void testFeedbackResonates() {
    std::printf("feedback adds a resonance at its frequency\n");
    const double fs = 48000;
    auto gain = [&](float fb, double f) {
        SatParams p = oneBand((int)SatStyle::CleanTube, 0);
        p.autoGain = 0;
        p.bands[0].feedback = fb;
        p.bands[0].feedbackHz = 500.0f;
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        std::vector<float> x(24000);
        for (size_t i = 0; i < x.size(); ++i) x[i] = 0.003f * (float)std::sin(2 * kPi * f * (double)i / fs);
        const double in = rmsDb(x, 12000);
        run(s, x);
        return rmsDb(x, 12000) - in;
    };
    const double on = gain(0.8f, 500.0), off = gain(0.8f, 750.0), none = gain(0.0f, 500.0);
    CHECK(on > none + 6.0, "peak at 500 Hz: %.1f dB (without feedback %.1f)", on, none);
    CHECK(off < none - 1.0, "dip between the peaks at 750 Hz: %.1f dB", off);
}

static std::string readFile(const std::filesystem::path& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void testPresets(bool report) {
    std::printf("factory Drive presets: no clipping, no loudness jump\n");
    const double fs = 48000;
    const std::filesystem::path dir = std::filesystem::path(GIB_SOURCE_DIR) / "presets" / "color";
    if (!std::filesystem::exists(dir)) return;
    const auto voice = makeVoice(fs, 7.2, -9.0f);
    int count = 0, creative = 0;
    bool styleUsed[64] = {};
    for (auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.path().extension() != ".ini") continue;
        ++count;
        VoiceParams vp = defaultVoiceParams();
        const std::string text = readFile(e.path());
        deserializeParams(text, vp);
        const std::string nm = e.path().stem().string();
        CHECK(vp.sat.enabled == 1, "%s: turns the module on", nm.c_str());
        const std::string tags = parseKeyValues(text)["preset.tags"];
        creative += tags.find("creative") != std::string::npos;
        for (int b = 0; b < std::clamp(vp.sat.numBands, 1, kSatMaxBands); ++b)
            if (vp.sat.bands[b].enabled) styleUsed[std::clamp(vp.sat.bands[b].style, 0, kStyles - 1)] = true;
        float pk = 0;
        const double d = voiceChangeDb(vp.sat, voice, fs, &pk);
        const SatCost c = Saturator::costEstimate(vp.sat);
        if (report) std::printf("  %-28s %+5.1f dB  peak %5.1f dBFS  cost %5.1f\n", nm.c_str(), d, linToDb(pk), c.total());
        CHECK(d > -3.0 && d < 2.0, "%s: loudness changes by %.1f dB", nm.c_str(), d);
        CHECK(pk < 0.9f, "%s: peaks at %.1f dBFS for a voice at -9 dBFS", nm.c_str(), linToDb(pk));
    }
    int used = 0;
    for (int st = 0; st < kStyles; ++st) {
        used += styleUsed[st];
        CHECK(styleUsed[st], "no Drive preset uses the style %s", name(st));
    }
    std::printf("  %d presets (%d tagged creative), %d of %d styles used\n", count, creative, used, kStyles);
    CHECK(count >= 24 && creative >= 8, "enough presets: %d, creative %d", count, creative);
}

static void testChainIdleContract() {
    std::printf("in the chain: sleeps behind a closed gate, wakes up clean\n");
    const double fs = 48000;
    VoiceParams vp = defaultVoiceParams();
    vp.sat.enabled = 1;
    vp.sat.numBands = 3;
    for (auto& b : vp.sat.bands) { b.style = (int)SatStyle::WornTape; b.driveDb = 24; b.feedback = 0.9f; b.bias = 0.8f; }
    auto chain = std::make_unique<VoiceChain>();
    chain->prepare(fs);
    chain->setParams(vp);
    TestVoice tv;
    tv.prepare(fs, -70.0f);
    std::vector<float> in(480), out(480);
    int idle = 0;
    float worstWake = 0.0f;
    bool wasIdle = false;
    for (int blk = 0; blk < 100 * 8; ++blk) {
        for (auto& v : in) v = tv.next();
        chain->process(in.data(), 1, out.data(), 1, 480, nullptr);
        for (float v : out) CHECK(std::isfinite(v), "finite");
        if (chain->idle()) ++idle;
        else if (wasIdle) worstWake = std::max(worstWake, std::fabs(out[0]));
        wasIdle = chain->idle();
    }
    CHECK(idle > 100, "idle blocks: %d", idle);
    CHECK(worstWake < 0.02f, "first sample after waking: %.4f", worstWake);
}

// ------------------------------------------------------------------ benchmark

static double benchPercent(const SatParams& p, double fs, double seconds, const std::vector<float>& voice) {
    Saturator s;
    s.prepare(fs, kSubBlock);
    s.setParams(p);
    std::vector<float> buf(voice.size());
    double best = 1e9;
    const int reps = std::max(1, (int)(seconds * fs / (double)voice.size()));
    for (int trial = 0; trial < 3; ++trial) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < reps; ++r) {
            std::copy(voice.begin(), voice.end(), buf.begin());
            run(s, buf);
        }
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    return 100.0 * best / ((double)reps * (double)voice.size() / fs);
}

static void benchmark(double seconds) {
    const double fs = 48000;
    const auto voice = makeVoice(fs, 2.0, -9.0f);
    std::printf("\nCPU, %% of one core at 48 kHz mono (Saturator only, continuous speech, %s build)\n",
#ifdef NDEBUG
                "optimized"
#else
                "DEBUG - numbers are not meaningful"
#endif
    );
    SatParams p = oneBand(0, 12);
    p.bands[0].enabled = 0;
    const double base0 = benchPercent(p, fs, seconds, voice);
    p.oversampling = 1;
    const double base1 = benchPercent(p, fs, seconds, voice);
    p.oversampling = 2;
    const double base2 = benchPercent(p, fs, seconds, voice);
    std::printf("  module on, band clean:   %.3f%% (no oversampling)  %.3f%% (2x)  %.3f%% (4x)\n", base0, base1, base2);

    std::printf("  %-14s %9s %9s %9s   %s\n", "style, 1 band", "off", "2x", "4x", "band cost relative to Tube Warm (value in the style table)");
    double warm = 0;
    {
        p = oneBand((int)SatStyle::WarmTube, 12);
        warm = benchPercent(p, fs, seconds, voice) - base0;
    }
    for (int i = 0; i < kStyles; ++i) {
        const int st = (int)satStyleOrder()[i];
        double v[3];
        for (int os = 0; os < 3; ++os) {
            p = oneBand(st, 12);
            p.oversampling = os;
            v[os] = benchPercent(p, fs, seconds, voice);
        }
        const double rel = (v[0] - base0) / warm;
        std::printf("  %-14s %8.3f%% %8.3f%% %8.3f%%   %.2f (%.1f)\n", name(st), v[0], v[1], v[2], rel, satStyleInfo((SatStyle)st).cost);
    }

    std::printf("  bands x oversampling, Tube Warm on every band:\n  %-10s %9s %9s %9s\n", "", "off", "2x", "4x");
    for (int bands = 1; bands <= kSatMaxBands; ++bands) {
        std::printf("  %d band%s    ", bands, bands > 1 ? "s" : " ");
        for (int os = 0; os < 3; ++os) {
            p = oneBand(0, 12);
            p.numBands = bands;
            p.oversampling = os;
            for (auto& b : p.bands) b.driveDb = 12;
            std::printf("%8.3f%% ", benchPercent(p, fs, seconds, voice));
        }
        std::printf("\n");
    }

    auto typical = [&](int style, bool fb, bool mod) {
        SatParams q;
        q.enabled = 1;
        q.numBands = 3;
        q.oversampling = 1;
        for (auto& b : q.bands) {
            b.style = style;
            b.driveDb = 12;
            b.tone = 0.3f;
            if (fb) b.feedback = 0.5f;
            if (mod) { b.lfoDepth[0] = 0.5f; b.envDepth[1] = 0.5f; b.dynamics = 0.5f; }
        }
        return q;
    };
    const double t0 = benchPercent(typical((int)SatStyle::WarmTube, false, false), fs, seconds, voice);
    const double t1 = benchPercent(typical((int)SatStyle::WarmTube, false, true), fs, seconds, voice);
    const double t2 = benchPercent(typical((int)SatStyle::WarmTube, true, false), fs, seconds, voice);
    std::printf("  typical: 3 bands, 2x, Tube Warm            %.3f%%\n", t0);
    std::printf("  ... + LFO, envelope and dynamics on all 3   %.3f%%  (modulation costs %.3f%%)\n", t1, t1 - t0);
    std::printf("  ... + feedback on all 3                     %.3f%%  (feedback costs %.3f%% per band)\n", t2, (t2 - t0) / 3);
    SatParams w = typical((int)SatStyle::Megaphone, true, true);
    w.numBands = 6;
    w.oversampling = 2;
    w.mix = 0.5f;
    const double worst = benchPercent(w, fs, seconds, voice);
    std::printf("  worst case: 6 bands, 4x, Megaphone + feedback + modulation everywhere, global mix: %.3f%%\n", worst);
    for (double rate : {44100.0, 192000.0}) {
        const auto v2 = makeVoice(rate, 2.0, -9.0f);
        std::printf("  at %.1f kHz: typical %.3f%%, worst case %.3f%%\n", rate / 1000, benchPercent(typical((int)SatStyle::WarmTube, false, false), rate, seconds, v2),
                    benchPercent(w, rate, seconds, v2));
    }
#ifdef NDEBUG
    CHECK(t0 < 2.0, "typical 3-band 2x preset must stay well under 2%% of a core: %.3f%%", t0);
#endif

    // The estimate the UI uses to split the measured load: check it against the measurements above.
    const SatCost ce = Saturator::costEstimate(typical((int)SatStyle::WarmTube, false, false));
    const SatCost cw = Saturator::costEstimate(w);
    std::printf("  cost estimate: typical %.1f units, worst %.1f units -> ratio %.2f (measured ratio %.2f)\n", ce.total(), cw.total(), cw.total() / ce.total(),
                worst / t0);
}

int main(int argc, char** argv) {
    const bool benchOnly = argc > 1 && !std::strcmp(argv[1], "--bench");
    const bool report = argc > 1 && !std::strcmp(argv[1], "--styles");
    if (!benchOnly) {
        testStyleTable();
        testLegacyStylesUnchanged();
        testFiniteAndBounded();
        testBadInput();
        testSilence();
        testSmoothChanges();
        testLatency();
        testBlockSize();
        testAutoGain(report);
        testModulation();
        testGlobalMixIsPhaseMatched();
        testFeedbackResonates();
        testPresets(report);
        testChainIdleContract();
    }
    if (!report) benchmark(benchOnly ? 4.0 : 0.5);
    std::printf(g_fail ? "\n%d FAILURE(S)\n" : "\nall tests passed\n", g_fail);
    return g_fail;
}
