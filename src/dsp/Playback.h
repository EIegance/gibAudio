// gibAudio - playback (output device) processing: a Peace / Equalizer APO
// replacement for headphones, earbuds and speakers.
//
//   channel ops (swap / mono / balance) -> preamp + per-channel trim
//   -> up to 24 parametric bands (each on all or selected channels) -> clip guard
//
// Works on interleaved float frames with 1..8 channels in place (what an APO gets).
// Zero latency; the optional clip guard (off by default, as in Equalizer APO / Peace) is a
// stereo-linked peak limiter with instant attack that only acts when the signal would
// otherwise clip. On loud, bass-heavy music it rides the level of the whole mix, which
// sounds quieter and pumps, so it is opt-in. It also switches the enhancer's output guard.
#pragma once
#include "dsp/Biquad.h"
#include "dsp/Enhance.h"
#include <cstdint>
#include <string>

namespace gib {

constexpr int kPbBands = 24;
constexpr int kPbModeBands = 12;   // bands in the mode layer (gaming, music, ...)
constexpr int kPbMaxCh = 8;   // L R C SUB RL RR SL SR (WAVEFORMATEXTENSIBLE order)

enum class PbType : int32_t { Peak = 0, LowShelf, HighShelf, LowPass, HighPass, BandPass, Notch, AllPass, Count };

struct PbBand {
    int32_t on = 0;
    int32_t type = (int32_t)PbType::Peak;
    float freqHz = 1000.0f;
    float gainDb = 0.0f;           // peak and shelves
    float q = 0.7071f;
    float slopeDb = 0.0f;          // shelves: > 0 = shelf slope in dB/octave (Equalizer APO "LSC 12 dB") instead of Q
    int32_t channelMask = 0;       // 0 = all channels, else bit i = channel i
    // Equalizer APO compatibility (see pbBandCoeffs):
    int32_t corner = 0;            // shelves: freqHz is the corner frequency (EAPO "LS"/"HS" with Q or slope), not the centre
    float bwOct = 0.0f;            // non-shelves: > 0 = bandwidth in octaves (EAPO "BW Oct"), used instead of q
};

// The mode layer: sits on top of the base (the device correction, e.g. an earbud EQ)
// and can be switched without touching it. Same zero-latency filters, run after the
// base bands.
struct PbMode {
    int32_t enabled = 0;
    float gainDb = 0.0f;                  // added to the preamp while the mode is on
    int32_t numBands = 0;
    PbBand bands[kPbModeBands];
    EnhanceParams enhance;                // virtual speakers, footsteps, leveler, width (pbm.enh.*)
};

struct PlaybackParams {
    int32_t enabled = 1;
    float preampDb = 0.0f;
    float channelGainDb[kPbMaxCh] = {};   // per-channel trim after the channel ops
    int32_t swapLR = 0;
    int32_t mono = 0;                     // L and R both get (L+R)/2
    float balance = 0.0f;                 // -1 (left only) .. +1 (right only), constant-power-ish
    int32_t numBands = 0;
    PbBand bands[kPbBands];
    int32_t clipGuard = 0;
    float ceilingDb = -0.3f;
    PbMode mode;                          // optional layer on top (pbm.* keys)
};

// Which parts serializePlayback writes: the base (pb.*), the mode layer (pbm.*), or both.
enum PbSection : int { kPbBase = 1, kPbModeLayer = 2, kPbAll = 3 };

PlaybackParams defaultPlaybackParams();

const char* pbTypeName(PbType t);         // "peak", "lowshelf", ...
const char* pbChannelName(int ch);        // "L", "R", "C", "SUB", "RL", "RR", "SL", "SR"

// Text form ("pb.*" keys, one readable line per band), used for presets and settings:
//   pb.band3 = on peak 791 Hz 2.4 dB Q 1.277 ch all
//   pb.band1 = on lowshelf 28 Hz 2.5 dB slope 0.917 ch all
std::string serializePlayback(const PlaybackParams& p, int sections = kPbAll);
// Applies the pb.* keys found in text over p. Returns false and fills *error on a
// malformed value (unknown keys are ignored).
bool deserializePlayback(const std::string& text, PlaybackParams& p, std::string* error = nullptr);
std::string formatBand(const PbBand& b);
bool parseBand(const std::string& s, PbBand& b);

BiquadCoeffs pbBandCoeffs(const PbBand& b, double fs);

class PlaybackChain {
public:
    void prepare(double fs, int channels);
    void reset();
    void setParams(const PlaybackParams& p);
    void process(float* interleaved, int frames);

    // Magnitude response (dB) of the EQ + gains on one channel, excluding channel ops and the
    // guard. `sections` picks base and/or mode layer (the mode only counts while enabled).
    static float responseDb(const PlaybackParams& p, double fs, double f, int channel, int sections = kPbAll);

    int channels() const { return ch_; }
    float peakInDb(int c) const { return peakIn_[c]; }
    float peakOutDb(int c) const { return peakOut_[c]; }
    float guardDb() const { return guardMinDb_; }   // <= 0: how hard the clip guard worked in the last block

private:
    double fs_ = 48000.0;
    int ch_ = 2;
    PlaybackParams p_;
    int numActive_ = 0;
    int bandMask_[kPbBands + kPbModeBands] = {};   // channel mask of each active band (0 = all)
    Biquad bq_[kPbBands + kPbModeBands][kPbMaxCh];
    float gain_[kPbMaxCh] = {};
    float ceiling_ = 1.0f;
    float guardGain_ = 1.0f, guardRel_ = 0.0f;
    float peakIn_[kPbMaxCh] = {}, peakOut_[kPbMaxCh] = {};
    Enhancer enh_;                        // the mode's enhancements, after the EQ, before the guard
    float guardMinDb_ = 0.0f;
};

} // namespace gib
