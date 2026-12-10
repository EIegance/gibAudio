// GibAudio - preset loudness meter.
//
// Renders ~20 s of the synthetic talking voice (TestVoice) through a VoiceChain for
// every preset in presets/comp and presets/chain (or the .ini files / folders given on
// the command line) at three input levels, and reports what each preset does to the
// loudness and dynamics of speech:
//
//   in / out    speech RMS (dBFS), measured only while talking (10 ms blocks whose
//               input RMS is above -45 dBFS), same blocks for input and output
//   change      out - in (dB). A level-matched preset sits near 0.
//   avgGR/maxGR average / deepest downward gain reduction while talking (dB)
//   avgUp       average upward (leveler) boost while talking (dB)
//   PLR in/out  peak-to-RMS ratio of the speech (dB): lower out = denser, more compressed
//   spread      p90 - p10 of 100 ms speech levels (dB): lower out = more even
//   noise       background hiss in the pauses, in > out (RMS dBFS): shows the gate and
//               the leveler's below-floor expander (-120 = fully gated)
//
// The voice gets a natural word-to-word level variation (about 12 dB between the
// softest and loudest syllables, plus sentence-level drift) so that leveling and
// compression actually have something to do; the loudest syllables peak at the
// stated input level. Background hiss stays at -62 dBFS regardless of level.
//
// Preset semantics follow docs/PRESETS.md: start from defaultVoiceParams(), apply the
// preset's keys. The denoiser is always forced off (it needs a learned profile).
//
// Usage: preset_loudness [--nogate] [preset.ini | folder]...   (default: presets/comp + presets/chain)
//   --nogate  turn the gate off in every preset, to hear what the compressor alone does
//             to the room noise between sentences
#include "dsp/Compressor.h"
#include "dsp/TestSignal.h"
#include "dsp/VoiceChain.h"
#include "engine/ParamsIO.h"
#include "engine/SharedState.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace gib;
namespace fsys = std::filesystem;

namespace {

constexpr double kFs = 48000.0;
constexpr double kSeconds = 20.0;
constexpr double kWarmupSeconds = 1.0;      // ignored at the start (detectors settling)
constexpr float kLevels[3] = {-6.0f, -12.0f, -20.0f};
constexpr int kNormalLevel = 1;             // index of -12 dBFS in kLevels
constexpr float kSpeechGateDb = -45.0f;
constexpr float kPauseDb = -60.0f;          // 100 ms blocks below this are pauses (hiss only)
constexpr float kNoiseDb = -62.0f;
constexpr int kBlock = 480;                 // 10 ms analysis / processing block
constexpr int kSpreadBlock = 4800;          // 100 ms

float rmsDb(double sumSq, size_t n) { return n ? (float)(10.0 * std::log10(std::max(sumSq / n, 1e-20))) : -120.0f; }

// Talking voice, peak-normalised to `peakDb`, with natural level variation, plus hiss.
std::vector<float> makeVoice(float peakDb) {
    const size_t n = (size_t)(kFs * kSeconds);
    std::vector<float> v(n);
    TestVoice tv;
    tv.prepare(kFs, -300.0f);   // voice only; hiss is added below at a fixed level

    // Per-syllable (210 ms) and per-sentence (3.6 s) gain offsets, deterministic.
    const float sentence[] = {0.0f, -4.0f, -1.5f, -6.0f, -2.5f, -0.5f};
    uint32_t seed = 0xC0FFEEu;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
    long lastSyl = -1;
    float sylDb = 0.0f, gSmooth = 1.0f;
    const float smooth = 1.0f - onePoleCoef(5.0f, kFs);
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)(i + 1) / kFs;
        const long syl = (long)(t / 0.21);
        if (syl != lastSyl) {
            lastSyl = syl;
            sylDb = -7.0f * rnd() * rnd() * 1.6f;   // mostly near the top, a few soft ones
            sylDb = std::max(sylDb, -9.0f);
        }
        const int sent = (int)(t / 3.6) % (int)(sizeof(sentence) / sizeof(sentence[0]));
        const float g = dbToLin(sentence[sent] + sylDb);
        gSmooth += (g - gSmooth) * smooth;
        v[i] = tv.next() * gSmooth;
    }
    float pk = 0.0f;
    for (float s : v) pk = std::max(pk, std::fabs(s));
    const float scale = dbToLin(peakDb) / std::max(pk, 1e-9f);
    uint32_t ns = 12345u;
    const float noise = dbToLin(kNoiseDb);
    for (float& s : v) {
        ns = ns * 1664525u + 1013904223u;
        s = s * scale + noise * (float)((int32_t)ns) * (1.0f / 2147483648.0f);
    }
    return v;
}

struct Result {
    float inDb = -120, outDb = -120, changeDb = 0;
    float avgGr = 0, maxGr = 0, avgUp = 0;
    float plrIn = 0, plrOut = 0, spreadIn = 0, spreadOut = 0;
    float noiseIn = -120, noiseOut = -120;   // background hiss in the pauses (RMS dBFS)
};

float spreadOf(std::vector<float> lv) {
    if (lv.size() < 4) return 0.0f;
    std::sort(lv.begin(), lv.end());
    const auto at = [&](double q) { return lv[(size_t)std::clamp(q * (lv.size() - 1), 0.0, (double)lv.size() - 1)]; };
    return at(0.9) - at(0.1);
}

Result measure(const VoiceParams& params, const std::vector<float>& in) {
    const size_t n = in.size();
    std::vector<float> out(n, 0.0f);
    auto tel = std::make_unique<SharedState>();
    VoiceChain chain;
    chain.setParams(params);
    chain.prepare(kFs);
    chain.setParams(params);

    // Compressor gain (signed dB) per 32-sample sub-block, from the chain's telemetry.
    std::vector<float> gr;
    gr.reserve(n / kSubBlock + 1);
    std::vector<HistoryEntry> tmp(kHistorySize / 2);
    uint64_t from = 0;
    for (size_t off = 0; off < n; off += kBlock) {
        const int frames = (int)std::min<size_t>(kBlock, n - off);
        chain.process(in.data() + off, 1, out.data() + off, 1, frames, tel.get());
        const uint32_t got = tel->history.since(from, tmp.data(), (uint32_t)tmp.size());
        for (uint32_t k = 0; k < got; ++k) gr.push_back(tmp[k].compGrDb);
    }
    const size_t lat = (size_t)std::lround(chain.latencySamples());

    Result r;
    double inSq = 0, outSq = 0, grSum = 0, upSum = 0;
    size_t cnt = 0, grCnt = 0;
    float inPk = 0, outPk = 0;
    const size_t start = (size_t)(kFs * kWarmupSeconds);
    for (size_t b = start; b + kBlock + lat <= n; b += kBlock) {
        double s = 0;
        for (int i = 0; i < kBlock; ++i) s += (double)in[b + i] * in[b + i];
        if (rmsDb(s, kBlock) < kSpeechGateDb) continue;
        inSq += s;
        cnt += kBlock;
        for (int i = 0; i < kBlock; ++i) {
            const float o = out[b + i + lat];
            outSq += (double)o * o;
            inPk = std::max(inPk, std::fabs(in[b + i]));
            outPk = std::max(outPk, std::fabs(o));
        }
        for (size_t k = b / kSubBlock; k < (b + kBlock) / kSubBlock && k < gr.size(); ++k) {
            grSum += std::min(gr[k], 0.0f);
            upSum += std::max(gr[k], 0.0f);
            r.maxGr = std::min(r.maxGr, gr[k]);
            ++grCnt;
        }
    }
    std::vector<float> lvIn, lvOut;
    double nIn = 0, nOut = 0;
    size_t nCnt = 0;
    for (size_t b = start; b + kSpreadBlock + lat <= n; b += kSpreadBlock) {
        double si = 0, so = 0;
        for (int i = 0; i < kSpreadBlock; ++i) {
            si += (double)in[b + i] * in[b + i];
            so += (double)out[b + i + lat] * out[b + i + lat];
        }
        if (rmsDb(si, kSpreadBlock) < kPauseDb) {   // hiss only: what happens to the room noise
            nIn += si;
            nOut += so;
            nCnt += kSpreadBlock;
        }
        if (rmsDb(si, kSpreadBlock) < kSpeechGateDb) continue;
        lvIn.push_back(rmsDb(si, kSpreadBlock));
        lvOut.push_back(rmsDb(so, kSpreadBlock));
    }
    r.inDb = rmsDb(inSq, cnt);
    r.outDb = rmsDb(outSq, cnt);
    r.changeDb = r.outDb - r.inDb;
    r.avgGr = grCnt ? (float)(grSum / grCnt) : 0.0f;
    r.avgUp = grCnt ? (float)(upSum / grCnt) : 0.0f;
    r.plrIn = linToDb(inPk) - r.inDb;
    r.plrOut = linToDb(outPk) - r.outDb;
    r.spreadIn = spreadOf(lvIn);
    r.spreadOut = spreadOf(lvOut);
    r.noiseIn = std::max(rmsDb(nIn, nCnt), -120.0f);
    r.noiseOut = std::max(rmsDb(nOut, nCnt), -120.0f);
    return r;
}

struct Preset {
    std::string name, category, path;
    VoiceParams params;
};

bool loadPreset(const fsys::path& file, Preset& p) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    const auto kv = parseKeyValues(text);
    p.path = file.string();
    p.name = kv.count("preset.name") ? kv.at("preset.name") : file.stem().string();
    p.category = kv.count("preset.category") ? kv.at("preset.category") : file.parent_path().filename().string();
    // Module and chain presets both start from defaults (Input is default here anyway).
    p.params = defaultVoiceParams();
    deserializeParams(text, p.params);
    p.params.denoise.enabled = 0;   // needs a learned noise profile
    return true;
}

void collect(const fsys::path& path, std::vector<Preset>& out) {
    std::vector<fsys::path> files;
    if (fsys::is_directory(path)) {
        for (auto& e : fsys::directory_iterator(path))
            if (e.path().extension() == ".ini") files.push_back(e.path());
        std::sort(files.begin(), files.end());
    } else {
        files.push_back(path);
    }
    for (auto& f : files) {
        Preset p;
        if (loadPreset(f, p)) out.push_back(std::move(p));
        else std::fprintf(stderr, "cannot read %s\n", f.string().c_str());
    }
}

std::string clip(const std::string& s, size_t w) { return s.size() <= w ? s : s.substr(0, w - 1) + "~"; }

} // namespace

int main(int argc, char** argv) {
    std::vector<Preset> presets;
    {
        Preset base;
        base.name = "(baseline: default chain, comp off)";
        base.category = "-";
        base.params = defaultVoiceParams();
        base.params.comp.enabled = 0;
        presets.push_back(base);
        base.name = "(baseline: default chain)";
        base.params.comp.enabled = 1;
        presets.push_back(base);
    }
    bool noGate = false;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--nogate") noGate = true;
        else paths.push_back(argv[i]);
    }
    if (!paths.empty()) {
        for (auto& a : paths) collect(a, presets);
    } else {
        const fsys::path root = fsys::path(GIB_SOURCE_DIR) / "presets";
        collect(root / "comp", presets);
        collect(root / "chain", presets);
    }

    if (noGate)
        for (auto& p : presets) p.params.gate.enabled = 0;

    std::vector<std::vector<float>> inputs;
    for (float lv : kLevels) inputs.push_back(makeVoice(lv));

    std::vector<std::vector<Result>> results(presets.size());
    for (size_t p = 0; p < presets.size(); ++p)
        for (auto& in : inputs) results[p].push_back(measure(presets[p].params, in));

    std::printf("Speech-only measurements, %.0f s of TestVoice at 48 kHz, peaks at -6/-12/-20 dBFS%s.\n", kSeconds,
                noGate ? ", GATE OFF in every preset" : "");
    std::printf("change = out - in speech RMS; GR/Up = compressor gain while talking; PLR = peak-to-RMS; "
                "spread = p90-p10 of 100 ms levels;\nnoise = hiss in the pauses in>out (-120 = gated).\n\n");
    std::printf("%-38s %-5s %5s | %6s %6s %6s | %5s %6s %5s | %9s | %9s | %11s\n", "preset", "cat", "peak", "in", "out",
                "change", "avgGR", "maxGR", "avgUp", "PLR in>out", "spread", "noise");
    std::printf("%s\n", std::string(142, '-').c_str());
    for (size_t p = 0; p < presets.size(); ++p) {
        for (size_t l = 0; l < inputs.size(); ++l) {
            const Result& r = results[p][l];
            std::printf("%-38s %-5s %5.0f | %6.1f %6.1f %+6.1f | %5.1f %6.1f %5.1f | %4.1f>%4.1f | %4.1f>%4.1f | %5.0f>%5.0f\n",
                        l == 0 ? clip(presets[p].name, 38).c_str() : "", l == 0 ? presets[p].category.substr(0, 5).c_str() : "",
                        kLevels[l], r.inDb, r.outDb, r.changeDb, -r.avgGr, -r.maxGr, r.avgUp, r.plrIn, r.plrOut,
                        r.spreadIn, r.spreadOut, r.noiseIn, r.noiseOut);
        }
    }

    std::printf("\nSummary (loudness change in dB at each input peak level; GR/Up/PLR at -12 dBFS)\n");
    std::printf("%-38s %-5s %7s | %6s %6s %6s | %5s %5s %5s | %9s\n", "preset", "cat", "makeup", "-6", "-12", "-20",
                "avgGR", "maxGR", "avgUp", "PLR in>out");
    std::printf("%s\n", std::string(110, '-').c_str());
    for (size_t p = 0; p < presets.size(); ++p) {
        const auto& rs = results[p];
        const Result& n = rs[kNormalLevel];
        const float mk = presets[p].params.comp.enabled ? Compressor::effectiveMakeupDb(presets[p].params.comp) : 0.0f;
        std::printf("%-38s %-5s %+7.1f | %+6.1f %+6.1f %+6.1f | %5.1f %5.1f %5.1f | %4.1f>%4.1f\n",
                    clip(presets[p].name, 38).c_str(), presets[p].category.substr(0, 5).c_str(), mk, rs[0].changeDb,
                    rs[1].changeDb, rs[2].changeDb, -n.avgGr, -n.maxGr, n.avgUp, n.plrIn, n.plrOut);
    }
    return 0;
}
