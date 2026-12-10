#include "dsp/EqImport.h"
#include "dsp/DspCommon.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>

namespace gib {

namespace {

constexpr int kIncludeDepthLimit = 16;
constexpr int kNoChannels = -1;   // channel selection that matched nothing

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}
std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}
std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%g", v);
    return b;
}
std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    return lines;
}
std::string stripBom(const std::string& s) { return s.rfind("\xEF\xBB\xBF", 0) == 0 ? s.substr(3) : s; }

// Equalizer APO channel names (helpers/ChannelHelper.cpp) -> our channel index (WAVEFORMATEXTENSIBLE
// order L R C LFE RL RR SL SR). Numbers are 1-based channel numbers. -1 = not representable.
int channelIndex(const std::string& w) {
    if (w.empty()) return -1;
    if (std::isdigit((unsigned char)w[0])) {
        const long n = std::strtol(w.c_str(), nullptr, 10);
        return n >= 1 && n <= kPbMaxCh ? (int)n - 1 : -1;
    }
    static const char* const names[] = {"L", "R", "C", "LFE", "RL", "RR", "SL", "SR"};
    for (int i = 0; i < kPbMaxCh; ++i)
        if (w == names[i]) return i;
    if (w == "SUB") return 3;   // old EAPO name, also used by Peace
    return -1;
}

int swapLRBits(int mask) {
    if (mask <= 0) return mask;
    const int l = mask & 1, r = (mask >> 1) & 1;
    return (mask & ~3) | (l << 1) | r;
}

// ---------------------------------------------------------------- accumulated import state

enum class Route { Identity, Swap, Mono };

struct GraphicEq {
    std::vector<std::pair<double, double>> nodes;
    int mask = 0;
};

struct Builder {
    std::vector<std::string>* warn = nullptr;
    int mask = 0;                    // current Channel: selection (0 = all, kNoChannels = none)
    double preamp = 0.0;
    double trims[kPbMaxCh] = {};
    std::vector<PbBand> bands;
    std::vector<GraphicEq> geqs;
    Route route = Route::Identity;
    bool any = false;                // anything recognised at all
    int filterLines = 0;

    void w(const std::string& s) { warn->push_back(s); }

    bool processedSoFar() const {
        if (!bands.empty() || !geqs.empty()) return true;
        for (double t : trims)
            if (t != 0.0) return true;
        return false;
    }
    bool symmetricLR() const {
        auto sym = [](int m) { return m == 0 || ((m & 1) != 0) == ((m & 2) != 0); };
        for (const auto& b : bands)
            if (b.on && !sym(b.channelMask)) return false;
        for (const auto& g : geqs)
            if (!sym(g.mask)) return false;
        return trims[0] == trims[1];
    }

    void addPreamp(double db) {
        any = true;
        if (mask == kNoChannels) return;
        if (mask == 0) preamp += db;
        else
            for (int c = 0; c < kPbMaxCh; ++c)
                if (mask & (1 << c)) trims[c] += db;
    }
    void addBand(PbBand b) {
        any = true;
        if (mask == kNoChannels) {
            w("A filter under a Channel: line that selects no supported channel was skipped.");
            return;
        }
        b.channelMask = mask;
        bands.push_back(b);
    }
    void addGraphicEq(std::vector<std::pair<double, double>> nodes) {
        any = true;
        if (mask == kNoChannels) return;
        std::sort(nodes.begin(), nodes.end());
        geqs.push_back({std::move(nodes), mask});
    }

    // Copy: as a 2x2 matrix on L/R: out = D * P * in, P in {identity, swap, mono}.
    void applyCopy(const std::string& params, const std::string& lineForMsg) {
        any = true;
        double row[2][2] = {{1, 0}, {0, 1}};
        std::istringstream in(params);
        bool ok = true;
        for (std::string a; in >> a;) {   // EAPO splits on ' '
            const auto eq = a.find('=');
            if (eq == std::string::npos || a.find('=', eq + 1) != std::string::npos) continue;   // EAPO ignores these
            const std::string target = a.substr(0, eq), source = a.substr(eq + 1);
            if (target.empty() || source.empty()) continue;
            const int t = channelIndex(target);
            double r[2] = {0, 0};
            std::istringstream ss(source);
            for (std::string summand; std::getline(ss, summand, '+');) {
                std::string factor, ch;
                const auto star = summand.find('*');
                if (star != std::string::npos) factor = summand.substr(0, star), ch = summand.substr(star + 1);
                else if (summand == "0" || summand.find('.') != std::string::npos) factor = summand;
                else ch = summand;
                double f = 1.0;
                if (!factor.empty()) {
                    f = std::strtod(factor.c_str(), nullptr);
                    if (factor.size() > 2 && lower(factor.substr(factor.size() - 2)) == "db") f = std::pow(10.0, f / 20.0);
                }
                const int c = ch.empty() ? -2 : channelIndex(ch);
                if (c == 0 || c == 1) r[c] += f;
                else if (c == -2 && f == 0.0) {   // "L=0": silence
                } else ok = false;
            }
            if (t == 0 || t == 1) row[t][0] = r[0], row[t][1] = r[1];
            else ok = false;
        }
        if (!ok) {
            w("Copy: " + trim(lineForMsg) + " routes channels other than L and R (or virtual/constant channels); ignored.");
            return;
        }
        Route p;
        double d[2];
        const double a = row[0][0], b = row[0][1], c = row[1][0], e = row[1][1];
        if (b == 0 && c == 0) p = Route::Identity, d[0] = a, d[1] = e;
        else if (a == 0 && e == 0) p = Route::Swap, d[0] = b, d[1] = c;
        else if (std::fabs(a - b) <= 1e-6 * std::fabs(a) && std::fabs(c - e) <= 1e-6 * std::fabs(c)) p = Route::Mono, d[0] = 2 * a, d[1] = 2 * c;
        else {
            w("Copy: " + trim(lineForMsg) + " is not a plain swap / mono / level change of L and R; ignored.");
            return;
        }
        if (!(d[0] > 0) || !(d[1] > 0)) {
            w("Copy: " + trim(lineForMsg) + " mutes or inverts a channel, which is not supported; ignored.");
            return;
        }
        // Move the swap / mono in front of everything imported so far (our chain does channel ops first).
        if (p == Route::Swap && processedSoFar()) {
            for (auto& bd : bands) bd.channelMask = swapLRBits(bd.channelMask);
            for (auto& g : geqs) g.mask = swapLRBits(g.mask);
            std::swap(trims[0], trims[1]);
        }
        if (p == Route::Mono && processedSoFar() && !symmetricLR())
            w("Copy: " + trim(lineForMsg) + " mixes L and R after channel-specific EQ; GibAudio mixes to mono before the EQ, "
              "so the result differs from Equalizer APO.");
        if (p == Route::Swap) route = route == Route::Identity ? Route::Swap : route == Route::Swap ? Route::Identity : Route::Mono;
        else if (p == Route::Mono) route = Route::Mono;
        for (int k = 0; k < 2; ++k)
            if (d[k] != 1.0) trims[k] += 20.0 * std::log10(d[k]);
    }

    void finish(PlaybackParams& p) {
        p = defaultPlaybackParams();
        std::vector<PbBand> list = bands;
        const int total = (int)list.size();
        if (total > kPbBands) {
            const auto offCount = std::count_if(list.begin(), list.end(), [](const PbBand& b) { return !b.on; });
            if (offCount) {
                list.erase(std::remove_if(list.begin(), list.end(), [](const PbBand& b) { return !b.on; }), list.end());
                w(std::to_string(offCount) + " disabled (OFF) filter(s) dropped to fit " + std::to_string(kPbBands) + " bands.");
            }
            if ((int)list.size() > kPbBands) {
                w(std::to_string(list.size()) + " active filters, but GibAudio has " + std::to_string(kPbBands) + " bands: the last " +
                  std::to_string(list.size() - kPbBands) + " were dropped.");
                list.resize(kPbBands);
            }
        }
        // GraphicEQ curves get the bands that are left.
        for (size_t i = 0; i < geqs.size(); ++i) {
            const int left = kPbBands - (int)list.size();
            const int share = left / (int)(geqs.size() - i);
            if (share <= 0) {
                w("GraphicEQ skipped: no bands left.");
                continue;
            }
            const GraphicEqFit fit = fitGraphicEq(geqs[i].nodes, share);
            for (PbBand b : fit.bands) {
                b.channelMask = geqs[i].mask;
                list.push_back(b);
            }
            if (geqs[i].mask == 0) preamp += fit.offsetDb;
            else
                for (int c = 0; c < kPbMaxCh; ++c)
                    if (geqs[i].mask & (1 << c)) trims[c] += fit.offsetDb;
            if (fit.bands.empty() && std::fabs(fit.offsetDb) < 0.005f && fit.maxErrDb < 0.005) continue;   // flat curve: nothing to say
            char b[200];
            std::snprintf(b, sizeof(b), "GraphicEQ (%d points) approximated with %d peak band(s) and %+.2f dB gain; max deviation %.2f dB (20 Hz - 20 kHz).",
                          (int)geqs[i].nodes.size(), (int)fit.bands.size(), fit.offsetDb, fit.maxErrDb);
            w(b);
        }
        p.preampDb = (float)preamp;
        for (int c = 0; c < kPbMaxCh; ++c) p.channelGainDb[c] = (float)trims[c];
        p.swapLR = route == Route::Swap;
        p.mono = route == Route::Mono;
        p.numBands = (int)list.size();
        for (int i = 0; i < p.numBands; ++i) p.bands[i] = list[i];
        // Merge repeated warnings (e.g. many Eval: lines).
        std::vector<std::string> merged;
        std::vector<int> count;
        for (const auto& s : *warn) {
            const auto it = std::find(merged.begin(), merged.end(), s);
            if (it == merged.end()) merged.push_back(s), count.push_back(1);
            else ++count[it - merged.begin()];
        }
        for (size_t i = 0; i < merged.size(); ++i)
            if (count[i] > 1) merged[i] += " (" + std::to_string(count[i]) + " times)";
        *warn = std::move(merged);
    }
};

// ---------------------------------------------------------------- Equalizer APO

// BiQuadFilterFactory::getFreq: a "x.yyy" value of 5+ chars without exponent is a REW thousands separator.
double eapoFreq(std::string s) {
    s = replaceAll(s, "\x01", "");   // non-breaking spaces (thousands separator in some locales)
    double v;
    if (std::sscanf(s.c_str(), "%lf", &v) != 1) return -1.0;
    if (s.size() >= 5 && s.find_first_of("eE") == std::string::npos && s[s.size() - 4] == '.') v *= 1000.0;
    return v;
}

void eapoFilter(Builder& bld, const std::string& key, std::string params) {
    // Mirrors BiQuadFilterFactory::createFilter.
    static const std::regex reType(R"(^\s*(ON|OFF)\s+([A-Za-z]+))");
    static const std::regex reFreq("\\s+Fc\\s*([-+0-9.eE\x01]+)\\s*H\\s*z");
    static const std::regex reGain(R"(\s+Gain\s*([-+0-9.eE]+)\s*dB)");
    static const std::regex reQ(R"(\s+Q\s*([-+0-9.eE]+))");
    static const std::regex reBW(R"(\s+BW\s+Oct\s*([-+0-9.eE]+))");
    static const std::regex reSlope(R"(^\s*([-+0-9.eE]+)\s*dB)");
    const std::string line = key + ":" + params;
    params = replaceAll(params, ",", ".");
    params = replaceAll(params, "\xC2\xA0", "\x01");
    std::smatch m;
    if (!std::regex_search(params, m, reType)) {
        if (params.find("None") == std::string::npos) bld.w("Unrecognised filter line skipped: " + trim(line));
        return;
    }
    const bool on = m.str(1) == "ON";
    const std::string ts = m.str(2);
    const std::string rest = m.suffix().str();
    if (ts == "None") return;
    ++bld.filterLines;
    if (ts == "IIR") {
        bld.w("IIR filter (raw coefficients) not supported; skipped: " + trim(line));
        bld.any = true;
        return;
    }
    static const std::map<std::string, PbType> types = {
        {"PK", PbType::Peak},      {"PEQ", PbType::Peak},     {"Modal", PbType::Peak},     {"LP", PbType::LowPass},
        {"HP", PbType::HighPass},  {"LPQ", PbType::LowPass},  {"HPQ", PbType::HighPass},   {"BP", PbType::BandPass},
        {"LS", PbType::LowShelf},  {"HS", PbType::HighShelf}, {"LSC", PbType::LowShelf},   {"HSC", PbType::HighShelf},
        {"NO", PbType::Notch},     {"AP", PbType::AllPass}};
    const auto it = types.find(ts);
    if (it == types.end()) {
        bld.w("Unknown filter type '" + ts + "' skipped: " + trim(line));
        return;
    }
    const PbType type = it->second;
    if (ts == "Modal") bld.w("Modal filter imported as a peak filter with its Q (as Equalizer APO does; T60 is ignored): " + trim(line));
    const bool shelf = type == PbType::LowShelf || type == PbType::HighShelf;
    const bool gainless = type == PbType::LowPass || type == PbType::HighPass || type == PbType::Notch || type == PbType::AllPass;

    if (!std::regex_search(rest, m, reFreq)) {
        bld.w("Filter without a frequency skipped (Equalizer APO skips it too): " + trim(line));
        return;
    }
    const double freq = eapoFreq(m.str(1));
    double gain = 0;
    if (std::regex_search(rest, m, reGain)) {
        if (!gainless) gain = std::strtod(m.str(1).c_str(), nullptr);
    } else if (type == PbType::Peak || shelf) {
        bld.w("Filter without a gain skipped (Equalizer APO skips it too): " + trim(line));
        return;
    }
    double v = 0;
    bool isBwOrS = false, isCorner = false;
    if (std::regex_search(rest, m, reQ)) v = std::strtod(m.str(1).c_str(), nullptr);
    if (std::regex_search(rest, m, reBW) && !shelf) v = std::strtod(m.str(1).c_str(), nullptr), isBwOrS = true;
    if (std::regex_search(rest, m, reSlope) && shelf) v = std::strtod(m.str(1).c_str(), nullptr), isBwOrS = true;
    double slopeDb = 0;
    if (v == 0) {
        if (type == PbType::Peak || type == PbType::AllPass) {
            bld.w("Filter without Q or bandwidth skipped (Equalizer APO skips it too): " + trim(line));
            return;
        }
        if (type == PbType::LowPass || type == PbType::HighPass || type == PbType::BandPass) v = 0.70710678118654752, isBwOrS = false;
        else if (shelf) slopeDb = 0.9 * 12.0, isBwOrS = true;   // EAPO default S = 0.9, centre frequency
        else if (type == PbType::Notch) v = 30.0, isBwOrS = false;
    } else if (shelf) {
        if (isBwOrS) slopeDb = v;   // S = v / 12
        if (ts.back() != 'C') isCorner = true;
    }
    if (!(freq > 0) || !std::isfinite(freq) || v < 0 || slopeDb < 0 || !std::isfinite(gain)) {
        bld.w("Filter with an invalid value skipped: " + trim(line));
        return;
    }
    PbBand b;
    b.on = on;
    b.type = (int32_t)type;
    b.freqHz = (float)freq;
    b.gainDb = (float)gain;
    if (shelf) {
        if (isBwOrS) b.slopeDb = (float)slopeDb;
        else b.q = (float)v;
        b.corner = isCorner;
    } else if (isBwOrS) b.bwOct = (float)v;
    else b.q = (float)v;
    bld.addBand(b);
}

void eapoChannel(Builder& bld, const std::string& params) {
    // ChannelFilterFactory: words split on ' ', upper-cased; ALL selects every channel.
    std::istringstream in(upper(params));
    int mask = 0;
    bool all = false, any = false;
    std::vector<std::string> bad;
    for (std::string wd; std::getline(in, wd, ' ');) {
        if (wd.empty()) continue;
        any = true;
        if (wd == "ALL") all = true;
        else {
            const int c = channelIndex(wd);
            if (c >= 0) mask |= 1 << c;
            else bad.push_back(wd);
        }
    }
    for (const auto& b : bad) bld.w("Channel '" + b + "' is not supported (GibAudio has L R C LFE RL RR SL SR); ignored.");
    bld.mask = all ? 0 : mask ? mask : kNoChannels;
    if (!any) bld.mask = kNoChannels;
    bld.any = true;
}

void eapoGraphicEq(Builder& bld, std::string params) {
    if (params.find('.') == std::string::npos) params = replaceAll(params, ",", ".");
    static const std::regex reNum("[-+0-9.eE]+");
    std::vector<double> nums;
    for (auto it = std::sregex_iterator(params.begin(), params.end(), reNum); it != std::sregex_iterator(); ++it)
        nums.push_back(std::strtod(it->str().c_str(), nullptr));
    std::vector<std::pair<double, double>> nodes;
    for (size_t i = 0; i + 1 < nums.size(); i += 2) nodes.push_back({nums[i], nums[i + 1]});
    if (nodes.empty()) {
        bld.w("Empty GraphicEQ ignored.");
        return;
    }
    bld.addGraphicEq(std::move(nodes));
}

bool readFileBytes(const std::filesystem::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    // UTF-16 LE (with BOM) -> UTF-8 (BMP only is enough for config files).
    if (out.size() >= 2 && (unsigned char)out[0] == 0xFF && (unsigned char)out[1] == 0xFE) {
        std::string u;
        for (size_t i = 2; i + 1 < out.size(); i += 2) {
            const unsigned c = (unsigned char)out[i] | ((unsigned char)out[i + 1] << 8);
            if (c < 0x80) u += (char)c;
            else if (c < 0x800) u += (char)(0xC0 | (c >> 6)), u += (char)(0x80 | (c & 0x3F));
            else u += (char)(0xE0 | (c >> 12)), u += (char)(0x80 | ((c >> 6) & 0x3F)), u += (char)(0x80 | (c & 0x3F));
        }
        out = u;
    }
    out = stripBom(out);
    return true;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

void eapoText(Builder& bld, const std::string& text, const std::filesystem::path& file, int depth) {
    const int savedMask = bld.mask;   // FilterEngine::loadConfigFile restores the outer selection after an Include
    for (const std::string& line : splitLines(text)) {
        const auto pos = line.find(':');
        if (pos == std::string::npos) continue;
        const std::string key = trim(line.substr(0, pos));
        const std::string value = line.substr(pos + 1);
        if (key.empty() || key[0] == '#') continue;
        if (key == "Device") {
            // Accept "all"; anything else is a device filter GibAudio doesn't have (it EQs the device it is installed on).
            std::string pat = trim(value) + ";";
            bool all = false;
            std::istringstream in(pat);
            for (std::string part; std::getline(in, part, ';');)
                if (lower(trim(part)) == "all") all = true;
            if (!all) bld.w("Device: " + trim(value) + " ignored; the settings are imported for this device.");
            bld.any = true;
        } else if (key == "Include") {
            bld.any = true;
            std::string v = value;
            while (!v.empty() && std::isspace((unsigned char)v[0])) v.erase(0, 1);
            v = trim(v);
            if (file.empty()) {
                bld.w("Include: " + v + " not followed (no file path; import the config file instead).");
                continue;
            }
            if (depth >= kIncludeDepthLimit) {
                bld.w("Include: " + v + " skipped (include depth limit reached).");
                continue;
            }
            std::filesystem::path inc(std::u8string(v.begin(), v.end()));
            if (inc.is_relative()) inc = file.parent_path() / inc;
            std::string sub;
            if (!readFileBytes(inc, sub)) {
                bld.w("Include: " + v + " could not be read (" + pathToUtf8(inc) + ").");
                continue;
            }
            eapoText(bld, sub, inc, depth + 1);
        } else if (key == "Channel") eapoChannel(bld, value);
        else if (key == "Preamp") {
            double db;
            const std::string v = replaceAll(value, ",", ".");
            if (std::sscanf(v.c_str(), " %lf", &db) == 1 && std::isfinite(db)) bld.addPreamp(db);
            else bld.w("Unreadable Preamp: line skipped: " + trim(line));
        } else if (key == "Copy") bld.applyCopy(value, value);
        else if (key == "GraphicEQ") eapoGraphicEq(bld, value);
        else if (key.rfind("Filter", 0) == 0) {
            bld.any = true;
            eapoFilter(bld, key, value);
        }
        else if (key == "Delay" || key == "Convolution" || key == "VSTPlugin" || key == "LoudnessCorrection" || key == "Stage" || key == "If" ||
                 key == "ElseIf" || key == "Else" || key == "EndIf" || key == "Eval") {
            bld.w(key + ": is not supported by GibAudio; ignored.");
            bld.any = true;
        }
        // Anything else is not an Equalizer APO command (EAPO ignores it too), e.g. comments containing ':'.
    }
    bld.mask = savedMask;
}

bool eapoImport(const std::string& text, EqImportResult& out, std::string* error, const std::filesystem::path& file) {
    EqImportResult r;
    Builder bld;
    bld.warn = &r.warnings;
    eapoText(bld, stripBom(text), file, 0);
    if (!bld.any) {
        if (error) *error = "no Equalizer APO commands found";
        return false;
    }
    if (bld.filterLines > kPbBands)
        r.warnings.insert(r.warnings.begin(), "The config has " + std::to_string(bld.filterLines) + " filters; GibAudio has " +
                                                  std::to_string(kPbBands) + " bands.");
    bld.finish(r.params);
    out = std::move(r);
    return true;
}

// ---------------------------------------------------------------- Peace

using IniSection = std::map<std::string, std::string>;   // lower-case keys
using Ini = std::map<std::string, IniSection>;           // lower-case section names; repeated sections merge

Ini parseIni(const std::string& text) {
    Ini ini;
    std::string sec;
    for (std::string line : splitLines(stripBom(text))) {
        line = trim(line);
        if (line.empty() || line[0] == ';') continue;
        if (line[0] == '[') {
            const auto e = line.find(']');
            sec = lower(trim(line.substr(1, e == std::string::npos ? std::string::npos : e - 1)));
            ini[sec];
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        ini[sec][lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
    }
    return ini;
}

bool peaceNum(const std::string& s, double& v) {
    const std::string t = replaceAll(trim(s), ",", ".");
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end != t.c_str() && std::isfinite(v);
}

// Peace slider -> bands. Filter type codes (Peace help, filters.htm; the order of its filter table):
//   0 PK, 1 LPQ, 2 HPQ, 3 BP, 4 LS (Q), 5 HS (Q), 6 NO, 7 AP, 8 LSC (dB slope in the quality field),
//   9 HSC (dB slope), 10/11 Butterworth LP/HP and 12/13 Linkwitz-Riley LP/HP (quality field = even order,
//   built from LPQ/HPQ biquads), 14 LSC (Q), 15 HSC (Q).
void peaceSlider(Builder& bld, int code, double f, double g, double q, const std::string& where) {
    PbBand b;
    b.on = 1;
    b.freqHz = (float)f;
    b.gainDb = (float)g;
    b.q = (float)q;
    auto shelfQ = [&](PbType t, bool corner) {   // EAPO: Q 0 -> default S 0.9 at the centre frequency
        b.type = (int32_t)t;
        if (q == 0) b.slopeDb = 10.8f, b.q = 0.7071f;
        else b.corner = corner;
    };
    switch (code) {
    case 0: b.type = (int32_t)PbType::Peak; break;
    case 1: b.type = (int32_t)PbType::LowPass; break;
    case 2: b.type = (int32_t)PbType::HighPass; break;
    case 3: b.type = (int32_t)PbType::BandPass; break;
    case 4: shelfQ(PbType::LowShelf, true); break;     // EAPO "LS ... Q": corner frequency
    case 5: shelfQ(PbType::HighShelf, true); break;
    case 6: b.type = (int32_t)PbType::Notch; break;
    case 7: b.type = (int32_t)PbType::AllPass; break;
    case 8:
    case 9:
        b.type = (int32_t)(code == 8 ? PbType::LowShelf : PbType::HighShelf);
        b.slopeDb = (float)(q > 0 ? q : 10.8);   // "LSC <q> dB": S = q / 12 (0 -> EAPO default S 0.9)
        b.q = 0.7071f;
        break;
    case 10:
    case 11:
    case 12:
    case 13: {
        int order = (int)std::lround(q);
        if (order < 2 || order % 2) {
            const int o2 = std::max(2, order + (order % 2 != 0));
            bld.w("Peace " + where + ": filter order " + fmt(q) + " is not even; using " + std::to_string(o2) + ".");
            order = o2;
        }
        const bool lp = code == 10 || code == 12;
        const bool lr = code >= 12;
        std::vector<double> qs;
        if (!lr)
            for (int k = 0; k < order / 2; ++k) qs.push_back(design::butterworthQ(order, k));
        else {   // Linkwitz-Riley = two cascaded Butterworth filters of half the order
            const int half = order / 2;
            for (int k = 0; k < half / 2; ++k) qs.push_back(design::butterworthQ(half, k)), qs.push_back(design::butterworthQ(half, k));
            if (half % 2) qs.push_back(0.5);   // the two first-order sections make one Q 0.5 biquad
        }
        for (double qq : qs) {
            PbBand s = b;
            s.type = (int32_t)(lp ? PbType::LowPass : PbType::HighPass);
            s.q = (float)qq;
            s.gainDb = 0;
            bld.addBand(s);
        }
        return;
    }
    case 14: shelfQ(PbType::LowShelf, false); break;    // EAPO "LSC ... Q": centre frequency
    case 15: shelfQ(PbType::HighShelf, false); break;
    default: bld.w("Peace " + where + ": unknown filter type " + std::to_string(code) + "; skipped."); return;
    }
    const PbType t = (PbType)b.type;
    if (q == 0 && (t == PbType::LowPass || t == PbType::HighPass || t == PbType::BandPass)) b.q = 0.70710678f;   // EAPO defaults
    if (q == 0 && t == PbType::Notch) b.q = 30.0f;
    if ((t == PbType::Peak || t == PbType::LowShelf || t == PbType::HighShelf) && b.gainDb == 0.0f) return;   // exactly flat
    if (!(b.q > 0) && b.slopeDb <= 0) {
        bld.w("Peace " + where + ": quality must be > 0; skipped.");
        return;
    }
    b.gainDb = t == PbType::LowPass || t == PbType::HighPass || t == PbType::Notch || t == PbType::AllPass || t == PbType::BandPass ? 0.0f : b.gainDb;
    bld.addBand(b);
}

int speakerMask(const std::string& targets, bool& ok) {
    ok = true;
    if (lower(trim(targets)) == "all" || trim(targets).empty()) return 0;
    if (targets.find('=') != std::string::npos) {
        ok = false;
        return kNoChannels;
    }
    int mask = 0;
    std::string t = targets;
    for (char& c : t)
        if (c == ',' || c == ';' || c == '+' || c == '\t') c = ' ';
    std::istringstream in(upper(t));
    for (std::string w; in >> w;) {
        if (w == "ALL") return 0;
        const int c = channelIndex(w);
        if (c < 0) ok = false;
        else mask |= 1 << c;
    }
    return mask ? mask : kNoChannels;
}

bool peaceImport(const std::string& text, EqImportResult& out, std::string* error) {
    EqImportResult r;
    Builder bld;
    bld.warn = &r.warnings;
    const Ini ini = parseIni(text);
    if (ini.empty()) {
        if (error) *error = "not a Peace configuration";
        return false;
    }
    auto sec = [&](const std::string& name) -> const IniSection& {
        static const IniSection empty;
        const auto it = ini.find(name);
        return it == ini.end() ? empty : it->second;
    };
    const IniSection& general = sec("general");
    if (general.count("description")) r.description = general.at("description");
    bld.any = true;

    // Commands window lines (Equalizer APO commands), then the routing table, both ahead of the EQ.
    std::vector<std::pair<long, std::string>> cmds;
    for (const auto& [k, v] : sec("commands")) cmds.push_back({std::strtol(k.c_str(), nullptr, 10), v});
    std::stable_sort(cmds.begin(), cmds.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (const auto& c : cmds) eapoText(bld, c.second, {}, 0);
    if (general.count("routing") && !trim(general.at("routing")).empty()) bld.applyCopy(general.at("routing"), general.at("routing"));
    bld.mask = 0;

    // Speakers (combis): index k -> channel targets; EQ set k lives in [Frequencies<k>] [Gains<k>] [Qualities<k>]
    // [Filters<k>] [Disabled<k>] and PreAmp<k> (no suffix for k = 0). Without [Speakers], Peace's default list.
    std::map<int, std::string> targets;
    const IniSection& spk = sec("speakers");
    for (const auto& [k, v] : spk) {
        if (k.rfind("speakertargets", 0) == 0) targets[std::atoi(k.c_str() + 14)] = v;
        else if (k.rfind("speakerid", 0) != 0 && k.rfind("speakername", 0) != 0)
            r.warnings.push_back("Peace [Speakers] " + k + "=" + v + " ignored.");
    }
    if (targets.empty()) {
        static const char* const def[] = {"all", "L", "R", "C", "SUB", "RL", "RR", "SL", "SR"};
        for (int i = 0; i < 9; ++i) targets[i] = def[i];
    }
    const bool graphic = general.count("graphiceq") && std::atoi(general.at("graphiceq").c_str()) != 0;

    for (const auto& [k, tgt] : targets) {
        const std::string sfx = k ? std::to_string(k) : std::string();
        const IniSection &fq = sec("frequencies" + sfx), &gn = sec("gains" + sfx), &ql = sec("qualities" + sfx),
                         &ft = sec("filters" + sfx), &ds = sec("disabled" + sfx);
        std::map<int, bool> sliders;
        for (const auto* s : {&fq, &gn, &ft})
            for (const auto& kv : *s) {
                const auto d = kv.first.find_first_of("0123456789");
                if (d != std::string::npos) sliders[std::atoi(kv.first.c_str() + d)] = true;
            }
        double pre = 0;
        const auto pit = general.find("preamp" + sfx);
        const bool hasPre = pit != general.end() && peaceNum(pit->second, pre) && pre != 0;
        auto get = [](const IniSection& s, const std::string& key, double def) {
            const auto it = s.find(key);
            double v;
            return it != s.end() && peaceNum(it->second, v) ? v : def;
        };
        // Anything that would change the sound?
        bool active = hasPre;
        for (const auto& [n, _] : sliders) {
            const std::string ns = std::to_string(n);
            if (get(ds, "disabled" + ns, 0) != 0) continue;
            const int code = (int)get(ft, "filter" + ns, 0);
            if (get(gn, "gain" + ns, 0) != 0 || (code != 0 && code != 4 && code != 5 && code != 8 && code != 9 && code != 14 && code != 15)) active = true;
        }
        if (!active) continue;
        bool ok;
        const int mask = speakerMask(tgt, ok);
        const std::string spName = spk.count("speakername" + std::to_string(k)) ? spk.at("speakername" + std::to_string(k)) : tgt;
        if (mask == kNoChannels || !ok) {
            r.warnings.push_back("Peace speaker '" + spName + "' (" + tgt + ") uses channels GibAudio doesn't have; " +
                                 (mask == kNoChannels ? "its EQ was skipped." : "applied to the supported ones only."));
            if (mask == kNoChannels) continue;
        }
        bld.mask = mask;
        if (hasPre) bld.addPreamp(pre);
        std::vector<std::pair<double, double>> nodes;
        for (const auto& [n, _] : sliders) {
            const std::string ns = std::to_string(n);
            if (get(ds, "disabled" + ns, 0) != 0) continue;   // Peace writes nothing for a disabled slider
            const double f = get(fq, "frequency" + ns, -1), g = get(gn, "gain" + ns, 0), q = get(ql, "quality" + ns, 1.41);
            const int code = (int)get(ft, "filter" + ns, 0);
            const std::string where = "speaker '" + spName + "' slider " + ns;
            if (!(f > 0)) {
                if (g != 0) r.warnings.push_back("Peace " + where + " has no frequency; skipped.");
                continue;
            }
            if (graphic) nodes.push_back({f, g});
            else peaceSlider(bld, code, f, g, q, where);
        }
        if (graphic && !nodes.empty()) bld.addGraphicEq(nodes);
    }
    static const char* const knownGeneral[] = {"description", "configuration icon", "graphiceq", "routing"};
    for (const auto& [k, v] : general) {
        if (k.rfind("preamp", 0) == 0 || trim(v).empty()) continue;
        if (std::find(std::begin(knownGeneral), std::end(knownGeneral), k) == std::end(knownGeneral))
            r.warnings.push_back("Peace setting " + k + "=" + v + " not supported; ignored.");
    }
    for (const auto& [name, s] : ini) {
        static const char* const known[] = {"general", "speakers", "commands", "frequencies", "gains", "qualities", "filters", "disabled", "sliders", "configuration", ""};
        std::string base = name;
        while (!base.empty() && std::isdigit((unsigned char)base.back())) base.pop_back();
        if (std::find(std::begin(known), std::end(known), base) == std::end(known) && !s.empty())
            r.warnings.push_back("Peace [" + name + "] section not supported; ignored.");
    }
    int maxSet = 0;
    for (const auto& kv : ini)
        if (kv.first.rfind("gains", 0) == 0 && kv.first.size() > 5) maxSet = std::max(maxSet, std::atoi(kv.first.c_str() + 5));
    if (maxSet > (targets.empty() ? 0 : targets.rbegin()->first))
        r.warnings.push_back("Peace EQ sets beyond the speaker list were ignored.");
    if ((int)bld.bands.size() > kPbBands)
        r.warnings.insert(r.warnings.begin(), "The configuration has " + std::to_string(bld.bands.size()) + " active filters; GibAudio has " +
                                                  std::to_string(kPbBands) + " bands.");
    bld.finish(r.params);
    out = std::move(r);
    return true;
}

} // namespace

// ---------------------------------------------------------------- GraphicEQ fit

double graphicEqGainDb(const std::vector<std::pair<double, double>>& n, double f) {
    // helpers/GainIterator.cpp: linear in dB over log frequency, constant beyond the end nodes.
    if (n.empty()) return 0.0;
    if (f <= n.front().first) return n.front().second;
    if (f >= n.back().first) return n.back().second;
    const auto it = std::lower_bound(n.begin(), n.end(), std::make_pair(f, -1e300));
    const auto& r = *it;
    const auto& l = *(it - 1);
    if (l.second == r.second || r.first <= l.first) return l.second;
    const double t = (std::log(f) - std::log(l.first)) / (std::log(r.first) - std::log(l.first));
    return l.second + t * (r.second - l.second);
}

GraphicEqFit fitGraphicEq(const std::vector<std::pair<double, double>>& nodesIn, int maxBands, double fs) {
    std::vector<std::pair<double, double>> nodes = nodesIn;
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](auto& p) { return !(p.first > 0) || !std::isfinite(p.second); }), nodes.end());
    GraphicEqFit fit;
    constexpr int G = 160;   // 1/16 octave from 20 Hz to 20 kHz
    std::vector<double> fr(G), target(G);
    for (int i = 0; i < G; ++i) {
        fr[i] = 20.0 * std::pow(1000.0, i / (G - 1.0));
        target[i] = std::clamp(graphicEqGainDb(nodes, fr[i]), -60.0, 30.0);
    }
    auto resp = [&](const PbBand& b, std::vector<double>& r) {
        const BiquadCoeffs c = pbBandCoeffs(b, fs);
        for (int i = 0; i < G; ++i) r[i] = design::magnitudeDb(c, fs, fr[i]);
    };
    double offset = 0;
    for (double t : target) offset += t;
    offset /= G;
    std::vector<PbBand> bands;
    std::vector<std::vector<double>> br;
    std::vector<double> err(G);
    auto computeErr = [&]() {
        double sse = 0;
        for (int i = 0; i < G; ++i) {
            double y = offset;
            for (const auto& r : br) y += r[i];
            err[i] = target[i] - y;
            sse += err[i] * err[i];
        }
        return sse;
    };
    double sse = computeErr();
    std::vector<double> tmp(G);
    auto refine = [&](int passes) {
        for (int pass = 0; pass < passes; ++pass) {
            bool improved = false;
            for (size_t k = 0; k < bands.size(); ++k) {
                const double steps[3][2] = {{std::pow(2.0, 1.0 / 12), 0}, {0, 0.25}, {std::pow(2.0, 0.25), 0}};
                for (int prm = 0; prm < 3; ++prm)
                    for (int dir = -1; dir <= 1; dir += 2) {
                        PbBand b = bands[k];
                        if (prm == 0) b.freqHz = (float)std::clamp(b.freqHz * std::pow(steps[0][0], dir), 20.0, 20000.0);
                        if (prm == 1) b.gainDb = (float)std::clamp(b.gainDb + dir * steps[1][1], -24.0, 24.0);
                        if (prm == 2) b.q = (float)std::clamp(b.q * std::pow(steps[2][0], dir), 0.2, 10.0);
                        resp(b, tmp);
                        std::swap(br[k], tmp);
                        const double s = computeErr();
                        if (s < sse - 1e-9) {
                            sse = s, bands[k] = b, improved = true;
                        } else std::swap(br[k], tmp);
                    }
            }
            computeErr();   // err may still hold the last rejected trial
            double mean = 0;
            for (double e : err) mean += e;
            offset += mean / G;
            sse = computeErr();
            if (!improved) break;
        }
    };
    std::vector<double> sm(G);
    for (int n = 0; n < maxBands; ++n) {
        // Largest deviation of the error smoothed over +-3/16 octave (a GraphicEQ can have sharp corners).
        for (int i = 0; i < G; ++i) {
            double acc = 0;
            int cnt = 0;
            for (int j = std::max(0, i - 3); j <= std::min(G - 1, i + 3); ++j) acc += err[j], ++cnt;
            sm[i] = acc / cnt;
        }
        std::vector<bool> tried(G, false);
        bool added = false;
        for (int attempt = 0; attempt < 12 && !added; ++attempt) {
            int worst = -1;
            for (int i = 0; i < G; ++i)
                if (!tried[i] && (worst < 0 || std::fabs(sm[i]) > std::fabs(sm[worst]))) worst = i;
            if (worst < 0 || std::fabs(sm[worst]) < 0.05) break;
            for (int j = std::max(0, worst - 4); j <= std::min(G - 1, worst + 4); ++j) tried[j] = true;
            PbBand best;
            double bestS = sse;
            std::vector<double> bestR;
            for (double q : {0.4, 0.7, 1.0, 1.4, 2.0, 3.0, 4.5, 7.0})
                for (double scale : {1.0, 0.6}) {
                    PbBand b;
                    b.on = 1;
                    b.type = (int32_t)PbType::Peak;
                    b.freqHz = (float)fr[worst];
                    b.gainDb = (float)std::clamp(sm[worst] * scale, -24.0, 24.0);
                    b.q = (float)q;
                    resp(b, tmp);
                    double e2 = 0;
                    for (int i = 0; i < G; ++i) e2 += (err[i] - tmp[i]) * (err[i] - tmp[i]);
                    if (e2 < bestS) bestS = e2, best = b, bestR = tmp;
                }
            if (bestR.empty()) continue;
            bands.push_back(best);
            br.push_back(bestR);
            sse = computeErr();
            refine(4);
            added = true;
        }
        if (!added) break;
    }
    refine(40);
    fit.bands = bands;
    fit.offsetDb = (float)offset;
    for (double e : err) fit.maxErrDb = std::max(fit.maxErrDb, std::fabs(e));
    return fit;
}

// ---------------------------------------------------------------- public API

bool looksLikePeace(const std::string& text) {
    for (const std::string& l : splitLines(stripBom(text))) {
        const std::string t = trim(l);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        return t[0] == '[';
    }
    return false;
}

bool importEqualizerApo(const std::string& configText, EqImportResult& out, std::string* error, const std::wstring& baseFile) {
    return eapoImport(configText, out, error, std::filesystem::path(baseFile));
}

bool importPeace(const std::string& peaceIniText, EqImportResult& out, std::string* error) { return peaceImport(peaceIniText, out, error); }

bool importEqText(const std::string& text, EqImportResult& out, std::string* error) {
    return looksLikePeace(text) ? peaceImport(text, out, error) : eapoImport(text, out, error, {});
}

bool importEqFile(const std::wstring& path, EqImportResult& out, std::string* error) {
    const std::filesystem::path p(path);
    std::string text;
    if (!readFileBytes(p, text)) {
        if (error) *error = "cannot read " + pathToUtf8(p);
        return false;
    }
    const bool peace = lower(pathToUtf8(p.extension())) == ".peace" || looksLikePeace(text);
    const bool ok = peace ? peaceImport(text, out, error) : eapoImport(text, out, error, p);
    if (ok) out.name = pathToUtf8(p.stem());
    return ok;
}

} // namespace gib
