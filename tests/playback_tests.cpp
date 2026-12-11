// gibAudio - playback EQ tests: text format, Peace / Equalizer APO import, PlaybackChain, and the
// response against Equalizer APO (its filter math transcribed below, plus a measured fixture).
// Exit code = number of failures.
#include "dsp/EqImport.h"
#include "dsp/Playback.h"
#include "dsp/DspCommon.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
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

static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
static std::string fixture(const char* name) { return std::string(GIB_SOURCE_DIR) + "/tests/fixtures/" + name; }
static std::wstring wfixture(const char* name) {
    const std::string s = fixture(name);
    return std::wstring(s.begin(), s.end());
}
static std::string readText(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
static bool hasWarning(const EqImportResult& r, const char* text) {
    for (const auto& w : r.warnings)
        if (w.find(text) != std::string::npos) return true;
    return false;
}

// ---------------------------------------------------------------- Equalizer APO reference
// Transcribed from Equalizer APO 1.4 filters/BiQuad.cpp (coefficients, gainAt) and
// filters/BiQuadFilter.cpp (corner-frequency shift for LS/HS), independent of pbBandCoeffs.
namespace eapo {
enum Type { LOW_PASS, HIGH_PASS, BAND_PASS, NOTCH, ALL_PASS, PEAKING, LOW_SHELF, HIGH_SHELF };
struct BQ {
    double b0, b1, b2, a1, a2;
};
static BQ biquad(Type type, double dbGain, double freq, double srate, double bandwidthOrQOrS, bool isBandwidthOrS) {
    double A;
    if (type == PEAKING || type == LOW_SHELF || type == HIGH_SHELF) A = std::pow(10, dbGain / 40);
    else A = std::pow(10, dbGain / 20);
    const double omega = 2 * kPi * freq / srate, sn = std::sin(omega), cs = std::cos(omega);
    double alpha;
    if (!isBandwidthOrS) alpha = sn / (2 * bandwidthOrQOrS);
    else if (type == LOW_SHELF || type == HIGH_SHELF) alpha = sn / 2 * std::sqrt((A + 1 / A) * (1 / bandwidthOrQOrS - 1) + 2);
    else alpha = sn * std::sinh(std::log(2.0) / 2 * bandwidthOrQOrS * omega / sn);
    const double beta = 2 * std::sqrt(A) * alpha;
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (type) {
    case LOW_PASS: b0 = (1 - cs) / 2, b1 = 1 - cs, b2 = (1 - cs) / 2, a0 = 1 + alpha, a1 = -2 * cs, a2 = 1 - alpha; break;
    case HIGH_PASS: b0 = (1 + cs) / 2, b1 = -(1 + cs), b2 = (1 + cs) / 2, a0 = 1 + alpha, a1 = -2 * cs, a2 = 1 - alpha; break;
    case BAND_PASS: b0 = alpha, b1 = 0, b2 = -alpha, a0 = 1 + alpha, a1 = -2 * cs, a2 = 1 - alpha; break;
    case NOTCH: b0 = 1, b1 = -2 * cs, b2 = 1, a0 = 1 + alpha, a1 = -2 * cs, a2 = 1 - alpha; break;
    case ALL_PASS: b0 = 1 - alpha, b1 = -2 * cs, b2 = 1 + alpha, a0 = 1 + alpha, a1 = -2 * cs, a2 = 1 - alpha; break;
    case PEAKING: b0 = 1 + alpha * A, b1 = -2 * cs, b2 = 1 - alpha * A, a0 = 1 + alpha / A, a1 = -2 * cs, a2 = 1 - alpha / A; break;
    case LOW_SHELF:
        b0 = A * ((A + 1) - (A - 1) * cs + beta), b1 = 2 * A * ((A - 1) - (A + 1) * cs), b2 = A * ((A + 1) - (A - 1) * cs - beta);
        a0 = (A + 1) + (A - 1) * cs + beta, a1 = -2 * ((A - 1) + (A + 1) * cs), a2 = (A + 1) + (A - 1) * cs - beta;
        break;
    case HIGH_SHELF:
        b0 = A * ((A + 1) + (A - 1) * cs + beta), b1 = -2 * A * ((A - 1) + (A + 1) * cs), b2 = A * ((A + 1) + (A - 1) * cs - beta);
        a0 = (A + 1) - (A - 1) * cs + beta, a1 = 2 * ((A - 1) - (A + 1) * cs), a2 = (A + 1) - (A - 1) * cs - beta;
        break;
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
// BiQuadFilter::initialize
static BQ filter(Type type, double dbGain, double freq, double srate, double v, bool isBandwidthOrS, bool isCornerFreq) {
    double f = freq;
    if (isCornerFreq && (type == LOW_SHELF || type == HIGH_SHELF)) {
        double s = v;
        if (!isBandwidthOrS) {
            const double a = std::pow(10, dbGain / 40);
            s = 1.0 / ((1.0 / (v * v) - 2.0) / (a + 1.0 / a) + 1.0);
        }
        const double k = std::pow(10.0, std::fabs(dbGain) / 80.0 / s);
        f = type == LOW_SHELF ? f * k : f / k;
    }
    return biquad(type, dbGain, f, srate, v, isBandwidthOrS);
}
static double gainAt(const BQ& c, double freq, double srate) {
    const double sn = std::sin(2 * kPi * freq / srate / 2.0), phi = sn * sn;
    const double b0 = c.b0, b1 = c.b1, b2 = c.b2, a0 = 1.0, a1 = c.a1, a2 = c.a2;
    return 10 * std::log10(std::pow(b0 + b1 + b2, 2) - 4 * (b0 * b1 + 4 * b0 * b2 + b1 * b2) * phi + 16 * b0 * b2 * phi * phi) -
           10 * std::log10(std::pow(a0 + a1 + a2, 2) - 4 * (a0 * a1 + 4 * a0 * a2 + a1 * a2) * phi + 16 * a0 * a2 * phi * phi);
}
} // namespace eapo

// Max |difference| (dB) between one imported band and the EAPO reference, 10 Hz .. 0.45 fs.
static double maxDevVsEapo(const PbBand& b, const eapo::BQ& ref, double fs) {
    const BiquadCoeffs c = pbBandCoeffs(b, fs);
    double m = 0;
    for (double f = 10; f < 0.45 * fs; f *= 1.02) m = std::max(m, std::fabs(design::magnitudeDb(c, fs, f) - eapo::gainAt(ref, f, fs)));
    return m;
}

static void testEapoFilterMath() {
    std::printf("Equalizer APO filter semantics (vs. transcribed BiQuad.cpp)\n");
    struct Case {
        const char* line;
        eapo::Type type;
        double gain, freq, v;
        bool bwOrS, corner;
    };
    const double R2 = 0.70710678118654752;
    const Case cases[] = {
        {"Filter 1: ON PK Fc 1000 Hz Gain 6 dB Q 2", eapo::PEAKING, 6, 1000, 2, false, false},
        {"Filter 1: ON PEQ Fc 250 Hz Gain -3 dB Q 0.7", eapo::PEAKING, -3, 250, 0.7, false, false},
        {"Filter 1: ON PK Fc 1000 Hz Gain -4 dB BW Oct 1.5", eapo::PEAKING, -4, 1000, 1.5, true, false},
        {"Filter 1: ON PK Fc 12000 Hz Gain 5 dB BW Oct 0.3", eapo::PEAKING, 5, 12000, 0.3, true, false},
        {"Filter 1: ON PK Fc 1,000 Hz Gain 3 dB Q 1", eapo::PEAKING, 3, 1000, 1, false, false},   // REW thousands separator
        {"Filter 1: ON PK Fc 2.500 Hz Gain 3 dB Q 1", eapo::PEAKING, 3, 2500, 1, false, false},
        {"Filter 1: ON LP Fc 5000 Hz", eapo::LOW_PASS, 0, 5000, R2, false, false},
        {"Filter 1: ON LPQ Fc 5000 Hz Q 2", eapo::LOW_PASS, 0, 5000, 2, false, false},
        {"Filter 1: ON HP Fc 80 Hz", eapo::HIGH_PASS, 0, 80, R2, false, false},
        {"Filter 1: ON HPQ Fc 80 Hz Q 0.5", eapo::HIGH_PASS, 0, 80, 0.5, false, false},
        {"Filter 1: ON BP Fc 1000 Hz", eapo::BAND_PASS, 0, 1000, R2, false, false},
        {"Filter 1: ON BP Fc 1000 Hz BW Oct 2", eapo::BAND_PASS, 0, 1000, 2, true, false},
        {"Filter 1: ON NO Fc 60 Hz", eapo::NOTCH, 0, 60, 30, false, false},
        {"Filter 1: ON NO Fc 60 Hz Q 5", eapo::NOTCH, 0, 60, 5, false, false},
        {"Filter 1: ON AP Fc 500 Hz Q 0.7", eapo::ALL_PASS, 0, 500, 0.7, false, false},
        {"Filter 1: ON LS Fc 100 Hz Gain 6 dB", eapo::LOW_SHELF, 6, 100, 0.9, true, false},            // default S 0.9, centre
        {"Filter 1: ON LSC Fc 100 Hz Gain 6 dB", eapo::LOW_SHELF, 6, 100, 0.9, true, false},
        {"Filter 1: ON LS 6dB Fc 100 Hz Gain 6 dB", eapo::LOW_SHELF, 6, 100, 0.5, true, true},          // slope -> corner
        {"Filter 1: ON LSC 12 dB Fc 100 Hz Gain -6 dB", eapo::LOW_SHELF, -6, 100, 1.0, true, false},
        {"Filter 1: ON LSC 0.917 dB Fc 28 Hz Gain 2.5 dB", eapo::LOW_SHELF, 2.5, 28, 0.917 / 12, true, false},
        {"Filter 1: ON LS Fc 200 Hz Gain -5 dB Q 0.6", eapo::LOW_SHELF, -5, 200, 0.6, false, true},     // Q -> corner
        {"Filter 1: ON LSC Fc 200 Hz Gain -5 dB Q 0.6", eapo::LOW_SHELF, -5, 200, 0.6, false, false},
        {"Filter 1: ON HS Fc 8000 Hz Gain 4 dB Q 0.7", eapo::HIGH_SHELF, 4, 8000, 0.7, false, true},
        {"Filter 1: ON HSC Fc 8000 Hz Gain 4 dB Q 0.7", eapo::HIGH_SHELF, 4, 8000, 0.7, false, false},
        {"Filter 1: ON HS 9 dB Fc 3000 Hz Gain -5 dB", eapo::HIGH_SHELF, -5, 3000, 0.75, true, true},
        {"Filter 1: ON HS Fc 3000 Hz Gain 3 dB", eapo::HIGH_SHELF, 3, 3000, 0.9, true, false},
        {"Filter 1: ON LS 6 dB Fc 300 Hz Gain 4 dB Q 3", eapo::LOW_SHELF, 4, 300, 0.5, true, true},     // slope wins over Q
        {"Filter 1: ON Modal Fc 45 Hz Gain -8 dB Q 6", eapo::PEAKING, -8, 45, 6, false, false},
        // Room EQ Wizard export style (EAPO's demo.txt): decimal commas, "8.000" = 8 kHz, "100H z".
        {"Filter  1: ON  PK       Fc    50,0 Hz  Gain -10,0 dB  Q  2,50", eapo::PEAKING, -10, 50, 2.5, false, false},
        {"Filter  2: ON  Modal    Fc     100H z  Gain   3,0 dB  Q  5,41  T60 target   100 ms", eapo::PEAKING, 3, 100, 5.41, false, false},
        {"Filter  3: ON  LP       Fc   8.000 Hz", eapo::LOW_PASS, 0, 8000, R2, false, false},
        {"Filter  5: ON  LPQ      Fc  10.000 Hz  Q  0,400", eapo::LOW_PASS, 0, 10000, 0.4, false, false},
        {"Filter  9: ON  LS 12dB  Fc   2.000 Hz  Gain  -5,0 dB", eapo::LOW_SHELF, -5, 2000, 1.0, true, true},
        {"Filter 12: ON  HS 6dB   Fc  12.000 Hz  Gain  10,0 dB", eapo::HIGH_SHELF, 10, 12000, 0.5, true, true},
    };
    for (const Case& c : cases) {
        EqImportResult r;
        std::string err;
        const bool ok = importEqText(c.line, r, &err);
        CHECK(ok && r.params.numBands == 1, "%s: import (%s)", c.line, err.c_str());
        if (!ok || r.params.numBands != 1) continue;
        for (double fs : {44100.0, 48000.0, 96000.0}) {
            const double dev = maxDevVsEapo(r.params.bands[0], eapo::filter(c.type, c.gain, c.freq, fs, c.v, c.bwOrS, c.corner), fs);
            CHECK(dev < 1e-3, "%s @ %.0f Hz: max deviation %.5f dB", c.line, fs, dev);
        }
        // The text form keeps the exact meaning.
        PbBand back;
        CHECK(parseBand(formatBand(r.params.bands[0]), back), "%s: reparse '%s'", c.line, formatBand(r.params.bands[0]).c_str());
        const double dev = maxDevVsEapo(back, eapo::filter(c.type, c.gain, c.freq, 48000, c.v, c.bwOrS, c.corner), 48000);
        CHECK(dev < 1e-3, "%s: after text round trip, deviation %.5f dB", c.line, dev);
    }
    // Filters Equalizer APO rejects (and so do we).
    for (const char* bad : {"Filter 1: ON PK Fc 1000 Hz Gain 3 dB", "Filter 1: ON PK Gain 3 dB Q 1", "Filter 1: ON LS Fc 100 Hz Q 1",
                            "Filter 1: ON AP Fc 100 Hz", "Filter 1: ON XYZ Fc 100 Hz Q 1", "Filter: ON IIR Order 2 Coefficients 1 0 0 1 0 0"}) {
        EqImportResult r;
        importEqText(bad, r);
        CHECK(r.params.numBands == 0 && !r.warnings.empty(), "%s: should be skipped with a warning", bad);
    }
    EqImportResult r;
    importEqText("Filter 1: OFF PK Fc 1000 Hz Gain 3 dB Q 1\nFilter 2: ON None\n# Filter 3: ON PK Fc 1 Hz Gain 1 dB Q 1", r);
    CHECK(r.params.numBands == 1 && !r.params.bands[0].on && r.warnings.empty(), "OFF filter kept as an off band, None/comment ignored");
}

// ---------------------------------------------------------------- text format

static PlaybackParams sampleParams() {
    PlaybackParams p;
    p.preampDb = -3.5f;
    p.channelGainDb[1] = 1.25f;
    p.channelGainDb[3] = -2.0f;
    p.swapLR = 1;
    p.balance = -0.25f;
    p.clipGuard = 0;
    p.ceilingDb = -1.0f;
    const char* lines[] = {"on peak 1000 Hz -3 dB Q 1.41 ch all",       "on lowshelf 28 Hz 2.5 dB slope 0.917 ch all",
                           "on highshelf 8000 Hz 4 dB Q 0.7 corner ch R", "off lowpass 18000 Hz Q 0.707107 ch L+R",
                           "on highpass 30 Hz Q 0.541196 ch SUB",        "on bandpass 500 Hz BW 2 ch C",
                           "on notch 60 Hz Q 30 ch all",                  "on allpass 300 Hz Q 0.5 ch RL+RR+SL+SR",
                           "on peak 12000 Hz 2 dB BW 0.5 ch L"};
    p.numBands = (int)std::size(lines);
    for (int i = 0; i < p.numBands; ++i) {
        const bool ok = parseBand(lines[i], p.bands[i]);
        CHECK(ok, "parse '%s'", lines[i]);
    }
    return p;
}

static bool sameBand(const PbBand& a, const PbBand& b) {
    return a.on == b.on && a.type == b.type && a.freqHz == b.freqHz && a.gainDb == b.gainDb && a.channelMask == b.channelMask &&
           a.corner == b.corner && a.slopeDb == b.slopeDb && a.bwOct == b.bwOct && (a.slopeDb > 0 || a.bwOct > 0 || a.q == b.q);
}

static void testTextFormat() {
    std::printf("text format\n");
    const PlaybackParams p = sampleParams();
    const std::string s = serializePlayback(p);
    PlaybackParams q = defaultPlaybackParams();
    std::string err;
    CHECK(deserializePlayback(s, q, &err), "deserialize: %s", err.c_str());
    CHECK(serializePlayback(q) == s, "round trip text differs:\n%s\n---\n%s", s.c_str(), serializePlayback(q).c_str());
    CHECK(q.numBands == p.numBands && q.preampDb == p.preampDb && q.swapLR == p.swapLR && q.balance == p.balance && q.clipGuard == p.clipGuard &&
              q.ceilingDb == p.ceilingDb && q.channelGainDb[1] == p.channelGainDb[1] && q.channelGainDb[3] == p.channelGainDb[3],
          "scalar fields");
    for (int i = 0; i < p.numBands; ++i) CHECK(sameBand(p.bands[i], q.bands[i]), "band %d: '%s' vs '%s'", i + 1, formatBand(p.bands[i]).c_str(), formatBand(q.bands[i]).c_str());

    // Settings files hold other keys too; pb.* keys may be partial.
    PlaybackParams r = p;
    CHECK(deserializePlayback("[pb]\n# comment\nother.key = 5\npb.preamp = 2\n", r) && r.preampDb == 2 && r.numBands == p.numBands, "partial keys");
    CHECK(!deserializePlayback("pb.band2 = on peak Hz", r, &err), "bad band rejected");
    r = defaultPlaybackParams();
    CHECK(deserializePlayback("pb.band3 = on peak 100 Hz 1 dB Q 1 ch all\n", r) && r.numBands == 3 && !r.bands[0].on, "gap bands default off");
}

static void testParseBand() {
    std::printf("parseBand edge cases\n");
    PbBand b;
    CHECK(parseBand("on peak 1000 Hz 3 dB Q 2 ch all", b) && b.on && b.type == (int)PbType::Peak && b.freqHz == 1000 && b.gainDb == 3 && b.q == 2 && b.channelMask == 0, "basic");
    CHECK(parseBand("ON PEAK 1000 hz -3 DB q 2", b) && b.gainDb == -3, "case-insensitive");
    CHECK(parseBand("  off   highshelf   8000 Hz   4 dB   slope 6 corner  ch L+R ", b) && !b.on && b.slopeDb == 6 && b.corner && b.channelMask == 3, "spaces, corner, mask");
    CHECK(parseBand("lowpass 100 Hz", b) && b.on && b.q == PbBand{}.q, "defaults: on, Q");
    CHECK(parseBand("notch 60 Hz BW 0.1 ch SR+sub", b) && b.bwOct == 0.1f && b.channelMask == ((1 << 7) | (1 << 3)), "BW + channel names");
    CHECK(!parseBand("", b), "empty");
    CHECK(!parseBand("on peak 3 dB Q 1", b), "no frequency");
    CHECK(!parseBand("on peak 0 Hz 3 dB Q 1", b), "zero frequency");
    CHECK(!parseBand("on peak 1000 Hz 3 dB Q 0", b), "Q 0");
    CHECK(!parseBand("on peak 1000 Hz 3 dB Q", b), "Q without value");
    CHECK(!parseBand("on peak 1000 3 dB", b), "number without unit");
    CHECK(!parseBand("on wobble 1000 Hz", b), "unknown type");
    CHECK(!parseBand("on peak 1000 Hz ch X", b), "unknown channel");
    CHECK(!parseBand("on lowshelf 100 Hz 3 dB slope -1", b), "negative slope");
    CHECK(!parseBand("on peak 1000 Hz 3 dB Q nan", b), "NaN");
    PbBand keep;
    keep.freqHz = 1234;
    CHECK(!parseBand("on peak", keep) && keep.freqHz == 1234, "failed parse leaves the band untouched");
}

// ---------------------------------------------------------------- import

static void checkIa500(const PlaybackParams& p, const char* what) {
    CHECK(p.swapLR == 1 && p.mono == 0, "%s: swap", what);
    CHECK(near(p.preampDb, -2.5, 1e-6) && near(p.channelGainDb[1], 1.2, 1e-6) && p.channelGainDb[0] == 0, "%s: preamp %.3f trims %.3f %.3f", what, p.preampDb,
          p.channelGainDb[0], p.channelGainDb[1]);
    CHECK(p.numBands == 7, "%s: %d bands", what, p.numBands);
    if (p.numBands != 7) return;
    const PbBand& s = p.bands[0];
    CHECK(s.type == (int)PbType::LowShelf && s.freqHz == 28 && s.gainDb == 2.5f && s.slopeDb == 0.917f && !s.corner && s.channelMask == 0, "%s: LSC band '%s'", what,
          formatBand(s).c_str());
    const float f[] = {223, 791, 2335, 2451, 3596, 4868}, g[] = {-6.6f, 2.4f, -0.9f, 0.5f, -3, 1.6f}, q[] = {0.412f, 1.277f, 1.414f, 2.998f, 2.133f, 1.826f};
    for (int i = 0; i < 6; ++i) {
        const PbBand& b = p.bands[i + 1];
        CHECK(b.on && b.type == (int)PbType::Peak && b.freqHz == f[i] && b.gainDb == g[i] && b.q == q[i] && b.channelMask == 0, "%s: band %d '%s'", what, i + 2,
              formatBand(b).c_str());
    }
}

static void testImportIa500() {
    std::printf("import: Samsung IA500 (Peace and Equalizer APO)\n");
    EqImportResult peace, apo, apoFile, peaceFile;
    std::string err;
    CHECK(importPeace(readText(fixture("ia500.peace")), peace, &err), "peace: %s", err.c_str());
    CHECK(importEqualizerApo(readText(fixture("eapo_include/peace.txt")), apo, &err), "eapo: %s", err.c_str());
    CHECK(importEqFile(wfixture("ia500.peace"), peaceFile, &err) && peaceFile.name == "ia500", "peace file: %s", err.c_str());
    CHECK(importEqFile(wfixture("eapo_include/config.txt"), apoFile, &err) && apoFile.name == "config", "eapo file with Include: %s", err.c_str());
    checkIa500(peace.params, "peace");
    checkIa500(apo.params, "eapo");
    checkIa500(apoFile.params, "eapo Include");
    const std::string sp = serializePlayback(peace.params);
    CHECK(sp == serializePlayback(apo.params), "Peace and EAPO imports differ:\n%s---\n%s", sp.c_str(), serializePlayback(apo.params).c_str());
    CHECK(sp == serializePlayback(apoFile.params) && sp == serializePlayback(peaceFile.params), "file imports differ");
    CHECK(peace.warnings.empty() && apo.warnings.empty() && apoFile.warnings.empty(), "unexpected warnings (%d, %d, %d)%s", (int)peace.warnings.size(),
          (int)apo.warnings.size(), (int)apoFile.warnings.size(), peace.warnings.empty() ? "" : (" e.g. " + peace.warnings[0]).c_str());
    EqImportResult noPath;
    importEqText(readText(fixture("eapo_include/config.txt")), noPath);
    CHECK(noPath.params.numBands == 0 && hasWarning(noPath, "Include"), "Include without a path is reported");
    CHECK(!importEqFile(L"Z:\\does\\not\\exist.txt", noPath, &err), "missing file");
}

static void testImportEapoMisc() {
    std::printf("import: Equalizer APO channels / copy / device / limits\n");
    EqImportResult r;
    importEqText("Preamp: -6 dB\nChannel: L\nPreamp: 1,5 dB\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\nChannel: R C\nFilter: ON PK Fc 200 Hz Gain 3 dB Q 1\n"
                 "Channel: all\nFilter: ON PK Fc 300 Hz Gain 3 dB Q 1\nChannel: 2\nPreamp: -1 dB\nDevice: Headphones\n",
                 r);
    const PlaybackParams& p = r.params;
    CHECK(p.preampDb == -6 && p.channelGainDb[0] == 1.5f && p.channelGainDb[1] == -1 && p.numBands == 3, "scoping: preamp %.2f trims %.2f %.2f, %d bands", p.preampDb,
          p.channelGainDb[0], p.channelGainDb[1], p.numBands);
    CHECK(p.bands[0].channelMask == 1 && p.bands[1].channelMask == ((1 << 1) | (1 << 2)) && p.bands[2].channelMask == 0, "channel masks");
    CHECK(hasWarning(r, "Device"), "Device: line warned");

    importEqText("Copy: L=0.5*L+0.5*R R=0.5*L+0.5*R\nPreamp: -3 dB", r);
    CHECK(r.params.mono && !r.params.swapLR && r.warnings.empty() && r.params.channelGainDb[0] == 0, "mono copy");
    importEqText("Copy: L=R R=L\nCopy: L=R R=L", r);
    CHECK(!r.params.swapLR && !r.params.mono, "double swap = identity");
    importEqText("Copy: L=-6dB*R R=L", r);
    CHECK(r.params.swapLR && near(r.params.channelGainDb[0], -6, 1e-5) && r.params.channelGainDb[1] == 0, "swap with level");
    // A swap after channel-specific EQ: moved in front, masks and trims swapped.
    importEqText("Channel: L\nPreamp: 2 dB\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\nCopy: L=R R=L\nChannel: R\nPreamp: 1 dB", r);
    CHECK(r.params.swapLR && r.params.bands[0].channelMask == 2 && r.params.channelGainDb[1] == 3 && r.params.channelGainDb[0] == 0 && r.warnings.empty(),
          "late swap: mask %d trims %.1f %.1f", r.params.bands[0].channelMask, r.params.channelGainDb[0], r.params.channelGainDb[1]);
    importEqText("Channel: L\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\nCopy: L=0.5*L+0.5*R R=0.5*L+0.5*R", r);
    CHECK(r.params.mono && hasWarning(r, "mixes L and R after"), "late mono after asymmetric EQ is warned");
    importEqText("Copy: R=L", r);
    CHECK(!r.params.swapLR && !r.params.mono && hasWarning(r, "not a plain"), "unsupported copy warned");
    importEqText("Copy: L=L+C R=R", r);
    CHECK(hasWarning(r, "other than L and R"), "copy from C warned");
    importEqText("Channel: RC\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\nChannel: all\nDelay: 10 ms", r);
    CHECK(r.params.numBands == 0 && hasWarning(r, "RC") && hasWarning(r, "Delay"), "unsupported channel / command warned");

    std::string many;
    for (int i = 0; i < 30; ++i) many += "Filter " + std::to_string(i + 1) + ": ON PK Fc " + std::to_string(100 + 100 * i) + " Hz Gain 1 dB Q 2\n";
    importEqText(many, r);
    CHECK(r.params.numBands == kPbBands && hasWarning(r, "30 filters") && hasWarning(r, "dropped"), "more than %d filters warned", kPbBands);
    std::string err;
    CHECK(!importEqText("hello world\nnothing: here\n", r, &err), "non-config rejected");

    // GraphicEQ: fitted with the bands that are left.
    importEqText("Filter 1: ON PK Fc 100 Hz Gain 3 dB Q 2\nGraphicEQ: 20 -2; 100 -2; 1000 4; 3000 4; 10000 -3; 20000 -3", r);
    CHECK(r.params.numBands > 1 && r.params.numBands <= kPbBands && hasWarning(r, "GraphicEQ"), "GraphicEQ fitted (%d bands)", r.params.numBands);
    {
        const std::vector<std::pair<double, double>> nodes = {{20, -2}, {100, -2}, {1000, 4}, {3000, 4}, {10000, -3}, {20000, -3}};
        const GraphicEqFit fit = fitGraphicEq(nodes, 12);
        PlaybackParams q;
        q.preampDb = fit.offsetDb;
        q.numBands = (int)fit.bands.size();
        for (int i = 0; i < q.numBands; ++i) q.bands[i] = fit.bands[i];
        double worst = 0;
        for (double f = 20; f <= 20000; f *= 1.05) worst = std::max(worst, std::fabs(PlaybackChain::responseDb(q, 48000, f, 0) - graphicEqGainDb(nodes, f)));
        CHECK(worst < 0.6 && near(worst, fit.maxErrDb, 0.25), "GraphicEQ fit error %.2f dB (reported %.2f)", worst, fit.maxErrDb);
    }
}

static void testImportPeaceMisc() {
    std::printf("import: Peace filter codes / speakers\n");
    const char* ini = "[General]\nDescription=test\nPreAmp=-3\nPreAmp1=1\n"
                      "[Frequencies]\nFrequency1=100\nFrequency2=8000\nFrequency3=1000\nFrequency4=60\nFrequency5=2000\nFrequency6=300\n"
                      "[Gains]\nGain3=2\nGain5=7\nGain6=4\n[Qualities]\nQuality1=4\nQuality2=4\nQuality3=1\nQuality4=6\nQuality5=0.7\nQuality6=0.8\n"
                      "[Filters]\nFilter1=11\nFilter2=12\nFilter4=13\nFilter5=15\nFilter6=4\n"
                      "[Frequencies2]\nFrequency1=500\n[Gains2]\nGain1=-2\n[Qualities2]\nQuality1=2\n[Disabled2]\n";
    EqImportResult r;
    std::string err;
    CHECK(importEqText(ini, r, &err), "import: %s", err.c_str());
    const PlaybackParams& p = r.params;
    CHECK(r.description == "test" && p.preampDb == -3 && p.channelGainDb[0] == 1 && p.channelGainDb[1] == 0, "preamps: %.1f %.1f", p.preampDb, p.channelGainDb[0]);
    // BW HP 4 = 2 bands, LR LP 4 = 2 bands (Q 0.7071 twice), peak, LR HP 6 = 3 bands, HSC Q, LS Q (corner), R peak
    CHECK(p.numBands == 11, "%d bands", p.numBands);
    if (p.numBands == 11) {
        CHECK(p.bands[0].type == (int)PbType::HighPass && near(p.bands[0].q, 1.30656, 1e-4) && near(p.bands[1].q, 0.541196, 1e-5), "Butterworth HP4 Qs %.4f %.4f",
              p.bands[0].q, p.bands[1].q);
        CHECK(p.bands[2].type == (int)PbType::LowPass && near(p.bands[2].q, 0.707107, 1e-5) && near(p.bands[3].q, 0.707107, 1e-5), "LR LP4");
        CHECK(p.bands[4].type == (int)PbType::Peak && p.bands[4].gainDb == 2, "peak");
        CHECK(p.bands[5].type == (int)PbType::HighPass && near(p.bands[5].q, 1.0, 1e-5) && near(p.bands[6].q, 1.0, 1e-5) && near(p.bands[7].q, 0.5, 1e-6), "LR HP6");
        CHECK(p.bands[8].type == (int)PbType::HighShelf && !p.bands[8].corner && p.bands[8].q == 0.7f && p.bands[8].gainDb == 7, "code 15 = HSC with Q");
        CHECK(p.bands[9].type == (int)PbType::LowShelf && p.bands[9].corner && p.bands[9].q == 0.8f, "code 4 = LS with Q (corner)");
        CHECK(p.bands[10].channelMask == 2 && p.bands[10].gainDb == -2, "speaker 2 = R");
        // Butterworth: -3 dB at fc, LR: -6 dB at fc.
        PlaybackParams hp = p;
        hp.preampDb = 0, hp.channelGainDb[0] = 0, hp.numBands = 2;
        CHECK(near(PlaybackChain::responseDb(hp, 48000, 100, 0), -3.01, 0.02), "BW4 -3 dB at fc: %.2f", PlaybackChain::responseDb(hp, 48000, 100, 0));
        PlaybackParams lr = hp;
        lr.bands[0] = p.bands[2], lr.bands[1] = p.bands[3];
        CHECK(near(PlaybackChain::responseDb(lr, 48000, 8000, 0), -6.02, 0.02), "LR4 -6 dB at fc: %.2f", PlaybackChain::responseDb(lr, 48000, 8000, 0));
    }
    CHECK(r.warnings.empty(), "warnings: %s", r.warnings.empty() ? "" : r.warnings[0].c_str());

    // Routing / unknown sections / GraphicEQ mode.
    importEqText("[General]\nRouting=R=1.000*L\nGraphicEQ=1\n[Frequencies]\nFrequency1=100\nFrequency2=1000\n[Gains]\nGain1=3\n[Surround]\nOn=1\n", r);
    CHECK(hasWarning(r, "not a plain") && hasWarning(r, "[surround]") && hasWarning(r, "GraphicEQ") && r.params.numBands > 0, "routing / surround / graphic EQ handled");
}

// ---------------------------------------------------------------- PlaybackChain

static void runChain(PlaybackChain& ch, std::vector<float>& x, int block = 256) {
    const int C = ch.channels(), frames = (int)x.size() / C;
    for (int i = 0; i < frames; i += block) ch.process(x.data() + (size_t)i * C, std::min(block, frames - i));
}

static void testChainOps() {
    std::printf("PlaybackChain swap / trim / mono / balance\n");
    PlaybackChain ch;
    ch.prepare(48000, 2);
    auto one = [&](const PlaybackParams& p, float l, float r, float& ol, float& orr) {
        ch.setParams(p);
        ch.reset();
        std::vector<float> x = {l, r, l, r};
        runChain(ch, x);
        ol = x[2], orr = x[3];
    };
    PlaybackParams p;
    float l, r;
    one(p, 0.5f, 0.25f, l, r);
    CHECK(l == 0.5f && r == 0.25f, "neutral passes through: %g %g", l, r);
    p.swapLR = 1;
    one(p, 0.5f, 0.25f, l, r);
    CHECK(l == 0.25f && r == 0.5f, "swap: %g %g", l, r);
    p.channelGainDb[1] = 3.0f;
    one(p, 0.5f, 0.25f, l, r);
    CHECK(l == 0.25f && near(r, 0.5 * std::pow(10, 0.15), 1e-5), "trim after swap: %g %g", l, r);
    p = PlaybackParams{};
    p.mono = 1;
    one(p, 0.5f, 0.25f, l, r);
    CHECK(near(l, 0.375, 1e-7) && near(r, 0.375, 1e-7), "mono: %g %g", l, r);
    p = PlaybackParams{};
    p.balance = 0.5f;
    one(p, 0.5f, 0.5f, l, r);
    CHECK(near(l, 0.25, 1e-7) && near(r, 0.5, 1e-7), "balance right: %g %g", l, r);
    p.balance = -1.0f;
    one(p, 0.5f, 0.5f, l, r);
    CHECK(near(l, 0.5, 1e-7) && r == 0.0f, "balance full left: %g %g", l, r);
    p = PlaybackParams{};
    p.preampDb = -6.0f;
    p.enabled = 0;
    one(p, 0.5f, 0.25f, l, r);
    CHECK(l == 0.5f && r == 0.25f, "disabled = bypass");
    // A band only on R.
    p = PlaybackParams{};
    p.numBands = 1;
    parseBand("on peak 1000 Hz 6 dB Q 1 ch R", p.bands[0]);
    CHECK(near(PlaybackChain::responseDb(p, 48000, 1000, 0), 0, 1e-6) && near(PlaybackChain::responseDb(p, 48000, 1000, 1), 6, 1e-4), "responseDb honours masks");
    // Mono source into 6 channels: other channels untouched by L/R ops.
    PlaybackChain c6;
    c6.prepare(48000, 6);
    PlaybackParams s;
    s.swapLR = 1;
    c6.setParams(s);
    std::vector<float> x = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
    runChain(c6, x);
    CHECK(x[0] == 0.2f && x[1] == 0.1f && x[2] == 0.3f && x[5] == 0.6f, "swap on 5.1 touches only L/R");
}

static void testClipGuard() {
    std::printf("PlaybackChain clip guard\n");
    for (float ceil : {-0.3f, -3.0f, 0.0f}) {
        PlaybackChain ch;
        ch.prepare(48000, 2);
        PlaybackParams p;
        p.clipGuard = 1;
        p.preampDb = 12.0f;
        p.ceilingDb = ceil;
        p.numBands = 1;
        parseBand("on peak 100 Hz 12 dB Q 0.7", p.bands[0]);
        ch.setParams(p);
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> u(-1.0f, 1.0f);
        std::vector<float> x(48000 * 2);
        for (size_t i = 0; i < x.size(); i += 2) {
            const float t = (float)(i / 2) / 48000.0f;
            x[i] = 0.9f * (float)std::sin(2 * kPi * 100 * t) * (i < x.size() / 2 ? 1.0f : 0.05f);
            x[i + 1] = u(rng);
        }
        runChain(ch, x, 333);
        const float lim = dbToLin(ceil);
        float peak = 0;
        for (float v : x) peak = std::max(peak, std::fabs(v));
        CHECK(peak <= lim * (1.0f + 1e-6f), "ceiling %.1f dB: peak %.6f > %.6f", ceil, peak, lim);
        CHECK(ch.guardDb() < 0.0f, "guard reports gain reduction");
    }
    // Quiet signals pass untouched.
    PlaybackChain ch;
    ch.prepare(48000, 2);
    PlaybackParams on;
    on.clipGuard = 1;
    ch.setParams(on);
    std::vector<float> x(2000, 0.3f);
    runChain(ch, x);
    CHECK(x.back() == 0.3f && ch.guardDb() == 0.0f, "no guard below the ceiling");
}

// The owner's speaker config (imported from Peace) on loud, bass-heavy music. With the guard
// on, every kick that goes over ducks the whole mix: quieter, pumping bass. Off (the default,
// as in Peace) nothing rides the level: the output is exactly the EQ's.
static void testGuardOffByDefault() {
    std::printf("clip guard: off by default, nothing rides the level\n");
    CHECK(defaultPlaybackParams().clipGuard == 0, "the clip guard is off by default");
    const char* cfg =
        "pb.on = 1\npb.preamp = -2.5\npb.trim.L = 0\npb.trim.R = 1.2\npb.swap = 1\npb.bands = 7\n"
        "pb.band1 = on lowshelf 28 Hz 2.5 dB slope 0.917 ch all\npb.band2 = on peak 223 Hz -6.6 dB Q 0.412 ch all\n"
        "pb.band3 = on peak 791 Hz 2.4 dB Q 1.277 ch all\npb.band4 = on peak 2335 Hz -0.9 dB Q 1.414 ch all\n"
        "pb.band5 = on peak 2451 Hz 0.5 dB Q 2.998 ch all\npb.band6 = on peak 3596 Hz -3 dB Q 2.133 ch all\n"
        "pb.band7 = on peak 4868 Hz 1.6 dB Q 1.826 ch all\n";
    PlaybackParams p;
    std::string err;
    CHECK(deserializePlayback(cfg, p, &err), "config: %s", err.c_str());
    CHECK(p.clipGuard == 0, "a config without pb.guard leaves the guard off");
    for (int c = 0; c < 2; ++c) {
        float best = -99, bestF = 0;
        for (double f = 20; f < 20000; f *= 1.02) {
            const float r = PlaybackChain::responseDb(p, 48000, f, c, kPbAll);
            if (r > best) best = r, bestF = (float)f;
        }
        std::printf("  %s: most gain %+.2f dB at %.0f Hz; at 40 Hz %+.2f, 60 Hz %+.2f, 100 Hz %+.2f, 1 kHz %+.2f\n", c ? "R" : "L", best, bestF,
                    PlaybackChain::responseDb(p, 48000, 40, c, kPbAll), PlaybackChain::responseDb(p, 48000, 60, c, kPbAll),
                    PlaybackChain::responseDb(p, 48000, 100, c, kPbAll), PlaybackChain::responseDb(p, 48000, 1000, c, kPbAll));
    }
    // 4 s of loud music as a player hands it over: a 40 Hz kick every 0.5 s over a steady bed.
    // Lossy decoding (MP3, AAC, Ogg) of a master that peaks at 0 dBFS gives peaks 1-2 dB *over*
    // full scale, and Windows passes floats on unclipped. +3 dBFS here, so the guard has overs to catch.
    const int fs = 48000, n = fs * 4;
    std::vector<float> music((size_t)n * 2);
    std::mt19937 rng(3);
    std::normal_distribution<float> g(0.0f, 1.0f);
    for (int i = 0; i < n; ++i) {
        const float t = (float)(i % (fs / 2)) / fs;
        const float kick = 0.62f * std::exp(-t * 9.0f) * (float)std::sin(2.0 * kPi * 40.0 * t);
        const float bed = 0.18f * (float)std::sin(2.0 * kPi * 220.0 * i / fs) + 0.06f * g(rng);
        music[(size_t)i * 2] = kick + bed;
        music[(size_t)i * 2 + 1] = kick + 0.9f * bed;
    }
    float pk = 0;
    for (float v : music) pk = std::max(pk, std::fabs(v));
    for (float& v : music) v *= 1.41f / pk;   // +3 dBFS
    auto run = [&](int guard, float& guardDb) {
        PlaybackParams q = p;
        q.clipGuard = guard;
        PlaybackChain ch;
        ch.prepare(fs, 2);
        ch.setParams(q);
        std::vector<float> x = music;
        float worst = 0;
        for (int i = 0; i < n; i += 480) {
            ch.process(x.data() + (size_t)i * 2, std::min(480, n - i));
            worst = std::min(worst, ch.guardDb());
        }
        guardDb = worst;
        return x;
    };
    float offDb = 0, onDb = 0;
    const auto off = run(0, offDb);
    const auto on = run(1, onDb);
    CHECK(offDb == 0.0f, "guard off: never turns anything down (%.2f dB)", offDb);
    // Level of the kicks, on vs off.
    double eOff = 0, eOn = 0;
    for (size_t i = 0; i < off.size(); ++i) eOff += (double)off[i] * off[i], eOn += (double)on[i] * on[i];
    const double lossDb = 10.0 * std::log10(eOn / eOff);
    std::printf("  guard on: up to %.1f dB of gain riding, %.2f dB quieter overall\n", onDb, lossDb);
    CHECK(onDb < -0.5f, "guard on: overs in the music make it ride the whole mix: %.2f dB", onDb);

    // The mode's enhancer has its own output guard: it follows the same switch.
    PlaybackParams m = p;
    m.mode.enabled = 1;
    m.mode.enhance.enabled = 1;
    m.mode.enhance.width = 2.0f;
    PlaybackChain ch;
    ch.prepare(fs, 2);
    ch.setParams(m);
    std::vector<float> x = music;
    runChain(ch, x, 480);
    float over = 0;
    for (float v : x) over = std::max(over, std::fabs(v));
    CHECK(over > 1.0f, "guard off: the enhancer doesn't limit either (peak %.2f)", over);
    m.clipGuard = 1;
    ch.setParams(m);
    x = music;
    runChain(ch, x, 480);
    over = 0;
    for (float v : x) over = std::max(over, std::fabs(v));
    CHECK(over <= 1.0f, "guard on: nothing goes over (peak %.3f)", over);
}

// Sine amplitude (exact DFT bin when f * n / fs is an integer).
static double sineAmp(const float* x, int stride, int n, double f, double fs, long long t0) {
    double s = 0, c = 0;
    for (int i = 0; i < n; ++i) {
        const double ph = 2 * kPi * f * (double)(t0 + i) / fs;
        s += x[(size_t)i * stride] * std::sin(ph), c += x[(size_t)i * stride] * std::cos(ph);
    }
    return 2 * std::hypot(s, c) / n;
}

static void testSineThroughPeak() {
    std::printf("sine through a peak band vs responseDb\n");
    PlaybackParams p;
    p.preampDb = -6;
    p.numBands = 2;
    parseBand("on peak 1000 Hz 6 dB Q 1.4", p.bands[0]);
    parseBand("on highshelf 6000 Hz -4 dB Q 0.7 corner ch R", p.bands[1]);
    const double fs = 48000;
    for (double f : {100.0, 700.0, 1000.0, 1500.0, 8000.0}) {
        PlaybackChain ch;
        ch.prepare(fs, 2);
        ch.setParams(p);
        const int settle = 9600, n = 48000;
        std::vector<float> x((size_t)(settle + n) * 2);
        for (int i = 0; i < settle + n; ++i) x[(size_t)i * 2] = x[(size_t)i * 2 + 1] = 0.25f * (float)std::sin(2 * kPi * f * i / fs);
        runChain(ch, x);
        for (int c = 0; c < 2; ++c) {
            const double got = 20 * std::log10(sineAmp(x.data() + (size_t)settle * 2 + c, 2, n, f, fs, settle) / 0.25);
            const double want = PlaybackChain::responseDb(p, fs, f, c);
            CHECK(near(got, want, 0.005), "%.0f Hz ch %d: %.4f dB vs responseDb %.4f", f, c, got, want);
        }
    }
}

// ---------------------------------------------------------------- vs. measured Equalizer APO

static void testVsMeasuredEapo() {
    std::printf("IA500 vs. Equalizer APO 1.4.2 measurement (tests/fixtures/eapo_ia500_response.csv)\n");
    EqImportResult r;
    importPeace(readText(fixture("ia500.peace")), r);
    const PlaybackParams& p = r.params;
    std::ifstream in(fixture("eapo_ia500_response.csv"));
    CHECK(in.good(), "fixture missing");
    const double fs = 48000, ampL = 0.5, ampR = 0.25;
    struct Row {
        double f, l, r;
    };
    std::vector<Row> rows;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#' || !std::isdigit((unsigned char)line[0])) continue;
        Row row;
        if (std::sscanf(line.c_str(), "%lf,%lf,%lf", &row.f, &row.l, &row.r) == 3) rows.push_back(row);
    }
    CHECK(rows.size() > 100, "%d rows", (int)rows.size());
    // Swap: output L carries the input R (amplitude ampR), output R the input L.
    double worst = 0, worstF = 0;
    for (const Row& row : rows) {
        const double l = 20 * std::log10(p.swapLR ? ampR : ampL) + PlaybackChain::responseDb(p, fs, row.f, 0);
        const double rr = 20 * std::log10(p.swapLR ? ampL : ampR) + PlaybackChain::responseDb(p, fs, row.f, 1);
        for (double d : {std::fabs(l - row.l), std::fabs(rr - row.r)})
            if (d > worst) worst = d, worstF = row.f;
    }
    std::printf("  responseDb vs. EAPO: max deviation %.4f dB (at %.0f Hz), 20 Hz - 20 kHz\n", worst, worstF);
    CHECK(worst < 0.05, "max deviation %.4f dB at %.0f Hz", worst, worstF);

    // The full chain (channel ops + gains + EQ + guard) on the same stimulus, every 5th row.
    PlaybackChain ch;
    ch.prepare(fs, 2);
    ch.setParams(p);
    const int settle = 12000, n = 48000;
    double worstChain = 0;
    for (size_t k = 0; k < rows.size(); k += 5) {
        const double f = rows[k].f;
        ch.reset();
        std::vector<float> x((size_t)(settle + n) * 2);
        for (int i = 0; i < settle + n; ++i) {
            const double s = std::sin(2 * kPi * f * i / fs);
            x[(size_t)i * 2] = (float)(ampL * s), x[(size_t)i * 2 + 1] = (float)(ampR * s);
        }
        runChain(ch, x, 480);
        const double l = 20 * std::log10(sineAmp(x.data() + (size_t)settle * 2, 2, n, f, fs, settle));
        const double rr = 20 * std::log10(sineAmp(x.data() + (size_t)settle * 2 + 1, 2, n, f, fs, settle));
        worstChain = std::max({worstChain, std::fabs(l - rows[k].l), std::fabs(rr - rows[k].r)});
    }
    std::printf("  PlaybackChain::process vs. EAPO: max deviation %.4f dB\n", worstChain);
    CHECK(worstChain < 0.05, "chain max deviation %.4f dB", worstChain);
}

static void testPresetFile() {
    std::printf("preset presets/playback/Samsung IA500 IEM.ini\n");
    const std::string text = readText(std::string(GIB_SOURCE_DIR) + "/presets/playback/Samsung IA500 IEM.ini");
    CHECK(!text.empty(), "preset missing");
    CHECK(text.find("preset.name = ") != std::string::npos && text.find("preset.category = playback") != std::string::npos, "header");
    PlaybackParams p = defaultPlaybackParams();
    std::string err;
    CHECK(deserializePlayback(text, p, &err), "deserialize: %s", err.c_str());
    EqImportResult r;
    importPeace(readText(fixture("ia500.peace")), r);
    CHECK(serializePlayback(p) == serializePlayback(r.params), "preset differs from the import");

    // factory modes: each one loads, is a mode layer only, and leaves headroom for its boosts
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(std::string(GIB_SOURCE_DIR) + "/presets/playback-modes")) {
        const std::string name = e.path().filename().string(), t = readText(e.path().string());
        PlaybackParams q = defaultPlaybackParams();
        CHECK(deserializePlayback(t, q, &err), "%s: %s", name.c_str(), err.c_str());
        CHECK(q.mode.enabled && q.mode.numBands > 0 && q.numBands == 0 && t.find("pb.") == std::string::npos, "%s: must be a mode layer only", name.c_str());
        CHECK(t.find("preset.name = ") != std::string::npos && t.find("preset.order = ") != std::string::npos, "%s: header", name.c_str());
        float peak = -100.0f;
        for (double f = 20.0; f < 20000.0; f *= 1.05) peak = std::max(peak, PlaybackChain::responseDb(q, 48000, f, 0, kPbModeLayer));
        CHECK(peak < 1.5f, "%s: mode boosts %.1f dB above unity (lower pbm.gain)", name.c_str(), peak);
        ++n;
    }
    CHECK(n >= 6, "only %d factory modes", n);
}

// ---- the mode layer (gaming, music, ...) on top of a base EQ
static void testModeLayer() {
    std::printf("mode layer on top of the base\n");
    EqImportResult ia;
    std::string err;
    CHECK(importPeace(readText(fixture("ia500.peace")), ia, &err), "peace: %s", err.c_str());
    PlaybackParams p = ia.params;
    PbMode m;
    m.enabled = 1;
    m.gainDb = -2.0f;
    m.numBands = 2;
    m.bands[0].on = 1, m.bands[0].type = (int32_t)PbType::Peak, m.bands[0].freqHz = 3000.0f, m.bands[0].gainDb = 4.0f, m.bands[0].q = 1.0f;
    m.bands[1].on = 1, m.bands[1].type = (int32_t)PbType::LowShelf, m.bands[1].freqHz = 80.0f, m.bands[1].gainDb = -3.0f, m.bands[1].q = 0.707f;
    p.mode = m;

    // response = base + mode, and the mode vanishes when it's off
    for (const double f : {50.0, 300.0, 3000.0, 9000.0}) {
        const float all = PlaybackChain::responseDb(p, 48000, f, 0), base = PlaybackChain::responseDb(p, 48000, f, 0, kPbBase),
                    mode = PlaybackChain::responseDb(p, 48000, f, 0, kPbModeLayer);
        CHECK(near(all, base + mode, 1e-3), "%.0f Hz: total %.3f != base %.3f + mode %.3f", f, all, base, mode);
        PlaybackParams off = p;
        off.mode.enabled = 0;
        CHECK(near(PlaybackChain::responseDb(off, 48000, f, 0), base, 1e-4), "%.0f Hz: mode off should leave the base", f);
    }
    // text: sections, round trip, and loading one part leaves the other alone
    const std::string baseText = serializePlayback(p, kPbBase), modeText = serializePlayback(p, kPbModeLayer);
    CHECK(baseText.find("pbm.") == std::string::npos && modeText.find("pb.band") == std::string::npos, "sections must not mix");
    PlaybackParams q = defaultPlaybackParams();
    CHECK(deserializePlayback(serializePlayback(p), q, &err), "round trip: %s", err.c_str());
    CHECK(serializePlayback(q) == serializePlayback(p), "round trip differs");
    PlaybackParams r = p;
    r.mode = PbMode{};
    CHECK(deserializePlayback(modeText, r, &err) && serializePlayback(r) == serializePlayback(p), "loading a mode keeps the base");
    PlaybackParams t = defaultPlaybackParams();
    t.mode = m;
    CHECK(deserializePlayback(baseText, t, &err) && serializePlayback(t) == serializePlayback(p), "loading a base keeps the mode");

    // switching the mode keeps the base filters' state: a unity (0 dB) mode band leaves the
    // stream continuous, sample for sample
    PlaybackParams u = ia.params;
    u.mode.numBands = 1;
    u.mode.bands[0].on = 1, u.mode.bands[0].type = (int32_t)PbType::Peak, u.mode.bands[0].freqHz = 1000.0f, u.mode.bands[0].gainDb = 0.0f, u.mode.bands[0].q = 1.0f;
    PlaybackChain a, b;
    a.prepare(48000, 2), b.prepare(48000, 2);
    a.setParams(u), b.setParams(u);
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> d(-0.4f, 0.4f);
    std::vector<float> x(9600), y;
    for (auto& v : x) v = d(rng);
    y = x;
    runChain(a, x, 480);   // a: mode off all the way
    for (int i = 0; i < 9600; i += 480) {   // b: mode toggles every block
        u.mode.enabled = (i / 480) & 1;
        b.setParams(u);
        b.process(y.data() + i, 240);
    }
    float maxDiff = 0.0f;
    for (size_t i = 0; i < x.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(x[i] - y[i]));
    CHECK(maxDiff < 1e-4f, "toggling the mode disturbed the base (max diff %g)", maxDiff);
}

// ---- latency: the playback EQ must add nothing. In place, sample by sample, no lookahead.
static PlaybackParams worstCase() {   // 24 active bands on every channel, preamp, trims, guard
    PlaybackParams p;
    p.numBands = kPbBands;
    for (int i = 0; i < kPbBands; ++i) {
        PbBand& b = p.bands[i];
        b.on = 1;
        b.type = (int32_t)(i % 3 == 0 ? PbType::LowShelf : i % 3 == 1 ? PbType::Peak : PbType::HighShelf);
        b.freqHz = 30.0f * std::pow(2.0f, (float)i * 0.4f);
        b.gainDb = (i % 2 ? 4.0f : -3.0f);
        b.q = 1.2f;
        b.channelMask = 0;
    }
    p.preampDb = -6.0f;
    p.channelGainDb[1] = 1.0f;
    p.clipGuard = 1;
    return p;
}

static void testLatency() {
    std::printf("latency: playback EQ adds no delay\n");
    EqImportResult ia;
    std::string err;
    CHECK(importPeace(readText(fixture("ia500.peace")), ia, &err), "peace: %s", err.c_str());
    PlaybackParams iaFootsteps = ia.params;   // the base + a mode with every enhancer stage on
    CHECK(deserializePlayback(readText(std::string(GIB_SOURCE_DIR) + "/presets/playback-modes/Gaming - Footsteps.ini"), iaFootsteps, &err) &&
              iaFootsteps.mode.enabled && iaFootsteps.mode.enhance.enabled,
          "Footsteps mode: %s", err.c_str());
    PlaybackParams worstMode = worstCase();
    worstMode.mode = iaFootsteps.mode;
    worstMode.mode.enhance.spkRoom = 1.0f;
    const struct { const char* name; PlaybackParams p; } cases[] = {
        {"IA500 preset", ia.params}, {"IA500 + Footsteps", iaFootsteps}, {"24 bands + guard", worstCase()}, {"worst + mode + room", worstMode}};
    for (const auto& c : cases) {
        for (const int C : {2, 8}) {
            PlaybackChain ch;
            ch.prepare(48000, C);
            ch.setParams(c.p);
            ch.reset();
            // 1. impulse in sample 0 -> output already in sample 0 (nothing buffered)
            std::vector<float> x((size_t)4800 * C, 0.0f);
            for (int k = 0; k < C; ++k) x[(size_t)k] = 0.25f;
            runChain(ch, x, 480);
            double e = 0.0, et = 0.0;
            for (int i = 0; i < 4800; ++i) e += (double)x[(size_t)i * C] * x[(size_t)i * C], et += (double)i * x[(size_t)i * C] * x[(size_t)i * C];
            CHECK(std::fabs(x[0]) > 0.01f, "%s, %d ch: impulse must come out in the same sample (got %g)", c.name, C, x[0]);
            std::printf("  %-18s %d ch: first output sample %.3f, energy centroid %.2f samples (filter phase, not buffering)\n", c.name, C,
                        x[0], et / std::max(e, 1e-30));

            // 2. block size changes nothing: 1-frame blocks == 480-frame blocks, bit for bit
            std::mt19937 rng(7);
            std::uniform_real_distribution<float> u(-0.9f, 0.9f);
            std::vector<float> a((size_t)48000 * C);
            for (auto& v : a) v = u(rng);
            std::vector<float> b = a, d = a;
            ch.reset();
            runChain(ch, a, 480);
            ch.reset();
            runChain(ch, b, 1);
            ch.reset();
            runChain(ch, d, 137);
            CHECK(a == b && a == d, "%s, %d ch: output depends on the block size (internal buffering?)", c.name, C);
        }
    }
    // 3. CPU: one engine period (10 ms) at 48 kHz, worst case
    for (const int C : {2, 8}) {
        PlaybackChain ch;
        ch.prepare(48000, C);
        PlaybackParams w = worstCase();
        w.mode = worstMode.mode;   // every enhancer stage too
        ch.setParams(w);
        ch.reset();
        std::vector<float> buf((size_t)480 * C);
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> u(-0.5f, 0.5f);
        for (auto& v : buf) v = u(rng);
        const int blocks = 3000;   // 30 s of audio
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < blocks; ++i) {
            ch.process(buf.data(), 480);
            for (auto& v : buf) v *= 0.999f;   // keep the data moving
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double usPerBlock = s * 1e6 / blocks, pct = 100.0 * s / (blocks * 0.010);
        std::printf("  worst case, %d ch: %.1f us per 10 ms period (%.2f%% of one core)\n", C, usPerBlock, pct);
        // 36 bands on every channel + every enhancer stage: the extreme. Stereo is the real case.
        const double limit = C <= 2 ? 3.0 : 8.0;
        CHECK(pct < limit, "%d ch: %.2f%% of a core is too much for the audio engine thread (limit %.0f%%)", C, pct, limit);
    }
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--import") {   // helper: print the pb.* keys of an imported file
        EqImportResult r;
        std::string err;
        const std::string a = argv[2];
        if (!importEqFile(std::wstring(a.begin(), a.end()), r, &err)) return std::printf("error: %s\n", err.c_str()), 1;
        for (const auto& w : r.warnings) std::printf("# warning: %s\n", w.c_str());
        std::printf("%s", serializePlayback(r.params).c_str());
        return 0;
    }
    testEapoFilterMath();
    testTextFormat();
    testParseBand();
    testImportIa500();
    testImportEapoMisc();
    testImportPeaceMisc();
    testChainOps();
    testClipGuard();
    testGuardOffByDefault();
    testSineThroughPeak();
    testVsMeasuredEapo();
    testPresetFile();
    testModeLayer();
    testLatency();
    std::printf(g_fail ? "\n%d FAILURE(S)\n" : "\nall tests passed\n", g_fail);
    return g_fail;
}
