// GibAudio - parameter structs.
// Plain-old-data only: these live in shared memory (APO <-> UI) and get copied
// wholesale under a seqlock, so no pointers, no std:: containers, fixed sizes.
#pragma once
#include <cstdint>

namespace gib {

constexpr uint32_t kParamsSchema = 2;

enum class ChannelMode : int32_t { MonoLeft = 0, MonoRight, MonoSum, Count };

struct InputParams {
    int32_t channelMode = (int32_t)ChannelMode::MonoLeft;
    float gainDb = 0.0f;
    int32_t invertPolarity = 0;
};

struct GateParams {
    int32_t enabled = 1;
    float thresholdDb = -48.0f;   // opens above this
    float hysteresisDb = 6.0f;    // closes below threshold - hysteresis
    float attackMs = 1.0f;
    float holdMs = 80.0f;
    float releaseMs = 150.0f;
    float rangeDb = -70.0f;       // attenuation when closed
    int32_t sidechainHpEnabled = 1;
    float sidechainHpHz = 120.0f; // ignore rumble/plosive lows when deciding to open
};

enum class EqType : int32_t { Bell = 0, LowShelf, HighShelf, LowCut, HighCut, Notch, Count };

struct EqBand {
    int32_t enabled = 0;
    int32_t type = (int32_t)EqType::Bell;
    float freq = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.707f;
    int32_t slopeDbOct = 24;      // LowCut/HighCut only: 12, 24, 36, 48
};

constexpr int kEqBands = 8;

struct EqParams {
    int32_t enabled = 1;
    EqBand bands[kEqBands];
    float outputDb = 0.0f;
};

struct CompParams {
    int32_t enabled = 1;
    float thresholdDb = -22.0f;
    float ratio = 3.0f;
    float kneeDb = 6.0f;
    float attackMs = 5.0f;
    float releaseMs = 90.0f;
    float makeupDb = 0.0f;
    int32_t autoMakeup = 1;
    float mix = 1.0f;             // 0..1 (parallel compression)

    // Leveler (upward compression): lifts quiet speech toward upThresholdDb, but
    // never boosts anything below floorDb (background noise stays where it is).
    // Together with the downward section this evens speech into a user-defined window.
    int32_t upEnabled = 0;
    float upThresholdDb = -30.0f; // signals below this get boosted toward it
    float upRatio = 2.0f;         // 2 = halve the distance to upThresholdDb
    float maxBoostDb = 12.0f;
    float floorDb = -50.0f;       // below this: no boost (6 dB fade-out under it)
    float detectorMs = 10.0f;     // level detector release; larger = smoother, slower
};

// Learned-profile noise reducer: a 10-band dynamic EQ (zero latency) that turns
// down bands sitting near the room's noise floor, leaving bands with voice alone.
constexpr int kDenoiseBands = 10;
inline constexpr float kDenoiseBandHz[kDenoiseBands] = {63, 125, 250, 500, 1000, 2000, 4000, 7000, 10500, 15000};

struct DenoiseParams {
    int32_t enabled = 0;
    float reductionDb = 10.0f;    // max attenuation of a band that's at the noise floor
    float marginDb = 6.0f;        // bands this far above their floor are untouched
    float attackMs = 4.0f;        // how fast a band opens when voice appears
    float releaseMs = 120.0f;     // how fast it settles back down
    int32_t learned = 0;          // 0 = no profile yet (module does nothing)
    float floorDb[kDenoiseBands] = {-90, -90, -90, -90, -90, -90, -90, -90, -90, -90};
};

enum class SatStyle : int32_t { WarmTube = 0, Tape, TubeDrive, SoftClip, HardClip, Foldback, Count };

struct SatBand {
    int32_t style = (int32_t)SatStyle::WarmTube;
    float driveDb = 6.0f;
    float bias = 0.0f;            // -1..1 asymmetry -> even harmonics
    float mix = 1.0f;             // 0..1
    float outputDb = 0.0f;
    int32_t enabled = 1;          // disabled band passes clean (still split/summed)
};

constexpr int kSatMaxBands = 6;

struct SatParams {
    int32_t enabled = 0;
    int32_t numBands = 1;         // 1..6
    float crossoverHz[kSatMaxBands - 1] = {200.0f, 800.0f, 2500.0f, 6000.0f, 12000.0f};
    SatBand bands[kSatMaxBands];
    int32_t oversampling = 1;     // 0 = off, 1 = 2x, 2 = 4x
    int32_t autoGain = 1;
    float mix = 1.0f;
    float outputDb = 0.0f;
};

struct OutputParams {
    float gainDb = 0.0f;
    int32_t softClip = 1;
};

struct VoiceParams {
    uint32_t schema = kParamsSchema;
    int32_t bypassAll = 0;
    InputParams input;
    DenoiseParams denoise;
    GateParams gate;
    EqParams eq;
    CompParams comp;
    SatParams sat;
    OutputParams output;
};

// Sensible starting point for a spoken/streamed vocal.
inline VoiceParams defaultVoiceParams() {
    VoiceParams p;
    auto& b = p.eq.bands;
    b[0] = {1, (int32_t)EqType::LowCut, 80.0f, 0.0f, 0.707f, 24};
    b[1] = {0, (int32_t)EqType::LowShelf, 180.0f, 0.0f, 0.707f, 24};
    b[2] = {0, (int32_t)EqType::Bell, 350.0f, -2.0f, 1.0f, 24};
    b[3] = {0, (int32_t)EqType::Bell, 1200.0f, 0.0f, 1.0f, 24};
    b[4] = {0, (int32_t)EqType::Bell, 3500.0f, 2.0f, 0.9f, 24};
    b[5] = {0, (int32_t)EqType::Bell, 6500.0f, -2.0f, 3.0f, 24};
    b[6] = {0, (int32_t)EqType::HighShelf, 10000.0f, 2.0f, 0.707f, 24};
    b[7] = {0, (int32_t)EqType::HighCut, 18000.0f, 0.0f, 0.707f, 12};
    p.sat.bands[0].style = (int32_t)SatStyle::Tape;
    p.sat.bands[0].driveDb = 4.0f;
    for (int i = 1; i < kSatMaxBands; ++i) p.sat.bands[i].driveDb = 3.0f;
    return p;
}

const char* toString(ChannelMode m);
const char* toString(EqType t);
const char* toString(SatStyle s);

} // namespace gib
