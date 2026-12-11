// gibAudio - playback "enhancements" for headphones (gaming first): virtual speakers,
// footstep / detail lift, blast taming, a loudness leveler and stereo width. All zero
// latency, layered on the earbud correction EQ in the playback APO.
//
// ---------------------------------------------------------------- hard rules
// * Zero added latency: every stage is causal and sample by sample (IIR filters, feed-forward
//   envelopes, no FFT blocks, no lookahead, no internal buffering). An impulse on a channel comes
//   out of that channel in the same sample. Only the crossfeed's *contralateral* path (and the
//   room reflections) are delayed, because that is what the ears hear from a speaker.
// * Output is bit-identical however the stream is cut into blocks: control-rate work (parameter
//   smoothing, coefficient updates, gain computers) runs on a fixed 16-sample grid counted from
//   reset(), not per block; everything in between is ramped per sample.
// * Real-time safe: process() never allocates, locks or throws; denormals are flushed (FTZ/DAZ for
//   the duration of process(), MXCSR restored afterwards).
// * Neutral settings are exact: a stage at its neutral value is skipped, and the whole enhancer
//   returns without touching the buffer when everything is off (and has finished ramping out).
//
// ---------------------------------------------------------------- order (and why)
//   1. stereo width      speaker feeds, before anything measures them: the dynamics then see the
//                        widened image, and the virtualizer maps that image onto virtual speakers
//                        (width > 1 also offsets the narrowing that crossfeed causes).
//   2. blast taming      first dynamics stage, so the slow leveler never sees the explosion: it
//                        would otherwise duck the quiet scene (and the footsteps) for a second
//                        afterwards. Instant attack, so the gain is already down in the first sample.
//   3. leveler           slow loudness levelling on the tamed signal; it sets the level the detail
//                        stage's absolute thresholds work on.
//   4. detail / thump    dynamic EQ after the leveler, so the leveler cannot undo the lift; its lift
//                        fades out when the band or the mix is loud, so it cannot build new blasts.
//   5. virtualizer       crossfeed + room model "the air between the speakers and the ears", which
//                        is after the amplifier chain of a real system; the dynamics act on the
//                        speaker feeds, the spatial cues are left alone by any gain riding.
//   6. output guard      linked peak limiter, instant attack, ceiling -0.01 dBFS: nothing the
//                        enhancer adds (width, lift, leveler makeup, reflections) can push the
//                        output past 0 dBFS. Only acts when a sample would otherwise go over.
//
// ---------------------------------------------------------------- algorithms
// Virtual speakers (Brown & Duda 1998 spherical-head structural model, analytic, no HRTF data):
//   head radius a = 8.75 cm, c = 343 m/s, w0 = c / a. Head shadow for incidence angle theta from
//   the ear axis: H(w, theta) = (1 + j alpha(theta) w / 2w0) / (1 + j w / 2w0), with
//   alpha(theta) = (1 + amin/2) + (1 - amin/2) cos(theta / theta_min * 180 deg), amin = 0.1,
//   theta_min = 150 deg. A speaker at azimuth phi meets the near ear at 90 - phi and the far ear at
//   90 + phi. We model the *interaural* transfer function, far ear relative to near ear, so the
//   direct path is not coloured (the correction EQ already targets the ear): the ratio of the two
//   head-shadow filters collapses to one first-order shelf,
//     Hc/Hi = (1 + j alpha_c w / 2w0) / (1 + j alpha_i w / 2w0) = rho + (1 - rho) LP(w),
//   rho = alpha_c / alpha_i (high-frequency shadow, e.g. -13.6 dB at 30 deg), LP a one-pole
//   low-pass at w0 / (pi alpha_i) Hz. The contralateral path is also delayed by the Woodworth ITD
//   (a / c)(phi + sin phi) (0.26 ms at 30 deg) with a 4-point Lagrange fractional delay.
//   Level: contralateral = k / (1 + k) * Hc/Hi, k = 0.65 * amount (bass crossfeed -3.7 dB at full);
//   direct = 1 - c rho + (c rho - c) LP, a complementary shelf chosen so that centre (L = R)
//   content sums to exactly 0 dB at all frequencies before the ITD comb, i.e. no bass build-up
//   and no dulling of centred voices.
//   Room: 7 early reflections per ear (2.9..24 ms, alternating signs, different per ear for
//   decorrelation, from both virtual speakers), band-limited 200 Hz..5 kHz, together about -8 dB
//   below the direct sound at room = 1 for in-band material; they move the image out of the head.
//   Fixed tap times: only their level is smoothed.
// Detail / footsteps: dynamic bell = x + (g - 1) * BP(x), BP a constant-0-dB-peak TPT state
//   variable band-pass at the focus frequency (Q 0.8, about 1.7 octaves), so the gain at the focus
//   is exactly g. The lift (up to +9 dB) is full while the band is quiet (-60..-38 dBFS), fades to
//   0 as the band reaches -20 dBFS, and also fades when the whole mix is loud (-20..-8 dBFS); it
//   fades in from -72 dBFS, so the noise floor is not lifted. Attack 4 ms (lift drops fast when a cue gets
//   loud), release 80 ms. The optional thump band (150 Hz, Q 1, up to +6 dB) works the same way.
//   The gain is linked over all channels (except LFE) so cue directions are kept.
// Blast taming: linked peak detector with instant attack (40 ms release). The threshold follows
//   the recent typical level: a log-domain average of the short-term power (rises with 1 s, falls
//   with 3 s, floor -50 dB) + 12 dB, clamped to -30..-10 dBFS. Above it: ratio up to 5:1, at most
//   -20 dB, applied in the same sample (no lookahead), 100 ms gain release.
// Leveler: linked mean-square level (attack 80 ms, release 500 ms) pulled toward -24 dBFS RMS with
//   strength 0.8 * amount (5:1 at full), boost at most +12 dB (fading out between -50 and -70 dBFS
//   so silence and hiss are not pumped up), cut at most -18 dB; gain attack 150 ms, release 800 ms.
// Width: mid/side, S *= width, written as L += (w-1) S, R -= (w-1) S (exact at w = 1).
//
// ---------------------------------------------------------------- channels
//   Width and the virtualizer use front L/R (channels 0 and 1) and need at least 2 channels; with
//   1 channel they are off. Blast taming, leveler and guard are linked over every channel (one gain
//   for all, so the mix balance is kept). The detail EQ runs on every channel except the LFE
//   (channel 3 when there are 6 or more channels), because footsteps behind you are in the surrounds.
#pragma once
#include <cstdint>
#include <type_traits>
#include <vector>

namespace gib {

// Lives in shared memory and is compared with memcmp: POD, 4-byte fields only, no padding.
// Every default means "off"; angle / focus only matter when their stage is on.
struct EnhanceParams {
    int32_t enabled = 0;            // master switch; 0 ramps everything out
    // 1. virtual speakers (crossfeed + room)
    float spkAmount = 0.0f;         // 0..1   0 = off
    float spkAngleDeg = 30.0f;      // 20..60 virtual speaker azimuth (10..80 accepted)
    float spkRoom = 0.0f;           // 0..1   early reflections (externalization), scaled by spkAmount
    // 2. footsteps / detail
    float detailAmount = 0.0f;      // 0..1   dynamic lift of quiet detail, up to +9 dB
    float detailFocusHz = 3000.0f;  // 1500..5000 (1000..8000 accepted)
    float detailThump = 0.0f;       // 0..1   dynamic lift of the 150 Hz thump band, up to +6 dB
    float blastTaming = 0.0f;       // 0..1   instant-attack taming of sudden loud blasts
    // 3. leveler
    float levelAmount = 0.0f;       // 0..1   loudness leveler / night mode
    // 4. stereo width
    float width = 1.0f;             // 0..2   1 = unchanged, 0 = mono
};
static_assert(std::is_trivially_copyable_v<EnhanceParams> && std::is_standard_layout_v<EnhanceParams>);
static_assert(sizeof(EnhanceParams) == 10 * 4, "EnhanceParams must have no padding");

class Enhancer {
public:
    void prepare(double fs, int channels);   // allocates; call off the audio thread
    void setParams(const EnhanceParams& p);  // values are sanitized (clamped, NaN = off); changes ramp in
    void reset();                            // clears state, jumps to the current params (no ramp)
    // The output guard (stage 6) is on unless switched off: PlaybackChain ties it to its clip guard.
    void setGuard(bool on) { guardOn_ = on; }
    void process(float* interleaved, int frames);

    static constexpr int latencySamples() { return 0; }
    int channels() const { return ch_; }
    bool idle() const { return idle_; }      // everything off and ramped out: process() is a no-op

    // Telemetry of the last block (dB): leveler gain (+ boost / - cut), detail lift, blast and
    // guard gain reduction (<= 0).
    float levelerDb() const { return telLev_; }
    float detailDb() const { return telDet_; }
    float blastDb() const { return telBlast_; }
    float guardDb() const { return telGuard_; }

private:
    struct Knobs {
        float width, spk, angle, room, det, focus, thump, blast, lev;
    };
    struct Ramp {   // linear per-sample ramp toward the value set at the last control tick
        float v = 0, t = 0, step = 0;
    };
    struct Svf {
        float ic1 = 0, ic2 = 0;
    };
    struct SvfCoef {
        float a1 = 0, a2 = 0, a3 = 0, k = 0;
    };
    struct Tap {
        uint32_t d;
        float g;
        int src;   // 0 = same side, 1 = opposite side
    };
    static constexpr int kTick = 16;
    static constexpr int kTaps = 7;
    static constexpr int kMaxCh = 8;

    void control(bool snap);
    void clearState();
    void resetBlast();
    void resetLeveler();
    void resetDetail();
    void resetVirtual();
    void updateAngle(bool snap);
    static void retarget(Ramp& r, float target, bool snap);
    static bool at(const Ramp& r, float v) { return r.v == v && r.t == v; }

    double fs_ = 48000.0;
    int ch_ = 2, lfe_ = -1;
    float invCh_ = 0.5f;
    uint32_t n_ = 0;   // sample counter (control ticks); wraps harmlessly (2^32 % 16 == 0)
    bool idle_ = true;
    Knobs tgt_{1.0f, 0.0f, 30.0f, 0.0f, 0.0f, 3000.0f, 0.0f, 0.0f, 0.0f}, cur_ = tgt_;

    // per-tick / per-sample coefficients
    float kParam_ = 0;
    float kRefUp_ = 0, kRefDn_ = 0, kLAtt_ = 0, kLRel_ = 0, kDAtt_ = 0, kDRel_ = 0;
    float kSp_ = 0, kPkRel_ = 0, kBRel_ = 0, kLUp_ = 0, kLDn_ = 0, kEbAtt_ = 0, kEbRel_ = 0, kWbAtt_ = 0, kWbRel_ = 0, kGRel_ = 0;
    float roomHpG_ = 0, roomLpG_ = 0;

    bool actW_ = false, actB_ = false, actL_ = false, actD_ = false, actV_ = false, actG_ = false, actRoom_ = false;
    bool guardOn_ = true;

    // 1. width
    Ramp wR_;
    // 2. blast
    float sp_ = 0, refDb_ = -30, pk_ = 0, gB_ = 1, thLin_ = 1;
    Ramp bEx_, bFloor_;
    // 3. leveler
    float lEnv_ = 0, lGainDb_ = 0;
    Ramp lG_;
    // 4. detail
    SvfCoef cF_, cT_;
    float cFHz_ = -1;
    Svf sF_[kMaxCh], sT_[kMaxCh];
    float eBand_ = 0, eThump_ = 0, eWb_ = 0, dGainDb_ = 0, tGainDb_ = 0;
    Ramp dG_, tG_;
    // 5. virtual speakers
    std::vector<float> dl_[2];
    uint32_t mask_ = 0, w_ = 0;
    Tap taps_[2][kTaps] = {};
    float lastAngle_ = -1, hsG_ = 0, rhoT_ = 1, itdT_ = 1;
    Ramp vItd_, vRho_, vC_, vRoom_;
    float lpD_[2] = {}, lpC_[2] = {}, rHp_[2] = {}, rLp_[2] = {};
    // 6. guard
    float gG_ = 1;

    float telLev_ = 0, telDet_ = 0, telBlast_ = 0, telGuard_ = 0;
};

} // namespace gib
