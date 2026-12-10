// gibAudio - offline DSP tests. Exit code = number of failures.
#include "dsp/Biquad.h"
#include "dsp/TestSignal.h"
#include "dsp/VoiceChain.h"
#include "engine/ParamsIO.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <memory>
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

static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// RMS gain (dB) of a processor for a steady sine, measured after settling.
template <typename F> static double sineGainDb(double fs, double f, F&& proc, float amp = 0.1f) {
    const int settle = (int)fs / 2, measure = (int)fs / 2;
    double inSq = 0, outSq = 0;
    float blk[kSubBlock];
    for (int i = 0; i < settle + measure; i += kSubBlock) {
        for (int k = 0; k < kSubBlock; ++k) blk[k] = amp * (float)std::sin(2 * kPi * f * (i + k) / fs);
        float in[kSubBlock];
        std::copy(blk, blk + kSubBlock, in);
        proc(blk, kSubBlock);
        if (i >= settle)
            for (int k = 0; k < kSubBlock; ++k) { inSq += in[k] * in[k]; outSq += blk[k] * blk[k]; }
    }
    return 10.0 * std::log10(outSq / inSq);
}

static void testBiquadDesigns() {
    std::printf("biquad designs\n");
    const double fs = 48000;
    CHECK(near(design::magnitudeDb(design::bell(fs, 1000, 6, 1), fs, 1000), 6, 0.01), "bell centre");
    CHECK(near(design::magnitudeDb(design::bell(fs, 1000, 6, 1), fs, 50), 0, 0.2), "bell far");
    CHECK(near(design::magnitudeDb(design::lowShelf(fs, 200, -4, 0.707), fs, 20), -4, 0.1), "low shelf");
    CHECK(near(design::magnitudeDb(design::highShelf(fs, 8000, 3, 0.707), fs, 20000), 3, 0.2), "high shelf");
    CHECK(std::fabs(design::magnitudeDb(design::allpass(fs, 1000, 0.7), fs, 300)) < 1e-6, "allpass flat");

    EqParams eq;
    eq.bands[0] = {1, (int32_t)EqType::LowCut, 80, 0, 0.707f, 24};
    CHECK(near(Equalizer::responseDb(eq, fs, 80), -3.01, 0.05), "LR cut -3dB at fc: %.2f", Equalizer::responseDb(eq, fs, 80));
    CHECK(near(Equalizer::responseDb(eq, fs, 40), -24.1, 0.3), "24dB/oct: %.2f", Equalizer::responseDb(eq, fs, 40));
    eq.bands[0].slopeDbOct = 48;
    CHECK(near(Equalizer::responseDb(eq, fs, 40), -48.2, 0.5), "48dB/oct: %.2f", Equalizer::responseDb(eq, fs, 40));
}

static void testEqProcessing() {
    std::printf("eq processing matches the designed response\n");
    const double fs = 48000;
    EqParams p;
    p.bands[0] = {1, (int32_t)EqType::Bell, 2000, 9, 1.5f, 24};
    p.bands[1] = {1, (int32_t)EqType::LowCut, 100, 0, 0.707f, 36};
    Equalizer eq;
    eq.prepare(fs);
    eq.setParams(p);
    for (double f : {60.0, 500.0, 2000.0, 9000.0}) {
        Equalizer e2 = eq;
        const double got = sineGainDb(fs, f, [&](float* x, int n) { e2.process(x, n); });
        const double want = Equalizer::responseDb(p, fs, f);
        CHECK(near(got, want, 0.15), "f=%.0f got %.2f want %.2f", f, got, want);
    }
}

static void testOversampler() {
    std::printf("oversampler round trip\n");
    const double fs = 48000;
    for (int lg : {1, 2}) {
        Oversampler os;
        os.prepare(kSubBlock);
        os.setFactor(lg);
        std::vector<float> up(kSubBlock * 4);
        for (double f : {100.0, 1000.0, 10000.0, 18000.0}) {
            os.reset();
            const double g = sineGainDb(fs, f, [&](float* x, int n) {
                os.up(x, up.data(), n);
                os.down(up.data(), x, n);
            });
            CHECK(near(g, 0, 0.05), "%dx f=%.0f gain %.3f dB", 1 << lg, f, g);
        }
        CHECK(os.latencySamples() > 0 && os.latencySamples() < 48, "latency %.1f", os.latencySamples());
    }
}

static void testCrossoverFlat() {
    std::printf("color crossovers sum flat (bands bypassed)\n");
    const double fs = 48000;
    for (int bands : {2, 3, 6}) {
        for (int osf : {0, 1}) {
            SatParams p;
            p.enabled = 1;
            p.numBands = bands;
            p.oversampling = osf;
            for (auto& b : p.bands) b.enabled = 0;
            Saturator s;
            s.prepare(fs, kSubBlock);
            s.setParams(p);
            for (double f : {50.0, 190.0, 1000.0, 5000.0, 15000.0}) {
                Saturator s2 = s;
                const double g = sineGainDb(fs, f, [&](float* x, int n) { s2.process(x, n); });
                CHECK(near(g, 0, 0.1), "bands=%d os=%d f=%.0f gain %.3f", bands, osf, f, g);
            }
        }
    }
}

static void testSaturationAutoGain() {
    std::printf("drive auto-gain keeps level (plain shapers on a sine; drive_tests covers every style on a voice)\n");
    const double fs = 48000;
    for (int st = 0; st <= (int)SatStyle::Foldback; ++st) {
        SatParams p;
        p.enabled = 1;
        p.bands[0].style = st;
        p.bands[0].driveDb = 12;
        Saturator s;
        s.prepare(fs, kSubBlock);
        s.setParams(p);
        const double g = sineGainDb(fs, 500, [&](float* x, int n) { s.process(x, n); }, 0.125f);
        CHECK(near(g, 0, 1.0), "%s: %.2f dB", toString((SatStyle)st), g);
    }
}

static void testCompressorCurve() {
    std::printf("compressor static curve\n");
    CompParams p;
    p.thresholdDb = -20;
    p.ratio = 4;
    p.kneeDb = 0;
    CHECK(near(Compressor::staticCurveDb(p, 0), -15, 1e-4), "hard knee");
    CHECK(near(Compressor::staticCurveDb(p, -30), -30, 1e-4), "below");
    p.kneeDb = 10;
    CHECK(near(Compressor::staticCurveDb(p, -25.0001f), -25.0001, 1e-3), "knee start");
    CHECK(near(Compressor::staticCurveDb(p, -15), -18.75, 1e-3), "knee end");
}

static void testLeveler() {
    std::printf("compressor leveler: lift inside the window, push down below the floor\n");
    CompParams p;
    p.thresholdDb = -10;
    p.ratio = 3;
    p.kneeDb = 0;
    p.upEnabled = 1;
    p.upThresholdDb = -30;
    p.upRatio = 2;
    p.maxBoostDb = 12;
    p.floorDb = -50;
    CHECK(near(Compressor::staticCurveDb(p, -40), -35, 1e-3), "boost half way: %.2f", Compressor::staticCurveDb(p, -40));
    CHECK(near(Compressor::staticCurveDb(p, -20), -20, 1e-3), "inside window untouched");
    // Below the floor: never boosted, pushed down 2:1 (10 dB under -> 20 dB under), capped at 12 dB.
    CHECK(near(Compressor::staticCurveDb(p, -60), -70, 1e-3), "below floor pushed down: %.2f", Compressor::staticCurveDb(p, -60));
    CHECK(near(Compressor::staticCurveDb(p, -80), -92, 1e-3), "below-floor cut capped at range");
    {
        CompParams q = p;
        q.belowRatio = 1;
        CHECK(near(Compressor::staticCurveDb(q, -60), -60, 1e-3), "below ratio 1:1 = off, noise left alone");
    }
    CHECK(near(Compressor::staticCurveDb(p, 0), -10 + 10.0f / 3, 1e-3), "downward still works");

    // Dynamic: a steady -40 dBFS sine gets lifted ~5 dB; a -65 dBFS one is turned down 12 dB.
    const double fs = 48000;
    p.autoMakeup = 0;
    p.attackMs = 5;
    p.releaseMs = 50;
    p.detectorMs = 20;
    for (auto [amp, want] : {std::pair{0.01f, 5.0}, std::pair{0.00056f, -12.0}}) {
        Compressor c;
        c.prepare(fs);
        c.setParams(p);
        const double g = sineGainDb(fs, 1000, [&](float* x, int n) { c.process(x, n); }, amp);
        CHECK(near(g, want, 0.6), "amp %.5f gain %.2f want %.1f", amp, g, want);
    }
}

static void testDenoiser() {
    std::printf("denoiser learns hiss, attenuates it, leaves voice bands alone\n");
    const double fs = 48000;
    Denoiser d;
    d.prepare(fs);
    DenoiseParams p;
    d.setParams(p);
    uint32_t seed = 3;
    auto noise = [&] { seed = seed * 1664525u + 1013904223u; return 0.002f * ((int32_t)seed / 2147483648.0f); };
    float blk[kSubBlock];
    d.startLearning(1.0f);
    for (int i = 0; i < (int)fs * 2 / kSubBlock; ++i) {
        for (auto& v : blk) v = noise();
        d.process(blk, kSubBlock);
    }
    float prof[kDenoiseBands];
    CHECK(d.takeLearnedProfile(prof), "profile ready");
    for (int b = 0; b < kDenoiseBands; ++b) p.floorDb[b] = prof[b];
    p.enabled = 1;
    p.learned = 1;
    p.reductionDb = 10;
    d.setParams(p);
    double inSq = 0, outSq = 0;
    for (int i = 0; i < (int)fs * 2 / kSubBlock; ++i) {
        for (auto& v : blk) v = noise();
        float in[kSubBlock];
        std::copy(blk, blk + kSubBlock, in);
        d.process(blk, kSubBlock);
        if (i > (int)fs / kSubBlock)
            for (int k = 0; k < kSubBlock; ++k) { inSq += in[k] * in[k]; outSq += blk[k] * blk[k]; }
    }
    const double nr = 10 * std::log10(outSq / inSq);
    CHECK(nr < -6.0 && nr > -16.0, "noise reduced by %.1f dB", nr);
    // A loud 1 kHz tone on top of the noise: its band must open up (near-unity gain).
    const double g = sineGainDb(fs, 1000, [&](float* x, int n) {
        for (int k = 0; k < n; ++k) x[k] += noise();
        d.process(x, n);
    }, 0.1f);
    CHECK(g > -1.0, "voice band kept: %.2f dB", g);

    // The point of a spectral denoiser: noise is reduced *while* the voice is there.
    // Tone at 300 Hz + noise; measure what's left above 3 kHz (noise only).
    Biquad hpIn[2], hpOut[2];
    for (int s = 0; s < 2; ++s) hpIn[s].c = hpOut[s].c = design::highpass(fs, 3000, 0.707);
    double nIn = 0, nOut = 0;
    for (int i = 0; i < (int)fs * 2 / kSubBlock; ++i) {
        float in[kSubBlock];
        for (int k = 0; k < kSubBlock; ++k) blk[k] = 0.1f * (float)std::sin(2 * kPi * 300 * (i * kSubBlock + k) / fs) + noise();
        std::copy(blk, blk + kSubBlock, in);
        d.process(blk, kSubBlock);
        for (int k = 0; k < kSubBlock; ++k) {
            const double a = hpIn[1].process(hpIn[0].process(in[k])), b = hpOut[1].process(hpOut[0].process(blk[k]));
            if (i > (int)fs / kSubBlock) { nIn += a * a; nOut += b * b; }
        }
    }
    const double under = 10 * std::log10(nOut / nIn);
    CHECK(under < -6.0, "noise under the voice reduced by %.1f dB", under);
    CHECK(d.latencySamples() == 512, "latency reported: %d", d.latencySamples());
}

static void testPresetFiles() {
    std::printf("preset files use only known keys\n");
    std::set<std::string> known;
    for (auto& [k, v] : parseKeyValues(serializeParams(defaultVoiceParams()))) known.insert(k);
    const std::filesystem::path dir = std::filesystem::path(GIB_SOURCE_DIR) / "presets";
    if (!std::filesystem::exists(dir)) return;
    int files = 0;
    for (auto& e : std::filesystem::recursive_directory_iterator(dir)) {
        if (e.path().extension() != ".ini") continue;
        if (const auto sub = e.path().parent_path().filename(); sub == "playback" || sub == "playback-modes") continue;   // pb.* keys: playback_tests
        ++files;
        std::ifstream f(e.path());
        std::stringstream ss;
        ss << f.rdbuf();
        const auto kv = parseKeyValues(ss.str());
        const std::string cat = e.path().parent_path().filename().string();
        CHECK(kv.count("preset.name") && kv.count("preset.description"), "%s: header", e.path().string().c_str());
        for (auto& [k, v] : kv) {
            if (k.rfind("preset.", 0) == 0) continue;
            CHECK(known.count(k), "%s: unknown key '%s'", e.path().filename().string().c_str(), k.c_str());
            if (cat != "chain")
                CHECK(k.rfind((cat == "color" ? std::string("color") : cat) + ".", 0) == 0, "%s: key '%s' outside category",
                      e.path().filename().string().c_str(), k.c_str());
            else
                CHECK(k.rfind("input.", 0) != 0 && k != "bypass" && k != "denoise.learned" && k.rfind("denoise.floor", 0) != 0,
                      "%s: chain preset must not set '%s'", e.path().filename().string().c_str(), k.c_str());
        }
    }
    std::printf("  checked %d preset files\n", files);
}

static void testGateAndIdle() {
    std::printf("gate opens on voice, closes on hiss, chain idles\n");
    const double fs = 48000;
    VoiceParams vp = defaultVoiceParams();
    vp.sat.enabled = 1;
    auto chain = std::make_unique<VoiceChain>();
    chain->prepare(fs);
    chain->setParams(vp);
    auto shared = std::make_unique<SharedState>();

    TestVoice tv;
    tv.prepare(fs, -65.0f);
    std::vector<float> in(480 * 2), out(480 * 2);
    int idleBlocks = 0, activeBlocks = 0;
    for (int blk = 0; blk < 100 * 4; ++blk) {   // 4 s: one sentence + pause
        for (int i = 0; i < 480; ++i) { in[2 * i] = tv.next(); in[2 * i + 1] = 0.0f; }
        chain->process(in.data(), 2, out.data(), 2, 480, shared.get());
        const double t = blk * 0.01;
        if (t > 0.3 && t < 2.0) activeBlocks += chain->idle() ? 0 : 1;
        if (t > 3.0 && t < 3.55) idleBlocks += chain->idle() ? 1 : 0;
        for (float v : out) CHECK(std::isfinite(v), "finite");
    }
    CHECK(activeBlocks > 150, "active during speech: %d", activeBlocks);
    CHECK(idleBlocks > 50, "idle during pause: %d", idleBlocks);
}

static void testExtremeParams() {
    std::printf("extreme params stay finite and clipped\n");
    const double fs = 96000;
    VoiceParams vp = defaultVoiceParams();
    vp.input.gainDb = 24;
    vp.gate.enabled = 0;
    for (auto& b : vp.eq.bands) { b.enabled = 1; b.type = (int)EqType::Bell; b.gainDb = 18; b.q = 20; }
    vp.comp.ratio = 50;
    vp.comp.attackMs = 0.05f;
    vp.sat.enabled = 1;
    vp.sat.numBands = 6;
    vp.sat.oversampling = 2;
    for (auto& b : vp.sat.bands) { b.style = (int)SatStyle::Foldback; b.driveDb = 36; b.bias = 1; }
    auto chain = std::make_unique<VoiceChain>();
    chain->prepare(fs);
    chain->setParams(vp);
    uint32_t seed = 1;
    std::vector<float> buf(1024);
    float peak = 0;
    for (int blk = 0; blk < 200; ++blk) {
        for (auto& v : buf) { seed = seed * 1664525u + 1013904223u; v = (int32_t)seed / 2147483648.0f; }
        chain->process(buf.data(), 1, buf.data(), 1, (int)buf.size(), nullptr);
        for (float v : buf) {
            CHECK(std::isfinite(v), "finite");
            peak = std::max(peak, std::fabs(v));
        }
    }
    CHECK(peak <= 1.0f, "soft clip ceiling: %.3f", peak);
}

static void testParamsRoundTrip() {
    std::printf("params serialize round trip\n");
    VoiceParams a = defaultVoiceParams();
    a.eq.bands[3].freq = 1234.5f;
    a.sat.numBands = 4;
    a.gate.thresholdDb = -51.25f;
    VoiceParams b;
    deserializeParams(serializeParams(a), b);
    CHECK(std::memcmp(&a, &b, sizeof(a)) == 0, "identical");
}

int main() {
    testBiquadDesigns();
    testEqProcessing();
    testOversampler();
    testCrossoverFlat();
    testSaturationAutoGain();
    testCompressorCurve();
    testLeveler();
    testDenoiser();
    testGateAndIdle();
    testExtremeParams();
    testPresetFiles();
    testParamsRoundTrip();
    std::printf(g_fail ? "\n%d FAILURE(S)\n" : "\nall tests passed\n", g_fail);
    return g_fail;
}
