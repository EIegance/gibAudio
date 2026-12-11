#include "dsp/Enhance.h"
#include "dsp/DspCommon.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gib {

namespace {
constexpr float kHeadRadius = 0.0875f;   // m
constexpr float kSoundSpeed = 343.0f;    // m/s
constexpr float kXfeedMax = 0.65f;       // contralateral / direct bass level at amount 1 (-3.7 dB)
constexpr float kRoomMax = 0.5f;
constexpr float kCeiling = 0.999f;       // output guard, -0.009 dBFS
constexpr float kLevTargetDb = -24.0f;
constexpr float kDetailMaxDb = 9.0f, kThumpMaxDb = 6.0f, kThumpHz = 150.0f;
constexpr float kFocusQ = 0.8f, kThumpQ = 1.0f;
constexpr float kMaxDelayMs = 26.0f;

// Early reflections per ear: (ms, gain, from the same-side (0) or opposite (1) virtual speaker).
struct TapDef {
    float ms, g;
    int src;
};
constexpr TapDef kTapDefs[2][7] = {
    {{2.9f, 0.50f, 0}, {4.3f, 0.40f, 1}, {6.7f, -0.33f, 0}, {9.4f, 0.28f, 1}, {13.1f, -0.22f, 0}, {17.8f, 0.18f, 1}, {23.3f, -0.14f, 0}},
    {{3.2f, 0.50f, 0}, {4.0f, 0.40f, 1}, {7.1f, -0.33f, 0}, {8.9f, 0.28f, 1}, {13.8f, -0.22f, 0}, {17.1f, 0.18f, 1}, {24.1f, -0.14f, 0}},
};

// Per-sample one-pole coefficient (increment form: e += (x - e) * k).
float perSample(float ms, double fs) { return (float)(1.0 - std::exp(-1.0 / (0.001 * ms * fs))); }
float perTick(float ms, double fs, int n) { return (float)(1.0 - std::exp(-(double)n / (0.001 * ms * fs))); }
float powDb(float p) { return 10.0f * std::log10(p + 1e-12f); }
float dbPow(float db) { return std::pow(10.0f, db * 0.1f); }

float onePoleG(double fs, double fc) {
    const double g = std::tan(kPi * std::min(fc, 0.45 * fs) / fs);
    return (float)(g / (1.0 + g));
}
inline float lp1(float& s, float G, float x) {   // TPT one-pole low-pass, zero-delay (b0 = G)
    const float v = (x - s) * G;
    const float y = v + s;
    s = y + v;
    return y;
}

void svfDesign(float& a1, float& a2, float& a3, float& k, double fs, double f, double q) {
    const double g = std::tan(kPi * std::clamp(f, 10.0, 0.45 * fs) / fs), kk = 1.0 / q;
    const double A1 = 1.0 / (1.0 + g * (g + kk));
    a1 = (float)A1, a2 = (float)(g * A1), a3 = (float)(g * g * A1), k = (float)kk;
}

// Brown-Duda head-shadow alpha for incidence angle theta (deg) from the ear axis.
double bdAlpha(double thetaDeg) {
    const double amin = 0.1, thetaMin = 150.0;
    return (1.0 + amin / 2) + (1.0 - amin / 2) * std::cos(thetaDeg / thetaMin * kPi);
}

float finiteOr(float v, float def) { return std::isfinite(v) ? v : def; }
} // namespace

// ---------------------------------------------------------------- setup

void Enhancer::prepare(double fs, int channels) {
    fs_ = std::clamp(std::isfinite(fs) ? fs : 48000.0, 8000.0, 384000.0);
    ch_ = std::clamp(channels, 1, kMaxCh);
    lfe_ = ch_ >= 6 ? 3 : -1;
    invCh_ = 1.0f / (float)ch_;

    kParam_ = perTick(40.0f, fs_, kTick);
    kRefUp_ = perTick(1000.0f, fs_, kTick), kRefDn_ = perTick(3000.0f, fs_, kTick);
    kLAtt_ = perTick(150.0f, fs_, kTick), kLRel_ = perTick(800.0f, fs_, kTick);
    kDAtt_ = perTick(4.0f, fs_, kTick), kDRel_ = perTick(80.0f, fs_, kTick);
    kSp_ = perSample(50.0f, fs_);
    kPkRel_ = 1.0f - perSample(40.0f, fs_);
    kBRel_ = 1.0f - perSample(100.0f, fs_);
    kLUp_ = perSample(80.0f, fs_), kLDn_ = perSample(500.0f, fs_);
    kEbAtt_ = perSample(5.0f, fs_), kEbRel_ = perSample(80.0f, fs_);
    kWbAtt_ = perSample(5.0f, fs_), kWbRel_ = perSample(150.0f, fs_);
    kGRel_ = 1.0f - perSample(60.0f, fs_);
    roomHpG_ = onePoleG(fs_, 200.0), roomLpG_ = onePoleG(fs_, 5000.0);
    svfDesign(cT_.a1, cT_.a2, cT_.a3, cT_.k, fs_, kThumpHz, kThumpQ);

    // Delay lines: the longest reflection plus the largest ITD and interpolator taps.
    const double need = kMaxDelayMs * 0.001 * fs_ + 8.0;
    uint32_t size = 64;
    while (size < need) size <<= 1;
    for (auto& d : dl_) d.assign(size, 0.0f);
    mask_ = size - 1;
    for (int e = 0; e < 2; ++e)
        for (int i = 0; i < kTaps; ++i) {
            const TapDef& t = kTapDefs[e][i];
            taps_[e][i] = {(uint32_t)std::lround(t.ms * 0.001 * fs_), t.g, t.src};
        }
    lastAngle_ = -1.0f;
    cFHz_ = -1.0f;
    reset();
}

void Enhancer::setParams(const EnhanceParams& p) {
    Knobs t;
    const bool on = p.enabled != 0;
    t.width = on ? std::clamp(finiteOr(p.width, 1.0f), 0.0f, 2.0f) : 1.0f;
    t.spk = on ? std::clamp(finiteOr(p.spkAmount, 0.0f), 0.0f, 1.0f) : 0.0f;
    t.angle = std::clamp(finiteOr(p.spkAngleDeg, 30.0f), 10.0f, 80.0f);
    t.room = on ? std::clamp(finiteOr(p.spkRoom, 0.0f), 0.0f, 1.0f) : 0.0f;
    t.det = on ? std::clamp(finiteOr(p.detailAmount, 0.0f), 0.0f, 1.0f) : 0.0f;
    t.focus = std::clamp(finiteOr(p.detailFocusHz, 3000.0f), 1000.0f, 8000.0f);
    t.thump = on ? std::clamp(finiteOr(p.detailThump, 0.0f), 0.0f, 1.0f) : 0.0f;
    t.blast = on ? std::clamp(finiteOr(p.blastTaming, 0.0f), 0.0f, 1.0f) : 0.0f;
    t.lev = on ? std::clamp(finiteOr(p.levelAmount, 0.0f), 0.0f, 1.0f) : 0.0f;
    tgt_ = t;
    const bool neutral = t.width == 1.0f && t.spk == 0.0f && t.room == 0.0f && t.det == 0.0f && t.thump == 0.0f && t.blast == 0.0f && t.lev == 0.0f;
    if (!neutral) idle_ = false;   // the next control tick switches the stages on (deterministic position)
}

void Enhancer::clearState() {
    sp_ = 0, refDb_ = -30, pk_ = 0, gB_ = 1;
    lEnv_ = 0, lGainDb_ = 0;
    for (auto& s : sF_) s = Svf{};
    for (auto& s : sT_) s = Svf{};
    eBand_ = eThump_ = eWb_ = 0, dGainDb_ = tGainDb_ = 0;
    for (auto& d : dl_) std::fill(d.begin(), d.end(), 0.0f);
    w_ = 0;
    for (int e = 0; e < 2; ++e) lpD_[e] = lpC_[e] = rHp_[e] = rLp_[e] = 0;
    gG_ = 1;
}

void Enhancer::reset() {
    clearState();
    wR_ = bEx_ = bFloor_ = lG_ = dG_ = tG_ = vItd_ = vRho_ = vC_ = vRoom_ = Ramp{};
    wR_.v = wR_.t = 1, bFloor_.v = bFloor_.t = 1, lG_.v = lG_.t = 1;
    actW_ = actB_ = actL_ = actD_ = actV_ = actG_ = actRoom_ = false;
    cur_ = tgt_;
    n_ = 0;
    control(true);   // jump straight to the targets; the first tick (n_ = 0) then just holds them
    telLev_ = telDet_ = telBlast_ = telGuard_ = 0;
}

void Enhancer::retarget(Ramp& r, float target, bool snap) {
    r.v = snap ? target : r.t;   // land exactly on the previous target, then ramp to the new one
    r.t = target;
    r.step = (r.t - r.v) * (1.0f / (float)kTick);
}

void Enhancer::resetBlast() {
    sp_ = dbPow(-30.0f), refDb_ = -30.0f, pk_ = 0, gB_ = 1;
    bEx_ = Ramp{};
    bFloor_ = Ramp{1.0f, 1.0f, 0.0f};
}
void Enhancer::resetLeveler() {
    lEnv_ = 0, lGainDb_ = 0;   // measures from silence: no boost until the level is known, then a slow approach
    lG_ = Ramp{1.0f, 1.0f, 0.0f};
}
void Enhancer::resetDetail() {
    for (auto& s : sF_) s = Svf{};
    for (auto& s : sT_) s = Svf{};
    eBand_ = eThump_ = eWb_ = 0, dGainDb_ = tGainDb_ = 0;
    dG_ = tG_ = Ramp{};
}
void Enhancer::resetVirtual() {
    for (auto& d : dl_) std::fill(d.begin(), d.end(), 0.0f);
    for (int e = 0; e < 2; ++e) lpD_[e] = lpC_[e] = rHp_[e] = rLp_[e] = 0;
    vC_ = vRoom_ = Ramp{};
    actRoom_ = false;
    updateAngle(true);
}

void Enhancer::updateAngle(bool snap) {
    if (cur_.angle != lastAngle_) {
        lastAngle_ = cur_.angle;
        const double phi = cur_.angle * kPi / 180.0;
        const double ai = bdAlpha(90.0 - cur_.angle), ac = bdAlpha(90.0 + cur_.angle);
        rhoT_ = (float)(ac / ai);
        const double w0 = kSoundSpeed / kHeadRadius;
        hsG_ = onePoleG(fs_, w0 / (kPi * ai));
        itdT_ = (float)std::max(1.0, fs_ * kHeadRadius / kSoundSpeed * (phi + std::sin(phi)));
    }
    retarget(vItd_, itdT_, snap);
    retarget(vRho_, rhoT_, snap);
}

// ---------------------------------------------------------------- control tick (every kTick samples)

void Enhancer::control(bool snap) {
    // With FTZ a one-pole's tiny decrement flushes to zero and its state would hang at ~1e-37 forever
    // (a constant, non-zero output in silence). Clear such states here, on the fixed grid.
    auto flush = [](float& v) {
        if (std::fabs(v) < 1e-20f) v = 0.0f;
    };
    for (int e = 0; e < 2; ++e) flush(lpD_[e]), flush(lpC_[e]), flush(rHp_[e]), flush(rLp_[e]);
    for (int c = 0; c < ch_; ++c) flush(sF_[c].ic1), flush(sF_[c].ic2), flush(sT_[c].ic1), flush(sT_[c].ic2);
    flush(eBand_), flush(eThump_), flush(eWb_), flush(lEnv_), flush(sp_);
    auto sm = [&](float& c, float t, float eps) {
        if (snap) c = t;
        else {
            c += (t - c) * kParam_;
            if (std::fabs(t - c) <= eps) c = t;
        }
    };
    sm(cur_.width, tgt_.width, 1e-5f);
    sm(cur_.spk, tgt_.spk, 1e-5f);
    sm(cur_.room, tgt_.room, 1e-5f);
    sm(cur_.det, tgt_.det, 1e-5f);
    sm(cur_.thump, tgt_.thump, 1e-5f);
    sm(cur_.blast, tgt_.blast, 1e-5f);
    sm(cur_.lev, tgt_.lev, 1e-5f);
    if (actV_) sm(cur_.angle, tgt_.angle, 1e-3f);
    else cur_.angle = tgt_.angle;   // stage off: nothing to glide
    if (actD_) sm(cur_.focus, tgt_.focus, 0.01f);
    else cur_.focus = tgt_.focus;
    const bool stereo = ch_ >= 2;

    // 1. width
    const bool needW = stereo && (cur_.width != 1.0f || tgt_.width != 1.0f || !at(wR_, 1.0f));
    if (needW) retarget(wR_, cur_.width, snap);
    actW_ = needW;

    // 2. blast taming
    const bool needB = cur_.blast != 0.0f || tgt_.blast != 0.0f || gB_ != 1.0f || !at(bEx_, 0.0f) || !at(bFloor_, 1.0f);
    if (needB && !actB_) resetBlast();
    if (needB) {
        const float lvl = std::max(powDb(sp_), -50.0f);
        refDb_ += (lvl - refDb_) * (lvl > refDb_ ? kRefUp_ : kRefDn_);
        thLin_ = dbToLin(std::clamp(refDb_ + 12.0f, -30.0f, -10.0f));
        retarget(bEx_, 0.8f * cur_.blast, snap);
        retarget(bFloor_, cur_.blast == 0.0f ? 1.0f : dbToLin(-20.0f * cur_.blast), snap);
    }
    actB_ = needB;

    // 3. leveler
    const bool needL = cur_.lev != 0.0f || tgt_.lev != 0.0f || lGainDb_ != 0.0f || !at(lG_, 1.0f);
    if (needL && !actL_) resetLeveler();
    if (needL) {
        const float amt = cur_.lev, L = powDb(lEnv_);
        float g = 0.0f;
        if (amt > 0.0f) {
            const float boostMax = 12.0f * amt * std::clamp((L + 70.0f) / 20.0f, 0.0f, 1.0f);
            g = std::clamp((kLevTargetDb - L) * 0.8f * amt, -18.0f * amt, boostMax);
        }
        lGainDb_ += (g - lGainDb_) * (g < lGainDb_ ? kLAtt_ : kLRel_);
        if (g == 0.0f && std::fabs(lGainDb_) < 1e-3f) lGainDb_ = 0.0f;
        retarget(lG_, lGainDb_ == 0.0f ? 1.0f : dbToLin(lGainDb_), snap);
    }
    actL_ = needL;

    // 4. detail / thump
    const bool needD = cur_.det != 0.0f || tgt_.det != 0.0f || cur_.thump != 0.0f || tgt_.thump != 0.0f || dGainDb_ != 0.0f || tGainDb_ != 0.0f ||
                       !at(dG_, 0.0f) || !at(tG_, 0.0f);
    if (needD && !actD_) resetDetail();
    if (needD) {
        if (cur_.focus != cFHz_) {
            cFHz_ = cur_.focus;
            svfDesign(cF_.a1, cF_.a2, cF_.a3, cF_.k, fs_, cFHz_, kFocusQ);
        }
        const float mix = std::clamp((-8.0f - powDb(eWb_)) / 12.0f, 0.0f, 1.0f);   // no lift when the mix is loud
        auto shape = [](float db) {   // lift vs band level: none in the noise floor, full when quiet, none when loud
            return std::clamp((db + 72.0f) / 12.0f, 0.0f, 1.0f) * std::clamp((-20.0f - db) / 18.0f, 0.0f, 1.0f);
        };
        const float want = kDetailMaxDb * cur_.det * shape(powDb(eBand_)) * mix;
        const float wantT = kThumpMaxDb * cur_.thump * shape(powDb(eThump_)) * mix;
        dGainDb_ += (want - dGainDb_) * (want < dGainDb_ ? kDAtt_ : kDRel_);
        tGainDb_ += (wantT - tGainDb_) * (wantT < tGainDb_ ? kDAtt_ : kDRel_);
        if (want == 0.0f && dGainDb_ < 1e-4f) dGainDb_ = 0.0f;
        if (wantT == 0.0f && tGainDb_ < 1e-4f) tGainDb_ = 0.0f;
        retarget(dG_, dGainDb_ == 0.0f ? 0.0f : dbToLin(dGainDb_) - 1.0f, snap);
        retarget(tG_, tGainDb_ == 0.0f ? 0.0f : dbToLin(tGainDb_) - 1.0f, snap);
    }
    actD_ = needD;

    // 5. virtual speakers
    const bool needV = stereo && (cur_.spk != 0.0f || tgt_.spk != 0.0f || !at(vC_, 0.0f) || !at(vRoom_, 0.0f));
    if (needV && !actV_) resetVirtual();
    if (needV) {
        updateAngle(snap);
        const float k = kXfeedMax * cur_.spk;
        retarget(vC_, k / (1.0f + k), snap);
        const float room = kRoomMax * cur_.spk * cur_.room;
        const bool needRoom = room != 0.0f || !at(vRoom_, 0.0f);
        if (needRoom && !actRoom_) rHp_[0] = rHp_[1] = rLp_[0] = rLp_[1] = 0.0f;
        retarget(vRoom_, room, snap);
        actRoom_ = needRoom;
    } else actRoom_ = false;
    actV_ = needV;

    // 6. guard
    const bool anyFx = needW || needB || needL || needD || needV;
    actG_ = guardOn_ && (anyFx || gG_ != 1.0f);
    idle_ = !anyFx && !actG_;
}

// ---------------------------------------------------------------- audio

void Enhancer::process(float* x, int frames) {
    if (!x || frames <= 0 || dl_[0].empty()) return;   // not prepared: pass through
    if (idle_) {
        n_ += (uint32_t)frames;   // keep the control grid where it would be
        telLev_ = telDet_ = telBlast_ = telGuard_ = 0;
        return;
    }
    ScopedFlushDenormals ftz;
    const int C = ch_, lfe = lfe_;
    float* const d0 = dl_[0].data();
    float* const d1 = dl_[1].data();
    float minB = 1.0f, minG = 1.0f;

    for (int i = 0; i < frames; ++i, ++n_) {
        if ((n_ & (kTick - 1)) == 0) control(false);
        float* f = x + (size_t)i * C;

        // 1. width
        if (actW_) {
            wR_.v += wR_.step;
            const float s = (wR_.v - 1.0f) * 0.5f * (f[0] - f[1]);
            f[0] += s;
            f[1] -= s;
        }

        // 2. blast taming: instant attack, applied in this very sample
        if (actB_) {
            float m = 0.0f;
            for (int c = 0; c < C; ++c) m = std::max(m, std::fabs(f[c]));
            sp_ += (m * m - sp_) * kSp_;
            pk_ = m > pk_ ? m : pk_ * kPkRel_;
            bEx_.v += bEx_.step;
            bFloor_.v += bFloor_.step;
            float gt = 1.0f;
            if (pk_ > thLin_ && bEx_.v > 0.0f) gt = std::max(bFloor_.v, std::exp(-bEx_.v * std::log(pk_ / thLin_)));
            if (gt < gB_) gB_ = gt;
            else {
                gB_ = gt - (gt - gB_) * kBRel_;
                if (gt == 1.0f && gB_ > 0.999999f) gB_ = 1.0f;
            }
            if (gB_ != 1.0f)
                for (int c = 0; c < C; ++c) f[c] *= gB_;
            minB = std::min(minB, gB_);
        }

        // 3. leveler
        if (actL_) {
            float p = 0.0f;
            for (int c = 0; c < C; ++c) p += f[c] * f[c];
            p *= invCh_;
            lEnv_ += (p - lEnv_) * (p > lEnv_ ? kLUp_ : kLDn_);
            lG_.v += lG_.step;
            if (lG_.v != 1.0f)
                for (int c = 0; c < C; ++c) f[c] *= lG_.v;
        }

        // 4. detail / thump dynamic EQ (linked gain, per-channel filters)
        if (actD_) {
            dG_.v += dG_.step;
            tG_.v += tG_.step;
            float pb = 0.0f, pt = 0.0f, pw = 0.0f;
            for (int c = 0; c < C; ++c) {
                if (c == lfe) continue;
                const float in = f[c];
                float bp, bt;
                {
                    Svf& s = sF_[c];
                    const float v3 = in - s.ic2;
                    const float v1 = cF_.a1 * s.ic1 + cF_.a2 * v3;
                    const float v2 = s.ic2 + cF_.a2 * s.ic1 + cF_.a3 * v3;
                    s.ic1 = 2.0f * v1 - s.ic1, s.ic2 = 2.0f * v2 - s.ic2;
                    bp = cF_.k * v1;
                }
                {
                    Svf& s = sT_[c];
                    const float v3 = in - s.ic2;
                    const float v1 = cT_.a1 * s.ic1 + cT_.a2 * v3;
                    const float v2 = s.ic2 + cT_.a2 * s.ic1 + cT_.a3 * v3;
                    s.ic1 = 2.0f * v1 - s.ic1, s.ic2 = 2.0f * v2 - s.ic2;
                    bt = cT_.k * v1;
                }
                pb = std::max(pb, bp * bp), pt = std::max(pt, bt * bt), pw = std::max(pw, in * in);
                f[c] = in + dG_.v * bp + tG_.v * bt;
            }
            eBand_ += (pb - eBand_) * (pb > eBand_ ? kEbAtt_ : kEbRel_);
            eThump_ += (pt - eThump_) * (pt > eThump_ ? kEbAtt_ : kEbRel_);
            eWb_ += (pw - eWb_) * (pw > eWb_ ? kWbAtt_ : kWbRel_);
        }

        // 5. virtual speakers: direct path in this sample, far ear delayed by the ITD
        if (actV_) {
            const float l = f[0], r = f[1];
            const uint32_t w = w_;
            d0[w] = l, d1[w] = r;
            vItd_.v += vItd_.step, vRho_.v += vRho_.step, vC_.v += vC_.step;
            const float dly = vItd_.v;
            const int di = (int)dly;
            const float fr = dly - (float)di;
            auto frac = [&](const float* b) {   // 4-point Lagrange, points at delays di-1 .. di+2
                const float ym1 = b[(w - (uint32_t)(di - 1)) & mask_], y0 = b[(w - (uint32_t)di) & mask_];
                const float y1 = b[(w - (uint32_t)(di + 1)) & mask_], y2 = b[(w - (uint32_t)(di + 2)) & mask_];
                const float c1 = y1 - ym1 * (1.0f / 3.0f) - 0.5f * y0 - y2 * (1.0f / 6.0f);
                const float c2 = 0.5f * (ym1 + y1) - y0;
                const float c3 = (y2 - ym1) * (1.0f / 6.0f) + 0.5f * (y0 - y1);
                return ((c3 * fr + c2) * fr + c1) * fr + y0;
            };
            const float uR = frac(d1), uL = frac(d0);   // right speaker at the left ear, and vice versa
            const float c = vC_.v, rho = vRho_.v, cr = c * rho, G = hsG_;
            float oL = l * (1.0f - cr) + (cr - c) * lp1(lpD_[0], G, l) + c * (rho * uR + (1.0f - rho) * lp1(lpC_[0], G, uR));
            float oR = r * (1.0f - cr) + (cr - c) * lp1(lpD_[1], G, r) + c * (rho * uL + (1.0f - rho) * lp1(lpC_[1], G, uL));
            if (actRoom_) {
                vRoom_.v += vRoom_.step;
                const float* own[2] = {d0, d1};
                float a[2];
                for (int e = 0; e < 2; ++e) {
                    float s = 0.0f;
                    for (const Tap& t : taps_[e]) s += t.g * own[e ^ t.src][(w - t.d) & mask_];
                    const float hp = s - lp1(rHp_[e], roomHpG_, s);
                    a[e] = lp1(rLp_[e], roomLpG_, hp);
                }
                oL += vRoom_.v * a[0];
                oR += vRoom_.v * a[1];
            }
            f[0] = oL, f[1] = oR;
            w_ = (w + 1) & mask_;
        }

        // 6. output guard
        if (actG_) {
            float m = 0.0f;
            for (int c = 0; c < C; ++c) m = std::max(m, std::fabs(f[c]));
            const float need = m * gG_ > kCeiling ? kCeiling / m : 1.0f;
            gG_ = need < gG_ ? need : 1.0f - (1.0f - gG_) * kGRel_;
            if (m * gG_ > kCeiling) gG_ = kCeiling / m;
            if (gG_ != 1.0f)
                for (int c = 0; c < C; ++c) f[c] *= gG_;
            minG = std::min(minG, gG_);
        }
    }

    telLev_ = lGainDb_, telDet_ = dGainDb_, telBlast_ = linToDb(minB), telGuard_ = linToDb(minG);

    // A NaN/Inf that got in (bad input) must not live on in the filters.
    float probe = sp_ + pk_ + gB_ + lEnv_ + lGainDb_ + eBand_ + eThump_ + eWb_ + dGainDb_ + tGainDb_ + gG_;
    for (int e = 0; e < 2; ++e) probe += lpD_[e] + lpC_[e] + rHp_[e] + rLp_[e];
    for (int c = 0; c < C; ++c) probe += sF_[c].ic1 + sF_[c].ic2 + sT_[c].ic1 + sT_[c].ic2;
    if (!std::isfinite(probe)) {
        clearState();
        lG_ = Ramp{1.0f, 1.0f, 0.0f}, dG_ = tG_ = Ramp{};
    }
}

} // namespace gib
