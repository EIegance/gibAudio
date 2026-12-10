// gibAudio - playback enhancement tests: zero latency, block-size independence, silence, extreme
// inputs, smooth parameter changes, what each component does, CPU. Exit code = number of failures.
#include "dsp/Enhance.h"
#include "dsp/DspCommon.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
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

static void run(Enhancer& e, std::vector<float>& x, int block) {
    const int C = e.channels(), frames = (int)(x.size() / (size_t)C);
    for (int i = 0; i < frames; i += block) e.process(x.data() + (size_t)i * C, std::min(block, frames - i));
}

// ---------------------------------------------------------------- mode presets (recommended values)
struct Mode {
    const char* name;
    EnhanceParams p;
};
static EnhanceParams mk(float spk, float angle, float room, float det, float focus, float thump, float blast, float lev, float width) {
    EnhanceParams p;
    p.enabled = 1;
    p.spkAmount = spk, p.spkAngleDeg = angle, p.spkRoom = room;
    p.detailAmount = det, p.detailFocusHz = focus, p.detailThump = thump, p.blastTaming = blast;
    p.levelAmount = lev, p.width = width;
    return p;
}
static const Mode kModes[] = {
    {"Gaming - Footsteps", mk(0.25f, 30, 0.0f, 0.85f, 3000, 0.35f, 0.8f, 0.3f, 1.15f)},
    {"Gaming - Immersive", mk(0.9f, 35, 0.6f, 0.3f, 3000, 0.2f, 0.4f, 0.0f, 1.2f)},
    {"Music", mk(0.45f, 30, 0.15f, 0.0f, 3000, 0.0f, 0.0f, 0.0f, 1.0f)},
    {"Movie", mk(0.8f, 30, 0.4f, 0.0f, 3000, 0.0f, 0.3f, 0.5f, 1.1f)},
    {"Night", mk(0.3f, 30, 0.0f, 0.3f, 2500, 0.0f, 1.0f, 1.0f, 1.0f)},
    {"Voice / Podcast", mk(0.0f, 30, 0.0f, 0.4f, 2500, 0.0f, 0.3f, 0.6f, 0.3f)},
};
static EnhanceParams allOn() { return mk(1.0f, 30, 1.0f, 1.0f, 3000, 1.0f, 1.0f, 1.0f, 1.5f); }

// Game-like test signal: noise bed with an envelope, tones, bursts (exercises every stage).
static std::vector<float> gameSignal(int frames, int C, double fs, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    std::vector<float> x((size_t)frames * C);
    for (int i = 0; i < frames; ++i) {
        const double t = i / fs;
        const float env = (float)(0.02 + 0.3 * (0.5 + 0.5 * std::sin(2 * kPi * 0.7 * t)));
        const bool burst = std::fmod(t, 1.3) < 0.15;
        for (int c = 0; c < C; ++c) {
            float v = env * u(rng) * 0.5f + 0.05f * (float)std::sin(2 * kPi * (3000 + 150 * c) * t);
            if (burst) v += 0.8f * u(rng);
            x[(size_t)i * C + c] = v;
        }
    }
    return x;
}

static double sineAmp(const float* x, int stride, int n, double f, double fs, long long t0) {
    double s = 0, c = 0;
    for (int i = 0; i < n; ++i) {
        const double ph = 2 * kPi * f * (double)(t0 + i) / fs;
        s += x[(size_t)i * stride] * std::sin(ph), c += x[(size_t)i * stride] * std::cos(ph);
    }
    return 2 * std::hypot(s, c) / n;
}
static double db(double v) { return 20 * std::log10(std::max(v, 1e-12)); }
static bool clean(const std::vector<float>& x, float limit, const char* what) {
    for (size_t i = 0; i < x.size(); ++i) {
        const float v = x[i];
        if (!std::isfinite(v) || std::fpclassify(v) == FP_SUBNORMAL || std::fabs(v) > limit) {
            std::printf("  sample %zu = %g in %s\n", i, (double)v, what);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- tests

static void testNeutral() {
    std::printf("neutral settings are an exact bypass\n");
    for (const int C : {1, 2, 8}) {
        Enhancer e;
        e.prepare(48000, C);
        for (int enabled : {0, 1}) {
            EnhanceParams p;
            p.enabled = enabled;
            e.setParams(p);
            e.reset();
            std::vector<float> x = gameSignal(4800, C, 48000, 1), y = x;
            run(e, y, 480);
            CHECK(x == y && e.idle(), "%d ch, enabled %d: output changed", C, enabled);
        }
        // master switch off with everything else set: still a bypass
        EnhanceParams p = allOn();
        p.enabled = 0;
        e.setParams(p);
        e.reset();
        std::vector<float> x = gameSignal(4800, C, 48000, 2), y = x;
        run(e, y, 480);
        CHECK(x == y, "%d ch: enabled = 0 must bypass", C);
    }
    static_assert(sizeof(EnhanceParams) == 40);
    EnhanceParams a, b;
    CHECK(std::memcmp(&a, &b, sizeof a) == 0, "defaults compare equal with memcmp");
}

static void testLatency() {
    std::printf("latency: zero, and block size changes nothing\n");
    // 1. ipsilateral impulse: virtualizer alone and everything on
    for (const double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
        for (int all = 0; all < 2; ++all) {
            Enhancer e;
            e.prepare(fs, 2);
            e.setParams(all ? allOn() : mk(1, 30, 1, 0, 3000, 0, 0, 0, 1));
            e.reset();
            std::vector<float> x(4800 * 2, 0.0f);
            x[0] = 0.25f;   // L only
            run(e, x, 480);
            int first = -1;
            for (int i = 0; i < 4800 && first < 0; ++i)
                if (x[(size_t)i * 2] != 0.0f) first = i;
            CHECK(first == 0 && std::fabs(x[0]) > (all ? 0.01f : 0.2f), "%.0f Hz %s: L impulse first out at %d (%g)", fs, all ? "all on" : "virtual", first,
                  x[0]);
            if (fs == 48000) std::printf("  %s: impulse 0.25 on L -> L[0] = %.4f\n", all ? "all on " : "virtual", x[0]);
        }
    }
    // 2. bit-identical for block sizes 1, 137, 480, including a parameter change on a common boundary
    for (const int C : {1, 2, 6, 8}) {
        for (const auto& m : kModes) {
            const int half = 137 * 480;   // a boundary in all three runs
            const std::vector<float> in = gameSignal(2 * half, C, 48000, 11);
            std::vector<float> out[3];
            const int blocks[3] = {1, 137, 480};
            for (int k = 0; k < 3; ++k) {
                Enhancer e;
                e.prepare(48000, C);
                e.setParams(allOn());
                e.reset();
                out[k] = in;
                std::vector<float> a(out[k].begin(), out[k].begin() + (size_t)half * C), b(out[k].begin() + (size_t)half * C, out[k].end());
                run(e, a, blocks[k]);
                e.setParams(m.p);
                run(e, b, blocks[k]);
                std::copy(a.begin(), a.end(), out[k].begin());
                std::copy(b.begin(), b.end(), out[k].begin() + (size_t)half * C);
            }
            CHECK(out[0] == out[1] && out[0] == out[2], "%d ch, all on -> %s: output depends on the block size", C, m.name);
        }
    }
}

static void testSilence() {
    std::printf("silence in -> silence out; silence after loud decays to exact zero\n");
    for (const int C : {1, 2, 8}) {
        Enhancer e;
        e.prepare(48000, C);
        e.setParams(allOn());
        e.reset();
        std::vector<float> z((size_t)48000 * C, 0.0f);
        run(e, z, 480);
        bool zero = true;
        for (float v : z) zero = zero && v == 0.0f && !std::signbit(v);
        CHECK(zero, "%d ch: silence produced output", C);

        std::vector<float> x = gameSignal(48000, C, 48000, 3);
        x.resize((size_t)48000 * 4 * C, 0.0f);   // 1 s loud, 3 s silence
        run(e, x, 480);
        CHECK(clean(x, 1.0f, "silence after loud"), "%d ch: NaN / denormal / over 0 dBFS", C);
        bool tail = true;
        for (size_t i = (size_t)48000 * 3 * C; i < x.size(); ++i) tail = tail && x[i] == 0.0f;
        CHECK(tail, "%d ch: last second after the signal stopped is not exactly zero", C);
    }
}

static void testExtremes() {
    std::printf("extreme inputs: full-scale square, Nyquist, DC, all sample rates\n");
    for (const double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
        for (const int C : {1, 2, 8}) {
            Enhancer e;
            e.prepare(fs, C);
            e.setParams(allOn());
            e.reset();
            const int n = (int)fs;
            struct Sig {
                const char* name;
                float (*f)(int, double);
            };
            const Sig sigs[] = {
                {"square 50 Hz", [](int i, double r) { return std::fmod(i * 50.0 / r, 1.0) < 0.5 ? 1.0f : -1.0f; }},
                {"Nyquist", [](int i, double) { return i & 1 ? 1.0f : -1.0f; }},
                {"DC +1", [](int, double) { return 1.0f; }},
                {"DC -1", [](int, double) { return -1.0f; }},
                {"tiny", [](int i, double) { return i & 1 ? 1e-30f : -1e-30f; }},
            };
            for (const Sig& s : sigs) {
                std::vector<float> x((size_t)n * C);
                for (int i = 0; i < n; ++i)
                    for (int c = 0; c < C; ++c) x[(size_t)i * C + c] = (c & 1 ? -1.0f : 1.0f) * s.f(i, fs);
                run(e, x, 480);
                CHECK(clean(x, 1.0f, s.name), "%.0f Hz %d ch %s", fs, C, s.name);
            }
        }
    }
    // Nonsense parameters (shared memory garbage) are sanitized.
    Enhancer e;
    e.prepare(48000, 2);
    EnhanceParams p = allOn();
    p.spkAmount = std::nanf(""), p.spkAngleDeg = 1e9f, p.detailFocusHz = -5, p.width = INFINITY, p.levelAmount = -3;
    e.setParams(p);
    std::vector<float> x = gameSignal(48000, 2, 48000, 5);
    run(e, x, 480);
    CHECK(clean(x, 1.0f, "bad params"), "sanitized params");
}

// Max |y[n] - y[n-1]| over channels 0/1.
static float maxStep(const std::vector<float>& y, int C, size_t from = 1) {
    float m = 0;
    for (size_t i = std::max<size_t>(from, 1); i < y.size() / C; ++i)
        for (int c = 0; c < std::min(C, 2); ++c) m = std::max(m, std::fabs(y[i * C + c] - y[(i - 1) * C + c]));
    return m;
}

static void testRamps() {
    std::printf("parameter changes are smooth (no zipper, no clicks)\n");
    const double fs = 48000;
    const int n = 72000, sw = 24000;
    std::vector<float> in((size_t)n * 2);
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        in[(size_t)i * 2] = (float)(0.3 * std::sin(2 * kPi * 220 * t) + 0.05 * std::sin(2 * kPi * 3000 * t));
        in[(size_t)i * 2 + 1] = (float)(0.3 * std::sin(2 * kPi * 330 * t + 1) + 0.05 * std::sin(2 * kPi * 2500 * t));
    }
    EnhanceParams off;
    off.enabled = 1;
    struct Case {
        const char* name;
        EnhanceParams a, b;
    };
    auto with = [&](auto fn) {
        EnhanceParams p = off;
        fn(p);
        return p;
    };
    const Case cases[] = {
        {"width 1 -> 2", off, with([](EnhanceParams& p) { p.width = 2; })},
        {"width 1 -> 0", off, with([](EnhanceParams& p) { p.width = 0; })},
        {"speakers 0 -> 1 + room", off, with([](EnhanceParams& p) { p.spkAmount = 1, p.spkRoom = 1; })},
        {"angle 20 -> 60", with([](EnhanceParams& p) { p.spkAmount = 1, p.spkAngleDeg = 20; }), with([](EnhanceParams& p) { p.spkAmount = 1, p.spkAngleDeg = 60; })},
        {"detail 0 -> 1, focus", with([](EnhanceParams& p) { p.detailFocusHz = 1500; }), with([](EnhanceParams& p) { p.detailAmount = 1, p.detailThump = 1, p.detailFocusHz = 5000; })},
        {"focus 1500 -> 5000", with([](EnhanceParams& p) { p.detailAmount = 1, p.detailFocusHz = 1500; }), with([](EnhanceParams& p) { p.detailAmount = 1, p.detailFocusHz = 5000; })},
        {"leveler 0 -> 1", off, with([](EnhanceParams& p) { p.levelAmount = 1; })},
        {"blast 0 -> 1", off, with([](EnhanceParams& p) { p.blastTaming = 1; })},
        {"all on -> master off", allOn(), with([](EnhanceParams& p) { p.enabled = 0; })},
        {"master off -> all on", with([](EnhanceParams& p) { p.enabled = 0; }), allOn()},
        {"Footsteps -> Movie", kModes[0].p, kModes[3].p},
        {"Immersive -> Voice", kModes[1].p, kModes[5].p},
    };
    for (const Case& c : cases) {
        auto render = [&](const EnhanceParams& a, const EnhanceParams* b) {
            Enhancer e;
            e.prepare(fs, 2);
            e.setParams(a);
            e.reset();
            std::vector<float> y = in;
            std::vector<float> p1(y.begin(), y.begin() + sw * 2), p2(y.begin() + sw * 2, y.end());
            run(e, p1, 480);
            if (b) e.setParams(*b);
            run(e, p2, 480);
            std::copy(p1.begin(), p1.end(), y.begin());
            std::copy(p2.begin(), p2.end(), y.begin() + sw * 2);
            return y;
        };
        const std::vector<float> ya = render(c.a, nullptr), yb = render(c.b, nullptr), yt = render(c.a, &c.b);
        const float steady = std::max(maxStep(ya, 2), maxStep(yb, 2)), trans = maxStep(yt, 2);
        CHECK(trans <= 1.1f * steady + 1e-3f, "%s: max step %.5f while steady states have %.5f", c.name, trans, steady);
        // What an unsmoothed switch would do: A's output up to the switch, then B's.
        std::vector<float> splice = ya;
        std::copy(yb.begin() + sw * 2, yb.end(), splice.begin() + sw * 2);
        std::printf("  %-24s max step %.4f (steady %.4f, hard switch would be %.4f)\n", c.name, trans, steady, maxStep(splice, 2));
    }
}

static void testVirtualizer() {
    std::printf("virtual speakers: ITD, head shadow, levels, room\n");
    for (const double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
        for (const float angle : {20.0f, 30.0f, 60.0f}) {
            Enhancer e;
            e.prepare(fs, 2);
            e.setParams(mk(1, angle, 0, 0, 3000, 0, 0, 0, 1));
            e.reset();
            const int n0 = 100, N = (int)(fs * 0.05);
            std::vector<float> x((size_t)N * 2, 0.0f);
            x[(size_t)n0 * 2] = 0.5f;
            run(e, x, 480);
            const double phi = angle * kPi / 180, itd = fs * 0.0875 / 343 * (phi + std::sin(phi));
            int arg = 0;
            float pk = 0;
            for (int i = 0; i < N; ++i)
                if (std::fabs(x[(size_t)i * 2 + 1]) > pk) pk = std::fabs(x[(size_t)i * 2 + 1]), arg = i;
            int first = -1;
            for (int i = 0; i < N && first < 0; ++i)
                if (x[(size_t)i * 2 + 1] != 0.0f) first = i;
            CHECK(std::fabs(arg - (n0 + itd)) <= 1.0, "%.0f Hz %.0f deg: R peak at +%d, ITD %.2f samples", fs, angle, arg - n0, itd);
            CHECK(first >= n0 + (int)itd - 1, "%.0f Hz %.0f deg: R starts %d samples early", fs, angle, n0 + (int)itd - 1 - first);
            CHECK(x[(size_t)n0 * 2] > 0.4f && x[(size_t)(n0 - 1) * 2] == 0.0f, "%.0f Hz: L direct path is in the same sample (%g)", fs, x[(size_t)n0 * 2]);
            if (fs == 48000) std::printf("  %2.0f deg: R peak +%d samples (ITD %.2f = %.0f us), direct L[0] %.3f\n", angle, arg - n0, itd, itd / fs * 1e6, x[(size_t)n0 * 2]);
        }
    }
    // Interaural level vs frequency for an L-only sine: bass crossfeed = k, treble shadowed by the head.
    const double fs = 48000;
    auto ild = [&](float angle, double f, float amount) {
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(mk(amount, angle, 0, 0, 3000, 0, 0, 0, 1));
        e.reset();
        const int settle = 4800, n = 48000;
        std::vector<float> x((size_t)(settle + n) * 2, 0.0f);
        for (int i = 0; i < settle + n; ++i) x[(size_t)i * 2] = (float)(0.25 * std::sin(2 * kPi * f * i / fs));
        run(e, x, 480);
        return db(sineAmp(x.data() + (size_t)settle * 2 + 1, 2, n, f, fs, settle)) - db(sineAmp(x.data() + (size_t)settle * 2, 2, n, f, fs, settle));
    };
    const double lf = ild(30, 100, 1), hf = ild(30, 8000, 1), hf60 = ild(60, 8000, 1), hf20 = ild(20, 8000, 1), half = ild(30, 100, 0.5f);
    std::printf("  R/L for an L-only sine, 30 deg: 100 Hz %.2f dB, 8 kHz %.2f dB (60 deg %.2f, 20 deg %.2f); amount 0.5: 100 Hz %.2f dB\n", lf, hf, hf60, hf20, half);
    CHECK(std::fabs(lf - db(0.65)) < 0.3, "bass crossfeed %.2f dB, expected %.2f", lf, db(0.65));
    CHECK(std::fabs(half - db(0.325)) < 0.3, "half amount: %.2f dB, expected %.2f", half, db(0.325));
    CHECK(hf < lf - 8, "head shadow: 8 kHz %.2f dB vs 100 Hz %.2f dB", hf, lf);
    CHECK(hf60 < hf && hf < hf20, "wider speakers shadow more: %.2f %.2f %.2f", hf20, hf, hf60);
    // Centre (L = R) content stays flat at low and high frequencies (away from the ITD comb).
    for (const double f : {60.0, 150.0, 15000.0}) {
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(mk(1, 30, 0, 0, 3000, 0, 0, 0, 1));
        e.reset();
        const int settle = 4800, n = 48000;
        std::vector<float> x((size_t)(settle + n) * 2);
        for (int i = 0; i < settle + n; ++i) x[(size_t)i * 2] = x[(size_t)i * 2 + 1] = (float)(0.25 * std::sin(2 * kPi * f * i / fs));
        run(e, x, 480);
        const double g = db(sineAmp(x.data() + (size_t)settle * 2, 2, n, f, fs, settle) / 0.25);
        CHECK(std::fabs(g) < (f < 1000 ? 0.3 : 1.5), "centre content at %.0f Hz: %.2f dB", f, g);
    }
    // Room: adds decorrelated reflections on both ears (from an L-only impulse, R gets energy after the ITD too).
    {
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(mk(1, 30, 1, 0, 3000, 0, 0, 0, 1));
        e.reset();
        std::vector<float> x(4800 * 2, 0.0f), y;
        x[0] = 0.5f;
        y = x;
        run(e, y, 480);
        Enhancer d;
        d.prepare(fs, 2);
        d.setParams(mk(1, 30, 0, 0, 3000, 0, 0, 0, 1));
        d.reset();
        run(d, x, 480);
        double el = 0, er = 0;
        for (int i = (int)(0.002 * fs); i < 4800; ++i) {
            const double a = y[(size_t)i * 2] - x[(size_t)i * 2], b = y[(size_t)i * 2 + 1] - x[(size_t)i * 2 + 1];
            el += a * a, er += b * b;
        }
        double e0 = 0;
        for (int i = 0; i < 4800; ++i) e0 += (double)x[(size_t)i * 2] * x[(size_t)i * 2];
        std::printf("  room 1: reflections %.1f dB (L) / %.1f dB (R) relative to the direct sound\n", 10 * std::log10(el / e0), 10 * std::log10(er / e0));
        CHECK(el > e0 * 0.01 && er > e0 * 0.01 && el < e0 * 0.2 && er < e0 * 0.2, "room energy L %.4f R %.4f vs direct %.4f", el, er, e0);
    }
}

// Gain (dB) of a steady sine on both channels through e, after `settle` seconds.
static double sineGain(const EnhanceParams& p, double f, double amp, double settleS = 1.0) {
    const double fs = 48000;
    Enhancer e;
    e.prepare(fs, 2);
    e.setParams(p);
    e.reset();
    const int settle = (int)(settleS * fs), n = 24000;
    std::vector<float> x((size_t)(settle + n) * 2);
    for (int i = 0; i < settle + n; ++i) x[(size_t)i * 2] = x[(size_t)i * 2 + 1] = (float)(amp * std::sin(2 * kPi * f * i / fs));
    run(e, x, 480);
    return db(sineAmp(x.data() + (size_t)settle * 2, 2, n, f, fs, settle) / amp);
}

static void testDetail() {
    std::printf("footsteps / detail: quiet cues lifted, loud ones not\n");
    EnhanceParams p = mk(0, 30, 0, 1, 3000, 0, 0, 0, 1);
    const double quiet = sineGain(p, 3000, 0.01), mid = sineGain(p, 3000, 0.05), loud = sineGain(p, 3000, 0.3), off = sineGain(p, 200, 0.01);
    std::printf("  3 kHz at -40 dBFS: %+.2f dB, -26 dBFS: %+.2f dB, -10 dBFS: %+.2f dB; 200 Hz quiet: %+.2f dB\n", quiet, mid, loud, off);
    CHECK(quiet > 8.0 && quiet < 9.1, "quiet 3 kHz lift %.2f dB", quiet);
    CHECK(loud < 0.5 && loud > -0.1, "loud 3 kHz lift %.2f dB", loud);
    CHECK(mid < quiet && mid > loud, "lift falls with level: %.2f %.2f %.2f", quiet, mid, loud);
    CHECK(std::fabs(off) < 0.5, "outside the band: %.2f dB", off);
    CHECK(std::fabs(sineGain(p, 3000, 1e-5)) < 0.5, "noise floor (-100 dBFS) not lifted");
    EnhanceParams q = p;
    q.detailFocusHz = 1500;
    const double at1500 = sineGain(q, 1500, 0.01), at6k = sineGain(q, 6000, 0.01);
    CHECK(at1500 > 8.0 && at6k < 4.0, "focus moves the band: 1.5 kHz %.2f, 6 kHz %.2f", at1500, at6k);
    EnhanceParams t = mk(0, 30, 0, 0, 3000, 1, 0, 0, 1);
    const double thQ = sineGain(t, 150, 0.01), thL = sineGain(t, 150, 0.3);
    std::printf("  thump 150 Hz: quiet %+.2f dB, loud %+.2f dB\n", thQ, thL);
    CHECK(thQ > 5.0 && thL < 0.5, "thump lift %.2f / %.2f", thQ, thL);
    // A loud mix suppresses the lift of a quiet cue (no new peaks on top of loud passages).
    {
        const double fs = 48000;
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(p);
        e.reset();
        const int n = 48000;
        std::vector<float> x((size_t)n * 2);
        for (int i = 0; i < n; ++i)
            x[(size_t)i * 2] = x[(size_t)i * 2 + 1] = (float)(0.6 * std::sin(2 * kPi * 100 * i / fs) + 0.01 * std::sin(2 * kPi * 3000 * i / fs));
        run(e, x, 480);
        const double g = db(sineAmp(x.data() + (size_t)24000 * 2, 2, 24000, 3000, fs, 24000) / 0.01);
        CHECK(g < 1.0, "quiet cue under a loud mix lifted %.2f dB", g);
    }
}

static void testBlast() {
    std::printf("blast taming: instant attack, no lookahead\n");
    const double fs = 48000;
    const int quiet = 48000, burst = 24000, after = 48000, n = quiet + burst + after;
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> u(-1, 1);
    std::vector<float> in((size_t)n * 2);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c) in[(size_t)i * 2 + c] = (i >= quiet && i < quiet + burst ? 0.9f : 0.01f) * u(rng);
    in[(size_t)quiet * 2] = 0.9f;   // known first burst sample
    auto render = [&](float taming) {
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(mk(0, 30, 0, 0, 3000, 0, taming, 0, 1));
        e.reset();
        std::vector<float> y = in;
        run(e, y, 480);
        return y;
    };
    const std::vector<float> a = render(0.0f), b = render(1.0f), h = render(0.5f);
    auto peak = [](const std::vector<float>& y, int from, int to) {
        float m = 0;
        for (int i = from * 2; i < to * 2; ++i) m = std::max(m, std::fabs(y[(size_t)i]));
        return m;
    };
    const double pa = db(peak(a, quiet, quiet + burst)), pb = db(peak(b, quiet, quiet + burst)), ph = db(peak(h, quiet, quiet + burst));
    const int onset = (int)(0.05 * fs);   // the first 50 ms: the startling part
    const double oa = db(peak(a, quiet, quiet + onset)), ob = db(peak(b, quiet, quiet + onset));
    std::printf("  burst peak: off %.1f dBFS, taming 0.5 %.1f dBFS, taming 1 %.1f dBFS (first 50 ms %.1f -> %.1f dBFS); first burst sample %.3f -> %.3f\n", pa, ph,
                pb, oa, ob, in[(size_t)quiet * 2], b[(size_t)quiet * 2]);
    CHECK(pb < pa - 6 && ph < pa - 3 && ph > pb, "taming: %.1f / %.1f / %.1f dB", pa, ph, pb);
    CHECK(ob < oa - 12, "onset taming: %.1f -> %.1f dB", oa, ob);
    CHECK(std::fabs(b[(size_t)quiet * 2]) < 0.3f * 0.9f, "first sample of the burst already tamed: %g", b[(size_t)quiet * 2]);
    CHECK(a == in, "taming 0 is a bypass");
    // Quiet part untouched before, and recovered 1 s after the burst.
    const double qb = db(peak(b, 24000, quiet)) - db(peak(in, 24000, quiet)), qa = db(peak(b, n - 24000, n)) - db(peak(in, n - 24000, n));
    CHECK(std::fabs(qb) < 0.1 && std::fabs(qa) < 0.5, "quiet parts: before %.2f dB, 0.5 s after %.2f dB", qb, qa);
}

static void testLeveler() {
    std::printf("leveler: reduces the dynamic range\n");
    const double fs = 48000;
    const int sec = 6 * 48000;
    std::mt19937 rng(4);
    std::uniform_real_distribution<float> u(-1, 1);
    const float amps[] = {0.3f, 0.01f, 0.3f, 0.01f};
    std::vector<float> in((size_t)sec * 4 * 2);
    for (int s = 0; s < 4; ++s)
        for (int i = 0; i < sec; ++i)
            for (int c = 0; c < 2; ++c) in[((size_t)s * sec + i) * 2 + c] = amps[s] * u(rng);
    auto rms = [&](const std::vector<float>& y, int s) {   // last 2 s of section s
        double e = 0;
        const size_t a = ((size_t)s * sec + sec - 2 * 48000) * 2, b = ((size_t)s * sec + sec) * 2;
        for (size_t i = a; i < b; ++i) e += (double)y[i] * y[i];
        return 10 * std::log10(e / (double)(b - a));
    };
    for (const float amt : {0.5f, 1.0f}) {
        Enhancer e;
        e.prepare(fs, 2);
        e.setParams(mk(0, 30, 0, 0, 3000, 0, 0, amt, 1));
        e.reset();
        std::vector<float> y = in;
        run(e, y, 480);
        const double inRange = rms(in, 2) - rms(in, 3), outRange = rms(y, 2) - rms(y, 3);
        std::printf("  amount %.1f: loud %.1f -> %.1f dB, quiet %.1f -> %.1f dB RMS; range %.1f -> %.1f dB\n", amt, rms(in, 2), rms(y, 2), rms(in, 3), rms(y, 3), inRange,
                    outRange);
        CHECK(outRange < inRange - (amt == 1.0f ? 15 : 7), "amount %.1f: range %.1f -> %.1f dB", amt, inRange, outRange);
        CHECK(clean(y, 1.0f, "leveler"), "leveler output");
    }
    // Silence and a -90 dBFS hiss are not pumped up.
    EnhanceParams p = mk(0, 30, 0, 0, 3000, 0, 0, 1, 1);
    CHECK(std::fabs(sineGain(p, 1000, 3e-5, 5.0)) < 0.5, "-90 dBFS not boosted (%.2f dB)", sineGain(p, 1000, 3e-5, 5.0));
}

static void testWidth() {
    std::printf("stereo width (mid/side)\n");
    Enhancer e;
    e.prepare(48000, 2);
    std::mt19937 rng(2);
    std::uniform_real_distribution<float> u(-0.4f, 0.4f);
    for (const float w : {0.0f, 0.5f, 1.5f, 2.0f}) {
        e.setParams(mk(0, 30, 0, 0, 3000, 0, 0, 0, w));
        e.reset();
        std::vector<float> mono(9600), side(9600);
        for (size_t i = 0; i < mono.size(); i += 2) {
            mono[i] = mono[i + 1] = u(rng);
            side[i] = u(rng), side[i + 1] = -side[i];
        }
        std::vector<float> m = mono, s = side;
        run(e, m, 480);
        run(e, s, 480);
        CHECK(m == mono, "width %.1f: mono content must be untouched", w);
        float err = 0;
        for (size_t i = 0; i < s.size(); ++i) err = std::max(err, std::fabs(s[i] - w * side[i]));
        CHECK(err < 1e-6f, "width %.1f: side scaled wrong (err %g)", w, err);
    }
    // 1-channel streams: width and virtualizer do nothing, nothing breaks.
    Enhancer one;
    one.prepare(48000, 1);
    one.setParams(mk(1, 30, 1, 0, 3000, 0, 0, 0, 2));
    one.reset();
    std::vector<float> x = gameSignal(4800, 1, 48000, 8), y = x;
    run(one, y, 480);
    CHECK(x == y && one.idle(), "mono: stereo-only stages must be a bypass");
}

static void testGuard() {
    std::printf("output never exceeds 0 dBFS\n");
    for (const auto& m : kModes) {
        for (const int C : {2, 8}) {
            Enhancer e;
            e.prepare(48000, C);
            EnhanceParams p = m.p;
            e.setParams(p);
            e.reset();
            std::vector<float> x = gameSignal(96000, C, 48000, 6);
            for (auto& v : x) v = std::clamp(v * 1.5f, -1.0f, 1.0f);   // hot, clipped master
            run(e, x, 480);
            CHECK(clean(x, 1.0f, m.name), "%s, %d ch", m.name, C);
        }
    }
    // Width 2 on hard-panned full scale: the guard catches the +3.5 dB.
    Enhancer e;
    e.prepare(48000, 2);
    e.setParams(mk(0, 30, 0, 0, 3000, 0, 0, 0, 2));
    e.reset();
    std::vector<float> x(9600);
    for (size_t i = 0; i < x.size(); i += 2) x[i] = (float)std::sin(2 * kPi * 440 * (double)i / 2 / 48000);
    run(e, x, 480);
    float pk = 0;
    for (float v : x) pk = std::max(pk, std::fabs(v));
    CHECK(pk <= 1.0f && e.guardDb() < 0.0f, "width 2: peak %g, guard %.2f dB", pk, e.guardDb());
}

static void testCpu() {
    std::printf("CPU, one 10 ms period at 48 kHz\n");
    for (const int C : {2, 8}) {
        for (int all = 1; all >= 0; --all) {
            Enhancer e;
            e.prepare(48000, C);
            e.setParams(all ? allOn() : kModes[0].p);
            e.reset();
            std::vector<float> src = gameSignal(480 * 50, C, 48000, 12), buf((size_t)480 * C);
            const int blocks = 3000;   // 30 s of audio
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < blocks; ++i) {
                std::copy(src.begin() + (size_t)(i % 50) * 480 * C, src.begin() + (size_t)(i % 50 + 1) * 480 * C, buf.begin());
                e.process(buf.data(), 480);
            }
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const double pct = 100.0 * s / (blocks * 0.010);
            std::printf("  %s, %d ch: %.1f us per 10 ms period (%.3f%% of one core)\n", all ? "all on      " : "Footsteps   ", C, s * 1e6 / blocks, pct);
            if (C == 2 && all) CHECK(pct < 3.0, "stereo all on: %.2f%% of a core", pct);
        }
    }
}

int main() {
    testNeutral();
    testLatency();
    testSilence();
    testExtremes();
    testRamps();
    testVirtualizer();
    testDetail();
    testBlast();
    testLeveler();
    testWidth();
    testGuard();
    testCpu();
    std::printf(g_fail ? "\n%d FAILURE(S)\n" : "\nall tests passed\n", g_fail);
    return g_fail;
}
