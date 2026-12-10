// gibAudio - tests for the AI noise removal stage (RNNoise) and the resampler around it.
#include "dsp/AiDenoise.h"
#include "dsp/Resampler.h"
#include "dsp/TestSignal.h"
#include "dsp/VoiceChain.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace gib;

static int g_fail = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        if (!(c)) {                                                         \
            ++g_fail;                                                       \
            std::printf("  FAIL %s:%d  %s  ", __FILE__, __LINE__, #c);      \
            std::printf(__VA_ARGS__);                                       \
            std::printf("\n");                                              \
        }                                                                   \
    } while (0)

static double rmsDb(const std::vector<float>& x, size_t a, size_t b) {
    double e = 1e-30;
    for (size_t i = a; i < b && i < x.size(); ++i) e += (double)x[i] * x[i];
    return 10.0 * std::log10(e / (double)std::max<size_t>(1, b - a));
}

// Runs `in` through a denoiser in blocks of `block`; awake for every sample unless `awake` says otherwise.
static std::vector<float> run(AiDenoiser& d, const std::vector<float>& in, int block, const std::vector<char>* awake = nullptr) {
    std::vector<float> out = in;
    for (size_t off = 0; off < out.size(); off += (size_t)block) {
        const int n = (int)std::min<size_t>((size_t)block, out.size() - off);
        d.process(out.data() + off, n, awake ? (*awake)[off] != 0 : true);
    }
    return out;
}

static void testResampler() {
    std::printf("resampler\n");
    for (const double fs : {44100.0, 32000.0, 96000.0}) {
        Resampler up, down;
        up.prepare(fs, 48000.0, 64);
        down.prepare(48000.0, fs, 256);
        const int n = (int)fs;   // 1 s of a 1 kHz sine
        std::vector<float> x((size_t)n), y, z;
        for (int i = 0; i < n; ++i) x[(size_t)i] = 0.5f * (float)std::sin(2.0 * 3.141592653589793 * 1000.0 * i / fs);
        float t48[256], tf[512];
        for (int off = 0; off < n; off += 64) {
            const int m = up.process(x.data() + off, std::min(64, n - off), t48, 256);
            for (int i = 0; i < m; ++i) y.push_back(t48[i]);
        }
        for (size_t off = 0; off < y.size(); off += 200) {
            const int m = down.process(y.data() + off, (int)std::min<size_t>(200, y.size() - off), tf, 512);
            for (int i = 0; i < m; ++i) z.push_back(tf[i]);
        }
        // output m is the input at time m: compare directly (skip the edges)
        double err = 0.0, ref = 0.0;
        for (size_t i = 200; i + 200 < std::min(z.size(), x.size()); ++i) {
            err += ((double)z[i] - x[i]) * ((double)z[i] - x[i]);
            ref += (double)x[i] * x[i];
        }
        const double snr = 10.0 * std::log10(ref / std::max(err, 1e-30));
        std::printf("  %6.0f Hz -> 48 kHz -> back: 1 kHz sine, error %.1f dB below the signal, %zu of %d samples\n", fs, snr, z.size(), n);
        CHECK(snr > 60.0, "round trip at %.0f Hz is not clean: %.1f dB", fs, snr);
        const size_t tail = (size_t)(Resampler::kHalf * (1.0 + std::max(1.0, fs / 48000.0))) + 4;   // still inside the two filters
        CHECK(z.size() + tail >= x.size(), "lost samples: %zu of %zu", z.size(), x.size());
    }
}

static void testLatencyAndFlow() {
    std::printf("latency and flow (no dropouts at any rate or block size)\n");
    for (const double fs : {44100.0, 48000.0, 96000.0, 32000.0}) {
        for (const int block : {1, 7, 32}) {
            AiDenoiser d;
            d.prepare(fs, 32);
            AiDenoiseParams p;
            p.enabled = 1;
            p.strength = 0.0f;   // dry only: the output must be the input delayed by latencySamples()
            d.setParams(p);
            const int n = (int)(fs * 0.5);
            std::vector<float> x((size_t)n);
            std::mt19937 rng(1);
            std::uniform_real_distribution<float> u(-0.5f, 0.5f);
            for (auto& v : x) v = u(rng);
            const auto y = run(d, x, block);
            const int L = d.latencySamples();
            double err = 0.0;
            for (int i = L; i < n; ++i) err = std::max(err, (double)std::fabs(y[(size_t)i] - x[(size_t)(i - L)]));
            CHECK(err < 1e-6, "%.0f Hz block %d: dry path is not the input delayed by %d (max err %g)", fs, block, L, err);
            CHECK(d.underruns() == 0, "%.0f Hz block %d: %d underruns", fs, block, d.underruns());
            if (block == 32) std::printf("  %6.0f Hz: latency %d samples = %.2f ms, underruns %d\n", fs, L, 1000.0 * L / fs, d.underruns());
        }
    }
    // wet path: where does the cleaned voice line up with the input? (cross-correlation peak)
    for (const double fs : {48000.0, 44100.0}) {
        AiDenoiser d;
        d.prepare(fs, 32);
        AiDenoiseParams p;
        p.enabled = 1;
        d.setParams(p);
        TestVoice v;
        v.prepare(fs, -200.0f);   // no hiss: just the voice
        std::vector<float> x((size_t)(fs * 3));
        for (auto& s : x) s = v.next();
        const auto y = run(d, x, 32);
        const int L = d.latencySamples();
        int best = 0;
        double bestC = -1e300;
        for (int lag = std::max(0, L - 1000); lag <= L + 1000; ++lag) {
            double c = 0.0;
            for (size_t i = (size_t)fs; i < x.size(); ++i) c += (double)y[i] * x[i - (size_t)lag];
            if (c > bestC) bestC = c, best = lag;
        }
        std::printf("  %6.0f Hz: the cleaned voice lines up with the input at a delay of %d (latencySamples %d)\n", fs, best, L);
        CHECK(std::abs(best - L) <= 2, "%.0f Hz: wet output is %d samples off the reported latency", fs, best - L);
    }
}

static void testReduction() {
    std::printf("noise removal\n");
    for (const double fs : {48000.0, 44100.0}) {
        // hiss alone, and a voice over hiss
        TestVoice noiseOnly, voice;
        noiseOnly.prepare(fs, -40.0f);
        voice.prepare(fs, -40.0f);
        const int n = (int)(fs * 4);
        std::vector<float> hiss((size_t)n);
        std::mt19937 rng(7);
        std::normal_distribution<float> g(0.0f, 1.0f);
        for (auto& s : hiss) s = 0.01f * g(rng);   // -40 dBFS white noise
        AiDenoiser d;
        d.prepare(fs, 32);
        AiDenoiseParams p;
        p.enabled = 1;
        d.setParams(p);
        const auto y = run(d, hiss, 32);
        const double inDb = rmsDb(hiss, (size_t)fs, (size_t)n), outDb = rmsDb(y, (size_t)fs, (size_t)n);
        std::printf("  %6.0f Hz: white noise %.1f dBFS -> %.1f dBFS (%.1f dB removed)\n", fs, inDb, outDb, inDb - outDb);
        CHECK(inDb - outDb > 15.0, "%.0f Hz: only %.1f dB of steady noise removed", fs, inDb - outDb);

        // strength 0.5 keeps the noise floor within ~6 dB of the original
        p.strength = 0.5f;
        d.setParams(p);
        d.reset();
        const auto h = run(d, hiss, 32);
        const double halfDb = rmsDb(h, (size_t)fs, (size_t)n);
        std::printf("  %6.0f Hz: strength 50 %%: %.1f dB removed\n", fs, inDb - halfDb);
        CHECK(inDb - halfDb > 4.0 && inDb - halfDb < 8.0, "%.0f Hz: strength 50 %% removed %.1f dB", fs, inDb - halfDb);
    }
}

static void testSkipAndSafety() {
    std::printf("gate closed: the network is skipped\n");
    const double fs = 48000.0;
    AiDenoiser d;
    d.prepare(fs, 32);
    AiDenoiseParams p;
    p.enabled = 1;
    d.setParams(p);
    const int n = 48000;
    std::vector<float> x((size_t)n);
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> u(-0.01f, 0.01f);
    for (auto& v : x) v = u(rng);
    std::vector<char> asleep((size_t)n, 0);
    const auto y = run(d, x, 32, &asleep);
    CHECK(d.networkFrames() == 0, "the network ran %d frames while the gate was closed", d.networkFrames());
    const int L = d.latencySamples();
    double err = 0.0;
    for (int i = L; i < n; ++i) err = std::max(err, (double)std::fabs(y[(size_t)i] - x[(size_t)(i - L)]));
    CHECK(err < 1e-6, "while skipping, the output is not the delayed input (max err %g)", err);
    std::printf("  1 s closed: %d network frames, %d skipped\n", d.networkFrames(), d.skippedFrames());

    // waking up mid-stream: no jump bigger than the signal itself
    std::vector<char> wake((size_t)n, 0);
    for (int i = n / 2; i < n; ++i) wake[(size_t)i] = 1;
    d.reset();
    const auto w = run(d, x, 32, &wake);
    float step = 0.0f;
    for (int i = 1; i < n; ++i) step = std::max(step, std::fabs(w[(size_t)i] - w[(size_t)i - 1]));
    CHECK(step < 0.05f, "wake-up click: sample step %.3f", step);
    CHECK(d.networkFrames() > 40, "the network did not run after waking (%d frames)", d.networkFrames());

    std::printf("safety\n");
    {   // silence stays silent, garbage parameters are tamed, extreme input stays finite
        AiDenoiser s;
        s.prepare(44100.0, 32);
        AiDenoiseParams q;
        q.enabled = 1;
        q.strength = std::nanf("");
        s.setParams(q);
        std::vector<float> z(44100, 0.0f);
        const auto o = run(s, z, 32);
        float mx = 0.0f;
        for (float v : o) mx = std::max(mx, std::fabs(v));
        CHECK(mx < 1e-6f, "silence in, %g out", mx);
        std::vector<float> loud(44100);
        for (size_t i = 0; i < loud.size(); ++i) loud[i] = (i / 50) % 2 ? 1.0f : -1.0f;
        const auto o2 = run(s, loud, 32);
        bool finite = true;
        for (float v : o2) finite &= std::isfinite(v) && std::fabs(v) < 4.0f;
        CHECK(finite, "full-scale square wave: non-finite or runaway output");
    }
}

static void testChain() {
    std::printf("in the voice chain\n");
    VoiceChain c;
    c.prepare(48000.0);
    VoiceParams p = defaultVoiceParams();
    p.ai.enabled = 1;
    c.setParams(p);
    const float lat = c.latencySamples();
    std::printf("  chain latency with AI denoise: %.0f samples (%.2f ms)\n", lat, lat / 48.0);
    CHECK(lat >= 1400.0f && lat < 1500.0f, "chain latency %.0f", lat);
    p.ai.enabled = 0;
    c.setParams(p);
    CHECK(c.latencySamples() < 1.0f, "AI off still reports latency %.0f", c.latencySamples());
}

static void benchCpu() {
    std::printf("CPU (Release numbers matter)\n");
    for (const double fs : {48000.0, 44100.0}) {
        AiDenoiser d;
        d.prepare(fs, 32);
        AiDenoiseParams p;
        p.enabled = 1;
        d.setParams(p);
        TestVoice v;
        v.prepare(fs, -50.0f);
        const int n = (int)fs * 5;
        std::vector<float> x((size_t)n);
        for (auto& s : x) s = v.next();
        for (const bool awake : {true, false}) {
            std::vector<char> a((size_t)n, awake ? 1 : 0);
            std::vector<float> y = x;
            const auto t0 = std::chrono::steady_clock::now();
            for (size_t off = 0; off < y.size(); off += 32) d.process(y.data() + off, (int)std::min<size_t>(32, y.size() - off), awake);
            const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("  %6.0f Hz, %s: %.1f us per 10 ms (%.2f %% of one core)\n", fs, awake ? "talking (network runs)" : "gate closed (skipped)",
                        sec / 5.0 * 1e6 / 100.0, sec / 5.0 * 100.0);
        }
    }
}

int main() {
    testResampler();
    testLatencyAndFlow();
    testReduction();
    testSkipAndSafety();
    testChain();
    benchCpu();
    if (g_fail) {
        std::printf("\n%d FAILURE(S)\n", g_fail);
        return 1;
    }
    std::printf("\nall tests passed\n");
    return 0;
}
