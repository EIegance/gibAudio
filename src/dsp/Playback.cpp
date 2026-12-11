#include "dsp/Playback.h"
#include "dsp/DspCommon.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <vector>

namespace gib {

namespace {
const char* const kTypeNames[] = {"peak", "lowshelf", "highshelf", "lowpass", "highpass", "bandpass", "notch", "allpass"};
const char* const kChNames[kPbMaxCh] = {"L", "R", "C", "SUB", "RL", "RR", "SL", "SR"};

bool ieq(const std::string& a, const char* b) {
    if (a.size() != std::strlen(b)) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}
bool toFloat(const std::string& s, float& out) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return false;
    out = v;
    return true;
}
std::string num(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.6g", (double)v);
    return b;
}

// RBJ shelf with the "shelf slope" parameter S instead of Q, as in Equalizer APO's
// BiQuad.cpp: alpha = sin(w0)/2 * sqrt((A + 1/A) * (1/S - 1) + 2). EAPO's "LSC 12 dB" /
// "LS 6dB" slope is in dB per octave with S = x / 12 (BiQuadFilterFactory.cpp).
BiquadCoeffs shelfS(double fs, double f, double gainDb, double S, bool high) {
    const double A = std::pow(10.0, gainDb / 40.0);
    S = std::clamp(S, 1e-4, 1.0e3);
    const double arg = (A + 1.0 / A) * (1.0 / S - 1.0) + 2.0;
    const double sinw = std::sin(2.0 * kPi * std::clamp(f, 1.0, fs * 0.4999) / fs);
    const double alpha = sinw / 2.0 * std::sqrt(std::max(arg, 1e-9));
    const double q = sinw / (2.0 * alpha);   // same alpha expressed as a Q for the existing designs
    return high ? design::highShelf(fs, f, gainDb, q) : design::lowShelf(fs, f, gainDb, q);
}

// Equalizer APO "LS"/"HS" with a Q or slope give the corner frequency; EAPO moves it to
// the RBJ centre frequency ("frequency adjustment for DCX2496", BiQuadFilter.cpp):
// centre = corner * 10^(|gain| / 80 / S) for a low shelf (divided for a high shelf),
// with S from the Q via S = 1 / ((1/Q^2 - 2) / (A + 1/A) + 1).
double shelfCentreHz(const PbBand& b, bool high) {
    const double f = b.freqHz;
    if (!b.corner) return f;
    double s;
    if (b.slopeDb > 0) s = b.slopeDb / 12.0;
    else {
        const double a = std::pow(10.0, b.gainDb / 40.0), q = b.q;
        s = 1.0 / ((1.0 / (q * q) - 2.0) / (a + 1.0 / a) + 1.0);
    }
    const double k = std::pow(10.0, std::fabs((double)b.gainDb) / 80.0 / s);
    if (!std::isfinite(k) || k <= 0.0) return f;
    return high ? f / k : f * k;
}
} // namespace

const char* pbTypeName(PbType t) { return (int)t >= 0 && t < PbType::Count ? kTypeNames[(int)t] : "peak"; }
const char* pbChannelName(int ch) { return ch >= 0 && ch < kPbMaxCh ? kChNames[ch] : "?"; }

PlaybackParams defaultPlaybackParams() { return PlaybackParams{}; }

BiquadCoeffs pbBandCoeffs(const PbBand& b, double fs) {
    const PbType t = (PbType)b.type;
    if (t == PbType::LowShelf || t == PbType::HighShelf) {
        // Equalizer APO: a slope (S = slopeDb / 12) wins over Q; freqHz may be the corner frequency.
        const bool high = t == PbType::HighShelf;
        const double f = std::clamp(shelfCentreHz(b, high), 5.0, fs * 0.49);
        if (b.slopeDb > 0) return shelfS(fs, f, b.gainDb, b.slopeDb / 12.0, high);
        const double q = std::max(0.05, (double)b.q);
        return high ? design::highShelf(fs, f, b.gainDb, q) : design::lowShelf(fs, f, b.gainDb, q);
    }
    const double f = std::clamp((double)b.freqHz, 5.0, fs * 0.49);
    double q = std::max(0.05, (double)b.q);
    if (b.bwOct > 0) {   // EAPO BiQuad.cpp: alpha = sin(w0) * sinh(ln2/2 * BW * w0 / sin(w0)), i.e. Q = sin(w0) / (2 alpha)
        const double w0 = 2.0 * kPi * f / fs;
        q = 1.0 / (2.0 * std::sinh(std::log(2.0) / 2.0 * b.bwOct * w0 / std::sin(w0)));
    }
    switch (t) {
    case PbType::LowPass: return design::lowpass(fs, f, q);
    case PbType::HighPass: return design::highpass(fs, f, q);
    case PbType::BandPass: {   // constant 0 dB peak gain
        const double w0 = 2.0 * kPi * f / fs, alpha = std::sin(w0) / (2.0 * q), c = std::cos(w0);
        const double a0 = 1.0 + alpha;
        return {alpha / a0, 0.0, -alpha / a0, -2.0 * c / a0, (1.0 - alpha) / a0};
    }
    case PbType::Notch: return design::notch(fs, f, q);
    case PbType::AllPass: return design::allpass(fs, f, q);
    default: return design::bell(fs, f, b.gainDb, q);
    }
}

// ---------------------------------------------------------------- text form

std::string formatBand(const PbBand& b) {
    const PbType t = (PbType)std::clamp(b.type, 0, (int)PbType::Count - 1);
    std::string s = b.on ? "on " : "off ";
    s += pbTypeName(t);
    s += " " + num(b.freqHz) + " Hz";
    const bool hasGain = t == PbType::Peak || t == PbType::LowShelf || t == PbType::HighShelf;
    if (hasGain) s += " " + num(b.gainDb) + " dB";
    const bool shelf = t == PbType::LowShelf || t == PbType::HighShelf;
    if (shelf && b.slopeDb > 0) s += " slope " + num(b.slopeDb);
    else if (!shelf && b.bwOct > 0) s += " BW " + num(b.bwOct);
    else s += " Q " + num(b.q);
    if (shelf && b.corner) s += " corner";
    s += " ch ";
    if (!b.channelMask) s += "all";
    else {
        bool first = true;
        for (int c = 0; c < kPbMaxCh; ++c)
            if (b.channelMask & (1 << c)) {
                if (!first) s += "+";
                s += kChNames[c];
                first = false;
            }
    }
    return s;
}

bool parseBand(const std::string& line, PbBand& b) {
    std::istringstream in(line);
    std::vector<std::string> tok;
    for (std::string t; in >> t;) tok.push_back(t);
    PbBand r;
    r.on = 1;
    bool haveFreq = false;
    for (size_t i = 0; i < tok.size(); ++i) {
        const std::string& t = tok[i];
        const std::string next = i + 1 < tok.size() ? tok[i + 1] : std::string();
        float v = 0;
        if (ieq(t, "on")) r.on = 1;
        else if (ieq(t, "off")) r.on = 0;
        else if (ieq(t, "q")) {
            if (!toFloat(next, v) || v <= 0) return false;
            r.q = v, ++i;
        } else if (ieq(t, "slope")) {
            if (!toFloat(next, v) || v < 0) return false;
            r.slopeDb = v, ++i;
        } else if (ieq(t, "bw")) {
            if (!toFloat(next, v) || v < 0) return false;
            r.bwOct = v, ++i;
        } else if (ieq(t, "corner")) {
            r.corner = 1;
        } else if (ieq(t, "ch")) {
            r.channelMask = 0;
            if (!ieq(next, "all")) {
                std::string part;
                std::istringstream cs(next);
                while (std::getline(cs, part, '+')) {
                    int found = -1;
                    for (int c = 0; c < kPbMaxCh; ++c)
                        if (ieq(part, kChNames[c])) found = c;
                    if (found < 0) return false;
                    r.channelMask |= 1 << found;
                }
            }
            ++i;
        } else if (toFloat(t, v)) {
            if (ieq(next, "hz")) r.freqHz = v, haveFreq = true, ++i;
            else if (ieq(next, "db")) r.gainDb = v, ++i;
            else return false;
        } else {
            int found = -1;
            for (int k = 0; k < (int)PbType::Count; ++k)
                if (ieq(t, kTypeNames[k])) found = k;
            if (found < 0) return false;
            r.type = found;
        }
    }
    if (!haveFreq || r.freqHz <= 0) return false;
    b = r;
    return true;
}

std::string serializePlayback(const PlaybackParams& p, int sections) {
    std::string s;
    auto kv = [&](const std::string& k, const std::string& v) { s += k + " = " + v + "\n"; };
    if (sections & kPbModeLayer) {
        kv("pbm.on", std::to_string(p.mode.enabled));
        kv("pbm.gain", num(p.mode.gainDb));
        kv("pbm.bands", std::to_string(p.mode.numBands));
        for (int i = 0; i < p.mode.numBands && i < kPbModeBands; ++i) kv("pbm.band" + std::to_string(i + 1), formatBand(p.mode.bands[i]));
        const EnhanceParams& e = p.mode.enhance;
        kv("pbm.enh.on", std::to_string(e.enabled));
        kv("pbm.enh.speakers", num(e.spkAmount));
        kv("pbm.enh.angle", num(e.spkAngleDeg));
        kv("pbm.enh.room", num(e.spkRoom));
        kv("pbm.enh.detail", num(e.detailAmount));
        kv("pbm.enh.focus", num(e.detailFocusHz));
        kv("pbm.enh.thump", num(e.detailThump));
        kv("pbm.enh.blast", num(e.blastTaming));
        kv("pbm.enh.level", num(e.levelAmount));
        kv("pbm.enh.width", num(e.width));
    }
    if (!(sections & kPbBase)) return s;
    kv("pb.on", std::to_string(p.enabled));
    kv("pb.preamp", num(p.preampDb));
    for (int c = 0; c < kPbMaxCh; ++c)
        if (p.channelGainDb[c] != 0.0f || c < 2) kv(std::string("pb.trim.") + kChNames[c], num(p.channelGainDb[c]));
    kv("pb.swap", std::to_string(p.swapLR));
    kv("pb.mono", std::to_string(p.mono));
    kv("pb.balance", num(p.balance));
    kv("pb.guard", std::to_string(p.clipGuard));
    kv("pb.ceiling", num(p.ceilingDb));
    kv("pb.bands", std::to_string(p.numBands));
    for (int i = 0; i < p.numBands && i < kPbBands; ++i) kv("pb.band" + std::to_string(i + 1), formatBand(p.bands[i]));
    return s;
}

bool deserializePlayback(const std::string& text, PlaybackParams& p, std::string* error) {
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[' || eq == std::string::npos) continue;
        auto trim = [](std::string x) {
            const auto a = x.find_first_not_of(" \t"), b = x.find_last_not_of(" \t");
            return a == std::string::npos ? std::string() : x.substr(a, b - a + 1);
        };
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    auto fail = [&](const std::string& what) {
        if (error) *error = what;
        return false;
    };
    auto getF = [&](const char* k, float& v, float lo, float hi) {
        const auto it = kv.find(k);
        if (it == kv.end()) return true;
        float x;
        if (!toFloat(it->second, x)) return false;
        v = std::clamp(x, lo, hi);
        return true;
    };
    auto getI = [&](const char* k, int32_t& v) {
        const auto it = kv.find(k);
        if (it == kv.end()) return true;
        float x;
        if (!toFloat(it->second, x)) return false;
        v = (int32_t)x != 0;
        return true;
    };
    if (!getI("pb.on", p.enabled) || !getF("pb.preamp", p.preampDb, -60, 30) || !getI("pb.swap", p.swapLR) || !getI("pb.mono", p.mono) ||
        !getF("pb.balance", p.balance, -1, 1) || !getI("pb.guard", p.clipGuard) || !getF("pb.ceiling", p.ceilingDb, -24, 0))
        return fail("bad pb.* value");
    for (int c = 0; c < kPbMaxCh; ++c) {
        const std::string k = std::string("pb.trim.") + kChNames[c];
        if (!getF(k.c_str(), p.channelGainDb[c], -60, 30)) return fail("bad " + k);
    }
    // a band list: <prefix>bands = N and <prefix>band1.. (either may be missing)
    auto bandList = [&](const std::string& prefix, PbBand* bands, int32_t& count, int cap) {
        int maxBand = 0;
        for (int i = 1; i <= cap; ++i)
            if (kv.count(prefix + "band" + std::to_string(i))) maxBand = i;
        const bool hasCount = kv.count(prefix + "bands") != 0;
        if (!maxBand && !hasCount) return true;
        int n = maxBand;
        if (hasCount) {
            float x;
            if (!toFloat(kv[prefix + "bands"], x)) return fail("bad " + prefix + "bands");
            n = std::clamp((int)x, maxBand, cap);
        }
        count = n;
        for (int i = 0; i < cap; ++i) bands[i] = PbBand{};
        for (int i = 1; i <= maxBand; ++i) {
            const auto it = kv.find(prefix + "band" + std::to_string(i));
            if (it == kv.end()) continue;
            if (!parseBand(it->second, bands[i - 1])) return fail("bad " + prefix + "band" + std::to_string(i) + ": " + it->second);
        }
        return true;
    };
    if (!bandList("pb.", p.bands, p.numBands, kPbBands)) return false;
    if (!getI("pbm.on", p.mode.enabled) || !getF("pbm.gain", p.mode.gainDb, -30, 30)) return fail("bad pbm.* value");
    EnhanceParams& e = p.mode.enhance;
    if (!getI("pbm.enh.on", e.enabled) || !getF("pbm.enh.speakers", e.spkAmount, 0, 1) || !getF("pbm.enh.angle", e.spkAngleDeg, 10, 80) ||
        !getF("pbm.enh.room", e.spkRoom, 0, 1) || !getF("pbm.enh.detail", e.detailAmount, 0, 1) || !getF("pbm.enh.focus", e.detailFocusHz, 1000, 8000) ||
        !getF("pbm.enh.thump", e.detailThump, 0, 1) || !getF("pbm.enh.blast", e.blastTaming, 0, 1) || !getF("pbm.enh.level", e.levelAmount, 0, 1) ||
        !getF("pbm.enh.width", e.width, 0, 2))
        return fail("bad pbm.enh.* value");
    return bandList("pbm.", p.mode.bands, p.mode.numBands, kPbModeBands);
}

// ---------------------------------------------------------------- processing

void PlaybackChain::prepare(double fs, int channels) {
    fs_ = fs;
    ch_ = std::clamp(channels, 1, kPbMaxCh);
    enh_.prepare(fs, ch_);
    setParams(p_);
    reset();
}

void PlaybackChain::reset() {
    for (auto& row : bq_)
        for (auto& b : row) b.reset();
    guardGain_ = 1.0f;
    enh_.reset();
}

void PlaybackChain::setParams(const PlaybackParams& p) {
    p_ = p;
    // Active bands: the base first, then the mode layer. Base slots don't move when the
    // mode switches, so the base keeps its filter state (no click).
    numActive_ = 0;
    auto add = [&](const PbBand* bands, int n, int cap) {
        for (int i = 0; i < std::min(n, cap); ++i) {
            const PbBand& b = bands[i];
            if (!b.on) continue;
            const BiquadCoeffs c = pbBandCoeffs(b, fs_);
            bandMask_[numActive_] = b.channelMask;
            for (int ch = 0; ch < kPbMaxCh; ++ch) bq_[numActive_][ch].c = c;
            ++numActive_;
        }
    };
    add(p.bands, p.numBands, kPbBands);
    if (p.mode.enabled) add(p.mode.bands, p.mode.numBands, kPbModeBands);
    enh_.setGuard(p.clipGuard != 0);
    enh_.setParams(p.mode.enabled ? p.mode.enhance : EnhanceParams{});
    const float modeGain = p.mode.enabled ? p.mode.gainDb : 0.0f;
    for (int c = 0; c < kPbMaxCh; ++c) gain_[c] = dbToLin(p.preampDb + modeGain + p.channelGainDb[c]);
    ceiling_ = dbToLin(std::min(0.0f, p.ceilingDb));
    guardRel_ = (float)std::exp(-1.0 / (0.120 * fs_));   // 120 ms recovery
}

float PlaybackChain::responseDb(const PlaybackParams& p, double fs, double f, int channel, int sections) {
    double db = 0.0;
    auto bands = [&](const PbBand* list, int n, int cap) {
        for (int i = 0; i < std::min(n, cap); ++i) {
            const PbBand& b = list[i];
            if (!b.on || (b.channelMask && channel >= 0 && !(b.channelMask & (1 << channel)))) continue;
            db += design::magnitudeDb(pbBandCoeffs(b, fs), fs, f);
        }
    };
    if (sections & kPbBase) {
        db += p.preampDb + (channel >= 0 && channel < kPbMaxCh ? p.channelGainDb[channel] : 0.0f);
        bands(p.bands, p.numBands, kPbBands);
    }
    if ((sections & kPbModeLayer) && p.mode.enabled) {
        db += p.mode.gainDb;
        bands(p.mode.bands, p.mode.numBands, kPbModeBands);
    }
    return (float)db;
}

void PlaybackChain::process(float* x, int frames) {
    const int C = ch_;
    for (int c = 0; c < C; ++c) {
        float m = 0.0f;
        for (int i = 0; i < frames; ++i) m = std::max(m, std::fabs(x[i * C + c]));
        peakIn_[c] = linToDb(m);
    }
    guardMinDb_ = 0.0f;
    if (!p_.enabled) {
        for (int c = 0; c < C; ++c) peakOut_[c] = peakIn_[c];
        return;
    }

    // ---- channel ops (front L/R)
    if (C >= 2 && (p_.swapLR || p_.mono || p_.balance != 0.0f)) {
        const float gl = p_.balance > 0.0f ? 1.0f - p_.balance : 1.0f;
        const float gr = p_.balance < 0.0f ? 1.0f + p_.balance : 1.0f;
        for (int i = 0; i < frames; ++i) {
            float l = x[i * C], r = x[i * C + 1];
            if (p_.swapLR) std::swap(l, r);
            if (p_.mono) l = r = 0.5f * (l + r);
            x[i * C] = l * gl;
            x[i * C + 1] = r * gr;
        }
    }

    // ---- gains + EQ, channel by channel
    for (int c = 0; c < C; ++c) {
        const float g = gain_[c];
        if (g != 1.0f)
            for (int i = 0; i < frames; ++i) x[i * C + c] *= g;
        for (int k = 0; k < numActive_; ++k) {
            const int mask = bandMask_[k];
            if (mask && !(mask & (1 << c))) continue;
            Biquad& b = bq_[k][c];
            for (int i = 0; i < frames; ++i) x[i * C + c] = (float)b.process(x[i * C + c]);
        }
    }

    // ---- the mode's enhancements (no-op while off)
    enh_.process(x, frames);

    // ---- clip guard: linked peak limiter, instant attack, only above the ceiling
    if (p_.clipGuard) {
        float minG = 1.0f;
        for (int i = 0; i < frames; ++i) {
            float m = 0.0f;
            for (int c = 0; c < C; ++c) m = std::max(m, std::fabs(x[i * C + c]));
            const float need = m * guardGain_ > ceiling_ ? ceiling_ / m : 1.0f;
            guardGain_ = need < guardGain_ ? need : 1.0f - (1.0f - guardGain_) * guardRel_;
            if (m * guardGain_ > ceiling_) guardGain_ = ceiling_ / m;
            if (guardGain_ < 1.0f)
                for (int c = 0; c < C; ++c) x[i * C + c] *= guardGain_;
            minG = std::min(minG, guardGain_);
        }
        guardMinDb_ = linToDb(minG);
    }

    for (int c = 0; c < C; ++c) {
        float m = 0.0f;
        for (int i = 0; i < frames; ++i) m = std::max(m, std::fabs(x[i * C + c]));
        peakOut_[c] = linToDb(m);
    }
}

} // namespace gib
