// gibAudio - CPU benchmark. Prints the cost of each module/config as a percentage
// of one CPU core at 48 kHz (real-time mono voice).
#include "dsp/TestSignal.h"
#include "dsp/VoiceChain.h"
#include "engine/ParamsIO.h"
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

using namespace gib;

static constexpr double kFs = 48000.0;
static constexpr int kSeconds = 20;
static constexpr int kBlock = 480;   // 10 ms, a typical shared-mode WASAPI period

static std::vector<float> makeSignal(float noiseDb) {
    TestVoice tv;
    tv.prepare(kFs, noiseDb);
    std::vector<float> s((size_t)(kFs * kSeconds));
    for (auto& v : s) v = tv.next();
    return s;
}

static double runChain(const VoiceParams& p, const std::vector<float>& sig) {
    auto chain = std::make_unique<VoiceChain>();
    chain->prepare(kFs);
    chain->setParams(p);
    std::vector<float> buf(kBlock);
    double best = 1e9;
    for (int rep = 0; rep < 3; ++rep) {   // best of 3 to reduce scheduler noise
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t off = 0; off + kBlock <= sig.size(); off += kBlock) {
            std::copy(sig.begin() + off, sig.begin() + off + kBlock, buf.begin());
            chain->process(buf.data(), 1, buf.data(), 1, kBlock, nullptr);
        }
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    return 100.0 * best / kSeconds;   // % of one core
}

static VoiceParams allOff() {
    VoiceParams p = defaultVoiceParams();
    p.gate.enabled = 0;
    p.eq.enabled = 0;
    p.comp.enabled = 0;
    p.sat.enabled = 0;
    p.output.softClip = 0;
    return p;
}

int main() {
    const auto voice = makeSignal(-62.0f);
    std::printf("gibAudio DSP benchmark: %d s mono @ %.0f Hz, %d-sample blocks\n", kSeconds, kFs, kBlock);
    std::printf("%-44s %10s\n", "configuration", "% of 1 core");
    auto row = [&](const char* name, const VoiceParams& p) { std::printf("%-44s %9.3f%%\n", name, runChain(p, voice)); };

    const double base = runChain(allOff(), voice);
    std::printf("%-44s %9.3f%%\n", "baseline (channel select + output only)", base);

    VoiceParams p = allOff();
    p.gate.enabled = 1;
    row("gate", p);

    p = allOff();
    p.eq.enabled = 1;
    for (auto& b : p.eq.bands) b.enabled = 0;
    p.eq.bands[0].enabled = 1;
    row("eq: low cut 24 dB/oct", p);
    for (int i = 1; i < 7; ++i) p.eq.bands[i].enabled = 1, p.eq.bands[i].gainDb = 2.0f;
    row("eq: 7 bands active", p);

    p = allOff();
    p.comp.enabled = 1;
    row("compressor", p);
    p.comp.upEnabled = 1;
    row("compressor + leveler", p);

    p = allOff();
    p.denoise.enabled = 1;
    p.denoise.learned = 1;
    for (auto& f : p.denoise.floorDb) f = -70.0f;
    row("denoise, spectral (quality, 512)", p);
    p.denoise.quality = 0;
    row("denoise, spectral (fast, 256)", p);

    for (int os = 0; os <= 2; ++os) {
        for (int bands : {1, 2, 3, 6}) {
            p = allOff();
            p.sat.enabled = 1;
            p.sat.numBands = bands;
            p.sat.oversampling = os;
            char name[64];
            std::snprintf(name, sizeof(name), "color: %d band%s, %s", bands, bands > 1 ? "s" : "",
                          os == 0 ? "no oversampling" : os == 1 ? "2x oversampling" : "4x oversampling");
            row(name, p);
        }
    }

    VoiceParams def = defaultVoiceParams();
    def.sat.enabled = 1;
    row("full default chain (voice + pauses)", def);

    // Same chain on pure background hiss: the gate is closed, downstream idles.
    std::vector<float> quiet(voice.size());
    uint32_t seed = 7;
    for (auto& v : quiet) { seed = seed * 1664525u + 1013904223u; v = 0.0008f * ((int32_t)seed / 2147483648.0f); }
    std::printf("%-44s %9.3f%%\n", "full default chain, silence (gate idle)", runChain(def, quiet));
    def.gate.enabled = 0;
    std::printf("%-44s %9.3f%%\n", "full default chain, silence, gate off", runChain(def, quiet));
    return 0;
}
