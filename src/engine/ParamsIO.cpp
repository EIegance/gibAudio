#include "engine/ParamsIO.h"
#include "dsp/Saturator.h"
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace gib {

const char* toString(ChannelMode m) {
    switch (m) {
    case ChannelMode::MonoLeft: return "Mono (Left / Input 1)";
    case ChannelMode::MonoRight: return "Mono (Right / Input 2)";
    case ChannelMode::MonoSum: return "Mono (L + R)";
    default: return "?";
    }
}

const char* toString(EqType t) {
    switch (t) {
    case EqType::Bell: return "Bell";
    case EqType::LowShelf: return "Low Shelf";
    case EqType::HighShelf: return "High Shelf";
    case EqType::LowCut: return "Low Cut";
    case EqType::HighCut: return "High Cut";
    case EqType::Notch: return "Notch";
    default: return "?";
    }
}

const char* toString(SatStyle s) { return (int)s >= 0 && (int)s < (int)SatStyle::Count ? satStyleInfo(s).name : "?"; }

namespace {

// Visits every field with a stable key. Used for both directions.
template <typename V> void visit(VoiceParams& p, V&& v) {
    v("bypass", p.bypassAll);
    v("input.mode", p.input.channelMode);
    v("input.gain", p.input.gainDb);
    v("input.invert", p.input.invertPolarity);

    v("denoise.on", p.denoise.enabled);
    v("denoise.reduction", p.denoise.reductionDb);
    v("denoise.margin", p.denoise.marginDb);
    v("denoise.attack", p.denoise.attackMs);
    v("denoise.release", p.denoise.releaseMs);
    v("denoise.quality", p.denoise.quality);
    v("denoise.learned", p.denoise.learned);
    for (int i = 0; i < kDenoiseBands; ++i) v("denoise.floor" + std::to_string(i + 1), p.denoise.floorDb[i]);

    v("gate.on", p.gate.enabled);
    v("gate.threshold", p.gate.thresholdDb);
    v("gate.hysteresis", p.gate.hysteresisDb);
    v("gate.attack", p.gate.attackMs);
    v("gate.hold", p.gate.holdMs);
    v("gate.release", p.gate.releaseMs);
    v("gate.range", p.gate.rangeDb);
    v("gate.schp.on", p.gate.sidechainHpEnabled);
    v("gate.schp.freq", p.gate.sidechainHpHz);

    v("ai.on", p.ai.enabled);
    v("ai.strength", p.ai.strength);

    v("eq.on", p.eq.enabled);
    v("eq.output", p.eq.outputDb);
    for (int i = 0; i < kEqBands; ++i) {
        const std::string k = "eq.band" + std::to_string(i + 1) + ".";
        auto& b = p.eq.bands[i];
        v(k + "on", b.enabled);
        v(k + "type", b.type);
        v(k + "freq", b.freq);
        v(k + "gain", b.gainDb);
        v(k + "q", b.q);
        v(k + "slope", b.slopeDbOct);
    }

    v("comp.on", p.comp.enabled);
    v("comp.threshold", p.comp.thresholdDb);
    v("comp.ratio", p.comp.ratio);
    v("comp.knee", p.comp.kneeDb);
    v("comp.attack", p.comp.attackMs);
    v("comp.release", p.comp.releaseMs);
    v("comp.makeup", p.comp.makeupDb);
    v("comp.automakeup", p.comp.autoMakeup);
    v("comp.mix", p.comp.mix);
    v("comp.up.on", p.comp.upEnabled);
    v("comp.up.threshold", p.comp.upThresholdDb);
    v("comp.up.ratio", p.comp.upRatio);
    v("comp.up.maxboost", p.comp.maxBoostDb);
    v("comp.up.floor", p.comp.floorDb);
    v("comp.up.belowratio", p.comp.belowRatio);
    v("comp.up.belowrange", p.comp.belowRangeDb);
    v("comp.detector", p.comp.detectorMs);

    v("color.on", p.sat.enabled);
    v("color.bands", p.sat.numBands);
    v("color.oversampling", p.sat.oversampling);
    v("color.autogain", p.sat.autoGain);
    v("color.mix", p.sat.mix);
    v("color.output", p.sat.outputDb);
    v("color.lfo.rate", p.sat.lfoRateHz);
    v("color.lfo.shape", p.sat.lfoShape);
    v("color.env.attack", p.sat.envAttackMs);
    v("color.env.release", p.sat.envReleaseMs);
    for (int i = 0; i < kSatMaxBands - 1; ++i) v("color.xover" + std::to_string(i + 1), p.sat.crossoverHz[i]);
    for (int i = 0; i < kSatMaxBands; ++i) {
        const std::string k = "color.band" + std::to_string(i + 1) + ".";
        auto& b = p.sat.bands[i];
        v(k + "on", b.enabled);
        v(k + "style", b.style);
        v(k + "drive", b.driveDb);
        v(k + "bias", b.bias);
        v(k + "mix", b.mix);
        v(k + "output", b.outputDb);
        v(k + "tone", b.tone);
        v(k + "dynamics", b.dynamics);
        v(k + "feedback", b.feedback);
        v(k + "fbfreq", b.feedbackHz);
        static const char* const target[kSatModTargets] = {"drive", "tone", "mix", "level"};
        for (int t = 0; t < kSatModTargets; ++t) {
            v(k + "lfo." + target[t], b.lfoDepth[t]);
            v(k + "env." + target[t], b.envDepth[t]);
        }
    }

    v("output.gain", p.output.gainDb);
    v("output.softclip", p.output.softClip);
}

} // namespace

std::map<std::string, std::string> parseKeyValues(const std::string& text) {
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    std::string line;
    auto trim = [](std::string s) {
        const auto a = s.find_first_not_of(" \t\r\n");
        const auto b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return kv;
}

std::string serializeParams(const VoiceParams& cp) {
    VoiceParams p = cp;
    std::string out;
    char buf[64];
    visit(p, [&](const std::string& key, auto& value) {
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>)
            std::snprintf(buf, sizeof(buf), "%.6g", value);
        else
            std::snprintf(buf, sizeof(buf), "%d", (int)value);
        out += key + " = " + buf + "\n";
    });
    return out;
}

void deserializeParams(const std::string& text, VoiceParams& p) {
    const auto kv = parseKeyValues(text);
    visit(p, [&](const std::string& key, auto& value) {
        const auto it = kv.find(key);
        if (it == kv.end()) return;
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>)
            value = std::strtof(it->second.c_str(), nullptr);
        else
            value = (int32_t)std::strtol(it->second.c_str(), nullptr, 10);
    });
    // Noise profiles from before the spectral denoiser had 10 bands with another
    // meaning: drop them (the user re-learns in 4 seconds).
    if (kv.count("denoise.floor1") && !kv.count("denoise.floor" + std::to_string(kDenoiseBands))) {
        const DenoiseParams d;
        p.denoise.learned = 0;
        for (int b = 0; b < kDenoiseBands; ++b) p.denoise.floorDb[b] = d.floorDb[b];
    }
}

} // namespace gib
