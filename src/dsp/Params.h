// gibAudio - parameter structs.
// Plain-old-data only: these live in shared memory (APO <-> UI) and get copied
// wholesale under a seqlock, so no pointers, no std:: containers, fixed sizes.
#pragma once
#include <cstdint>

namespace gib {

constexpr uint32_t kParamsSchema = 5;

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
    // ...and below the floor quiet sounds (room noise, breaths, far-off sounds) are
    // turned DOWN: a gentle expander, belowRatio:1 (1 = off), at most belowRangeDb.
    float belowRatio = 2.0f;
    float belowRangeDb = 12.0f;
};

// Learned-profile spectral noise reducer (STFT, see Denoiser.h). The noise profile
// is stored per band (log-spaced, ~1/3 octave), independent of the FFT size.
constexpr int kDenoiseBands = 32;
inline constexpr float kDenoiseBandHz[kDenoiseBands] = {
    50,   61,   74,   89,   108,  131,  159,  193,  234,  284,  345,  418,  507,  616,  747,  906,
    1099, 1334, 1618, 1963, 2382, 2890, 3506, 4253, 5160, 6260, 7595, 9214, 11178, 13561, 16453, 19961};

struct DenoiseParams {
    int32_t enabled = 0;
    float reductionDb = 10.0f;    // most a noise-only frequency is turned down
    float marginDb = 3.0f;        // sensitivity: treat everything up to this far above the learned noise as noise
    float attackMs = 2.0f;        // how fast a frequency opens when voice appears in it
    float releaseMs = 40.0f;      // how fast it is turned back down after the voice leaves it
    int32_t quality = 1;          // 0 = fast (256-point FFT, ~5 ms), 1 = quality (512, ~11 ms)
    int32_t learned = 0;          // 0 = no profile yet (module does nothing)
    float floorDb[kDenoiseBands] = {-90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90, -90};
};

// AI noise removal (RNNoise, see AiDenoise.h): after the gate, ~30 ms latency while on.
struct AiDenoiseParams {
    int32_t enabled = 0;
    float strength = 1.0f;        // 0..1: mix of the cleaned and the original voice (1 = fully cleaned)
    float reserved[2] = {};
};
// Distortion styles of the Drive module. Values are stored in presets and settings:
// never renumber, only append. Names, families and descriptions: satStyleInfo() in Saturator.h.
enum class SatStyle : int32_t {
    WarmTube = 0, Tape, TubeDrive, SoftClip, HardClip, Foldback,   // 0-5: the original six
    CleanTube, BrokenTube, WarmTape, WornTape, SoftIron, HeavyIron,
    CleanAmp, CrunchAmp, LeadAmp, Fuzz, DiodeClip,
    HalfRectify, Octave, Exciter,
    BitCrush, RateCrush, Radio, Telephone, Megaphone, BrokenSpeaker, Robot,
    Count
};

// What the LFO and the envelope follower can move, per band.
enum SatModTarget : int32_t { kSatModDrive = 0, kSatModTone, kSatModMix, kSatModLevel, kSatModTargets };
enum class SatLfoShape : int32_t { Sine = 0, Triangle, Square, Random, Count };

struct SatBand {
    int32_t style = (int32_t)SatStyle::WarmTube;
    float driveDb = 6.0f;
    float bias = 0.0f;            // -1..1 asymmetry -> even harmonics
    float mix = 1.0f;             // 0..1
    float outputDb = 0.0f;
    int32_t enabled = 1;          // disabled band passes clean (still split/summed)
    float tone = 0.0f;            // -1..1 tilt after the shaper: dark .. bright (+-6 dB around the band's centre)
    float dynamics = 0.0f;        // -1..1: <0 drive follows the level (quiet stays clean), >0 drive works against it (evens out)
    float feedback = 0.0f;        // 0..1: shaped signal fed back into the drive stage (a tuned resonance)
    float feedbackHz = 400.0f;    // 40..4000: pitch of that resonance
    float lfoDepth[kSatModTargets] = {0.0f, 0.0f, 0.0f, 0.0f};   // -1..1 each: drive +-18 dB, tone +-1, mix +-100 %, level +-12 dB
    float envDepth[kSatModTargets] = {0.0f, 0.0f, 0.0f, 0.0f};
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
    // Modulation sources (one of each for the whole module; depths are per band).
    float lfoRateHz = 2.0f;       // 0.05..20
    int32_t lfoShape = (int32_t)SatLfoShape::Sine;
    float envAttackMs = 10.0f;    // envelope follower of the module's input level
    float envReleaseMs = 150.0f;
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
    AiDenoiseParams ai;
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
