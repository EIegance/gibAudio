// gibAudio - parts the experimental layouts share: a module's live status line, its
// display drawn into any rect (pedal screens, previews), and its key controls.
#include "dsp/Compressor.h"
#include "dsp/Equalizer.h"
#include "dsp/Saturator.h"
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }

// The history as one value per pixel column (same idea as Views.cpp's aggregate()).
struct Col {
    float det = -120, out = -120, gain = 0, compIn = -120, gr = 0, boost = 0;
    bool open = false, valid = false;
};
void aggregate(const App& a, float seconds, int cols, std::vector<Col>& out) {
    out.assign((size_t)cols, Col{});
    const int n = a.histCount();
    const float per = seconds * a.entriesPerSecond() / (float)cols;
    const int visible = (int)(seconds * a.entriesPerSecond());
    for (int c = 0; c < cols; ++c) {
        const int i0 = n - visible + (int)((float)c * per), i1 = n - visible + (int)((float)(c + 1) * per);
        Col& k = out[(size_t)c];
        for (int i = std::max(0, i0); i < std::min(n, std::max(i1, i0 + 1)); ++i) {
            const HistoryEntry& h = a.histAt(i);
            k.det = std::max(k.det, h.gateDetDb);
            k.out = std::max(k.out, h.outDb);
            k.gain = k.valid ? std::min(k.gain, h.gateGainDb) : h.gateGainDb;
            k.compIn = std::max(k.compIn, h.compInDb);
            k.gr = std::min(k.gr, h.compGrDb);
            k.boost = std::max(k.boost, h.compGrDb);
            k.open |= (h.flags & 1) != 0;
            k.valid = true;
        }
        // keep the columns inside the plots' ranges (silence is -120 dB)
        k.det = std::max(k.det, -90.0f);
        k.out = std::max(k.out, -90.0f);
        k.compIn = std::max(k.compIn, -72.0f);
    }
}

void label(ImDrawList* dl, ImVec2 pos, ImU32 color, const char* text) {
    const ImVec2 ts = ImGui::CalcTextSize(text);
    dl->AddRectFilled(ImVec2(pos.x - 3 * S(), pos.y), ImVec2(pos.x + ts.x + 3 * S(), pos.y + ts.y + 1 * S()), withAlpha(col::plotBg, 200), 3 * S());
    dl->AddText(pos, color, text);
}

void centered(ImDrawList* dl, const ImRect& r, ImU32 color, const char* text) {
    const ImVec2 ts = ImGui::CalcTextSize(text, nullptr, false, r.GetWidth() - 8 * S());
    dl->AddText(nullptr, 0.0f, ImVec2(std::floor(r.GetCenter().x - ts.x * 0.5f), std::floor(r.GetCenter().y - ts.y * 0.5f)), color, text, nullptr,
                r.GetWidth() - 8 * S());
}

void scopeScreen(ImDrawList* dl, const ImRect& r, const LatestRing<float, kScopeSize>& ring, ImU32 color, const char* name, float holdDb, bool detail) {
    static std::vector<float> buf(kScopeSize);
    const float s = S();
    const float cy = std::floor(r.GetCenter().y) + 0.5f, half = r.GetHeight() * 0.5f - 4 * s;
    auto warp = [](float v) { return v < 0.0f ? -std::sqrt(std::min(1.0f, -v)) : std::sqrt(std::min(1.0f, v)); };
    if (detail)
        for (float lv : {1.0f, 0.5f, 0.25f, -0.25f, -0.5f, -1.0f}) {
            const float y = std::floor(cy - lv * half) + 0.5f;
            dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), col::grid);
        }
    dl->AddLine(ImVec2(r.Min.x, cy), ImVec2(r.Max.x, cy), col::gridStrong);
    const uint32_t n = kScopeSize / (detail ? 1 : 2);
    ring.latest(buf.data(), n);
    const int cols = std::max(1, (int)r.GetWidth());
    const float per = (float)n / (float)cols;
    for (int c = 0; c < cols; ++c) {
        const uint32_t i0 = (uint32_t)((float)c * per), i1 = std::min(n, std::max((uint32_t)((float)(c + 1) * per), i0 + 1));
        float mn = 1e9f, mx = -1e9f;
        for (uint32_t i = i0; i < i1; ++i) {
            mn = std::min(mn, buf[i]);
            mx = std::max(mx, buf[i]);
        }
        const float x = r.Min.x + (float)c + 0.5f;
        dl->AddLine(ImVec2(x, cy - warp(mx) * half - 0.5f), ImVec2(x, cy - warp(mn) * half + 0.5f), color);
    }
    char b[40];
    if (holdDb > -99.0f) std::snprintf(b, sizeof(b), "%s  %.1f dB", name, holdDb);
    else std::snprintf(b, sizeof(b), "%s  -inf", name);
    label(dl, ImVec2(r.Min.x + 6 * s, r.Min.y + 4 * s), holdDb > -0.3f ? col::closed : col::textDim, b);
}

void denoiseScreen(App& a, ImDrawList* dl, const ImRect& r, ImU32 ac, bool detail) {
    const float s = S();
    const auto& d = a.p.denoise;
    auto& tel = a.shared().tel;
    const float grH = std::floor(r.GetHeight() * 0.22f);
    const DbAxis ax{r.Min.y + grH + 4 * s, r.Max.y - (detail ? 16 * s : 3 * s), -100.0f, -10.0f};
    const float bw = (r.GetWidth() - 6 * s) / (float)kDenoiseBands;
    const bool active = d.enabled && d.learned;
    if (detail) {
        ImGui::PushFont(fontTiny());
        for (float db = -80.0f; db <= -20.0f; db += 20.0f) {
            const float y = std::floor(ax.toY(db)) + 0.5f;
            dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), col::grid);
            char t[12];
            std::snprintf(t, sizeof(t), "%.0f", db);
            dl->AddText(ImVec2(r.Min.x + 4 * s, y - 12 * s), col::textDim, t);
        }
    }
    for (int b = 0; b < kDenoiseBands; ++b) {
        const float x0 = std::floor(r.Min.x + 3 * s + (float)b * bw) + (detail ? 1.5f * s : 0.5f), x1 = std::floor(r.Min.x + 3 * s + (float)(b + 1) * bw) - (detail ? 1.5f * s : 0.5f);
        const float level = tel.denoiseBandDb[b].load(std::memory_order_relaxed);
        const float gain = active ? tel.denoiseGainDb[b].load(std::memory_order_relaxed) : 0.0f;
        if (level > ax.dbMin && (active || a.learning()))
            dl->AddRectFilled(ImVec2(x0, ax.toY(std::min(level, ax.dbMax))), ImVec2(x1, ax.y1), withAlpha(col::level, 110));
        if (d.learned) {
            const float fy = std::floor(ax.toY(std::clamp(d.floorDb[b], ax.dbMin, ax.dbMax))) + 0.5f;
            dl->AddRectFilled(ImVec2(x0, fy), ImVec2(x1, ax.y1), withAlpha(ac, 40));
            dl->AddLine(ImVec2(x0, fy), ImVec2(x1, fy), ac, 1.5f * s);
        }
        const float gh = std::clamp(-gain / 24.0f, 0.0f, 1.0f) * (grH - 4 * s);
        if (gh > 0.5f) GradRect(dl, ImVec2(x0, r.Min.y + 3 * s), ImVec2(x1, r.Min.y + 3 * s + gh), col::warmHi, col::warmLo);
        if (detail && b % 4 == 0) {
            char t[12];
            const float fc = kDenoiseBandHz[b];
            if (fc >= 1000.0f) std::snprintf(t, sizeof(t), "%.1fk", fc / 1000.0f);
            else std::snprintf(t, sizeof(t), "%.0f", fc);
            dl->AddText(ImVec2(x0, r.Max.y - 14 * s), col::textDim, t);
        }
    }
    if (detail) {
        label(dl, ImVec2(r.Max.x - ImGui::CalcTextSize("reduction per band").x - 8 * s, r.Min.y + 4 * s), col::warm, "reduction per band");
        ImGui::PopFont();
    }
    if (a.learning()) {
        char t[40];
        std::snprintf(t, sizeof(t), "listening  %.0f %%", a.learnProgress() * 100.0f);
        centered(dl, r, col::warm, t);
    } else if (!d.learned) {
        centered(dl, r, col::textDim, detail ? "No noise profile yet: open Denoise and click Learn noise" : "no profile yet");
    }
}

void gateScreen(App& a, ImDrawList* dl, const ImRect& r, ImU32 ac, bool detail) {
    const float s = S();
    const auto& g = a.p.gate;
    const DbAxis ax{r.Min.y + 4 * s, r.Max.y - 4 * s, -90.0f, 0.0f};
    const int cols = std::max(1, (int)(r.GetWidth() / 2));
    static std::vector<Col> cs;
    aggregate(a, detail ? 6.0f : 4.0f, cols, cs);
    const float cw = r.GetWidth() / (float)cols;
    for (int c = 0; c < cols; ++c)
        if (cs[(size_t)c].valid && !cs[(size_t)c].open)
            dl->AddRectFilled(ImVec2(r.Min.x + (float)c * cw, r.Min.y), ImVec2(r.Min.x + (float)(c + 1) * cw + 1, r.Max.y), withAlpha(col::closed, 26));
    if (detail) {
        ImGui::PushFont(fontTiny());
        for (float db = -72.0f; db <= -12.0f; db += 12.0f) {
            const float y = std::floor(ax.toY(db)) + 0.5f;
            dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), col::grid);
            char t[12];
            std::snprintf(t, sizeof(t), "%.0f", db);
            dl->AddText(ImVec2(r.Min.x + 4 * s, y - 12 * s), col::textDim, t);
        }
        ImGui::PopFont();
    }
    static std::vector<ImVec2> pts;
    pts.clear();
    for (int c = 0; c < cols; ++c) {
        const Col& k = cs[(size_t)c];
        if (!k.valid) continue;
        dl->AddRectFilled(ImVec2(r.Min.x + (float)c * cw, ax.toY(k.det)), ImVec2(r.Min.x + (float)(c + 1) * cw + 0.5f, r.Max.y),
                          withAlpha(col::mic, spec().lightScreens ? 110 : 72));
        pts.emplace_back(r.Min.x + ((float)c + 0.5f) * cw, ax.toY(k.out));
    }
    if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), withAlpha(col::white, 200), 0, 1.2f * s * spec().line);
    const float yOpen = ax.toY(g.thresholdDb), yClose = ax.toY(g.thresholdDb - g.hysteresisDb);
    dl->AddRectFilled(ImVec2(r.Min.x, yOpen), ImVec2(r.Max.x, yClose), withAlpha(ac, 16));
    dl->AddLine(ImVec2(r.Min.x, yOpen), ImVec2(r.Max.x, yOpen), ac, 1.6f * s * spec().line);
    DashedHLine(dl, r.Min.x, r.Max.x, yClose, withAlpha(ac, 170), 1.0f * s * spec().line);
    if (detail) {
        char t[40];
        std::snprintf(t, sizeof(t), "OPEN  %.1f dB", g.thresholdDb);
        ImGui::PushFont(fontSmallBold());
        label(dl, ImVec2(r.Max.x - ImGui::CalcTextSize(t).x - 8 * s, yOpen - ImGui::GetFontSize() - 4 * s), ac, t);
        ImGui::PopFont();
    }
}

void eqScreen(App& a, ImDrawList* dl, const ImRect& r, ImU32 ac, bool detail) {
    const float s = S();
    const auto& eq = a.p.eq;
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis eqAx{r.Min.y + 5 * s, r.Max.y - 5 * s, -24.0f, 24.0f};
    const DbAxis spAx{r.Min.y, r.Max.y, -90.0f, 6.0f};
    const double fs = a.sampleRate();
    drawFreqGrid(dl, fx, r.Min.y, r.Max.y, detail);
    for (float db = -12.0f; db <= 12.0f; db += 12.0f) {
        const float y = std::floor(eqAx.toY(db)) + 0.5f;
        dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), db == 0.0f ? col::gridStrong : col::grid);
    }
    const float step = 2.0f;
    static std::vector<ImVec2> pts;
    pts.clear();
    for (float x = r.Min.x; x < r.Max.x; x += step) {
        const float yp = spAx.toY(a.postSpec.levelDb(fx.toFreq(x), fx.toFreq(x + step)));
        pts.emplace_back(x, yp);
        dl->AddRectFilledMultiColor(ImVec2(x, yp), ImVec2(x + step, r.Max.y), withAlpha(ac, 46), withAlpha(ac, 46), withAlpha(ac, 8), withAlpha(ac, 8));
    }
    dl->AddPolyline(pts.data(), (int)pts.size(), withAlpha(ac, 170), 0, 1.0f * s * spec().line);
    pts.clear();
    for (float x = r.Min.x; x <= r.Max.x; x += step)
        pts.emplace_back(x, eqAx.toY(std::clamp((float)Equalizer::responseDb(eq, fs, fx.toFreq(x)), -30.0f, 30.0f)));
    dl->AddPolyline(pts.data(), (int)pts.size(), eq.enabled ? col::white : col::textDim, 0, (detail ? 2.2f : 1.6f) * s * spec().line);
    BiquadCoeffs cf[Equalizer::kMaxSections];
    ImGui::PushFont(fontTiny());
    for (int i = 0; i < kEqBands; ++i) {
        const EqBand& b = eq.bands[i];
        if (!b.enabled) continue;
        const EqType t = (EqType)b.type;
        float y = eqAx.toY(0);
        if (t == EqType::Bell || t == EqType::LowShelf || t == EqType::HighShelf) y = eqAx.toY(b.gainDb);
        else if (t == EqType::LowCut || t == EqType::HighCut) {
            const int n = Equalizer::bandCoeffs(b, fs, cf);
            double d = 0;
            for (int k = 0; k < n; ++k) d += design::magnitudeDb(cf[k], fs, b.freq);
            y = eqAx.toY(std::max(-24.0f, (float)d));
        }
        const ImVec2 np(fx.toX(b.freq), y);
        const float rad = (detail ? 7.5f : 3.5f) * s;
        dl->AddCircleFilled(np, rad, bandColor(i), 16);
        if (detail) {
            char n[4];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            const ImVec2 ts = ImGui::CalcTextSize(n);
            dl->AddText(ImVec2(std::floor(np.x - ts.x * 0.5f), std::floor(np.y - ts.y * 0.5f)), col::onAccent, n);
        }
    }
    ImGui::PopFont();
}

void compScreen(App& a, ImDrawList* dl, const ImRect& full, ImU32 ac, bool detail) {
    const float s = S();
    const auto& c = a.p.comp;
    ImRect r = full;
    if (detail) {   // gain map on the left
        const float mw = std::min(full.GetHeight(), full.GetWidth() * 0.36f);
        const ImRect m(full.Min, ImVec2(full.Min.x + mw, full.Max.y));
        r.Min.x = m.Max.x + 1.0f;
        const float lo = -72.0f;
        auto X = [&](float d) { return m.Min.x + (d - lo) / -lo * m.GetWidth(); };
        auto Y = [&](float d) { return m.Max.y - (std::clamp(d, lo, 0.0f) - lo) / -lo * m.GetHeight(); };
        dl->AddLine(ImVec2(X(lo), Y(lo)), ImVec2(X(0), Y(0)), col::grid);
        static std::vector<ImVec2> pts;
        pts.clear();
        for (float d = lo; d <= 0.0f; d += 0.5f) pts.emplace_back(X(d), Y(Compressor::staticCurveDb(c, d)));
        dl->AddPolyline(pts.data(), (int)pts.size(), col::white, 0, 2.0f * s * spec().line);
        DashedVLine(dl, X(c.thresholdDb), m.Min.y, m.Max.y, withAlpha(ac, 170), 1.0f * s);
        dl->AddCircleFilled(ImVec2(X(c.thresholdDb), Y(Compressor::staticCurveDb(c, c.thresholdDb))), 4.5f * s, ac, 16);
        const float inNow = a.histCount() ? a.histAt(a.histCount() - 1).compInDb : -120.0f;
        if (inNow > lo) dl->AddCircleFilled(ImVec2(X(inNow), Y(Compressor::staticCurveDb(c, inNow))), 3.5f * s, col::white, 12);
        dl->AddLine(ImVec2(m.Max.x, m.Min.y), ImVec2(m.Max.x, m.Max.y), col::plotBorder);
    }
    const float grH = std::floor(r.GetHeight() * 0.26f);
    const DbAxis ax{r.Min.y + 4 * s, r.Max.y - grH - 2 * s, -72.0f, 0.0f};
    const int cols = std::max(1, (int)(r.GetWidth() / 2));
    static std::vector<Col> cs;
    aggregate(a, detail ? 6.0f : 4.0f, cols, cs);
    const float cw = r.GetWidth() / (float)cols;
    const float gy = ax.y1 + 3 * s;   // gain strip: reduction hangs down, boost in blue
    for (int k = 0; k < cols; ++k) {
        const Col& q = cs[(size_t)k];
        if (!q.valid) continue;
        const float x0 = r.Min.x + (float)k * cw, x1 = x0 + cw + 0.5f;
        dl->AddRectFilled(ImVec2(x0, ax.toY(q.compIn)), ImVec2(x1, ax.y1), withAlpha(col::level, 95));
        const float g = q.gr < -0.05f ? q.gr : q.boost;
        const float h = std::clamp(std::fabs(g) / 18.0f, 0.0f, 1.0f) * (grH - 5 * s);
        if (h > 0.5f) dl->AddRectFilled(ImVec2(x0, gy), ImVec2(x1, gy + h), g < 0 ? col::warm : col::boost);
    }
    dl->AddLine(ImVec2(r.Min.x, ax.y1 + 1), ImVec2(r.Max.x, ax.y1 + 1), col::gridStrong);
    const float yT = ax.toY(c.thresholdDb);
    dl->AddLine(ImVec2(r.Min.x, yT), ImVec2(r.Max.x, yT), ac, 1.5f * s * spec().line);
    if (c.upEnabled) DashedHLine(dl, r.Min.x, r.Max.x, ax.toY(c.upThresholdDb), withAlpha(col::boost, 200), 1.0f * s);
    const float grNow = a.histCount() ? a.histAt(a.histCount() - 1).compGrDb : 0.0f;
    char t[48];
    ImGui::PushFont(fontTiny());
    std::snprintf(t, sizeof(t), "GAIN  %+.1f dB", std::fabs(grNow) < 0.05f ? 0.0f : grNow);
    label(dl, ImVec2(r.Min.x + 6 * s, r.Min.y + 4 * s), grNow < -0.5f ? col::warm : grNow > 0.5f ? col::boost : col::textDim, t);
    if (detail) {
        std::snprintf(t, sizeof(t), "THRESHOLD  %.1f dB", c.thresholdDb);
        label(dl, ImVec2(r.Max.x - ImGui::CalcTextSize(t).x - 8 * s, yT - 15 * s), ac, t);
    }
    ImGui::PopFont();
}

void colorScreen(App& a, ImDrawList* dl, const ImRect& r, ImU32 ac, bool detail) {
    const float s = S();
    const auto& sat = a.p.sat;
    const int bi = std::clamp(a.satBand, 0, std::max(0, sat.numBands - 1));
    const SatBand& b = sat.bands[bi];
    const ImVec2 c = r.GetCenter();
    const float hw = r.GetWidth() * 0.5f - 6 * s, hh = r.GetHeight() * 0.5f - 6 * s;
    dl->AddLine(ImVec2(r.Min.x, c.y), ImVec2(r.Max.x, c.y), col::grid);
    dl->AddLine(ImVec2(c.x, r.Min.y), ImVec2(c.x, r.Max.y), col::grid);
    dl->AddLine(ImVec2(c.x - hw, c.y + hh), ImVec2(c.x + hw, c.y - hh), col::gridStrong);   // clean: a straight line
    // The band's waveshaper: output over input at the current drive, normalised to the screen.
    const float drive = std::pow(10.0f, b.driveDb / 20.0f);
    static std::vector<ImVec2> pts;
    static std::vector<float> ys;
    ys.clear();
    float peak = 1e-3f;
    const int n = std::max(16, (int)(hw));
    for (int i = 0; i <= n; ++i) {
        const float x = -1.0f + 2.0f * (float)i / (float)n;
        const float y = Saturator::shape((SatStyle)b.style, x * drive, b.bias);
        ys.push_back(std::isfinite(y) ? y : 0.0f);
        peak = std::max(peak, std::fabs(ys.back()));
    }
    pts.clear();
    for (int i = 0; i <= n; ++i) pts.emplace_back(c.x - hw + 2.0f * hw * (float)i / (float)n, c.y - ys[(size_t)i] / peak * hh);
    dl->AddPolyline(pts.data(), (int)pts.size(), sat.enabled ? ac : col::textDim, 0, (detail ? 2.2f : 1.6f) * s * spec().line);
    char t[64];
    ImGui::PushFont(fontTiny());
    if (detail) std::snprintf(t, sizeof(t), "BAND %d of %d  ·  %s  ·  drive %.1f dB", bi + 1, sat.numBands, toString((SatStyle)b.style), b.driveDb);
    else std::snprintf(t, sizeof(t), "%s", toString((SatStyle)b.style));
    label(dl, ImVec2(r.Min.x + 6 * s, r.Min.y + 4 * s), col::textDim, t);
    ImGui::PopFont();
}

// AI Denoise: what the network hears (voice probability, top) and what it removes (bottom),
// over the last few seconds.
void aiScreen(App& a, ImDrawList* dl, const ImRect& r, ImU32 ac, bool detail) {
    const float s = S();
    auto& tel = a.shared().tel;
    const bool on = a.p.ai.enabled && !a.p.bypassAll;
    constexpr int kN = 180;   // 6 s at 30 Hz
    static float vh[kN] = {}, rh[kN] = {};
    static int head = 0;
    static double lastT = 0.0;
    const double now = ImGui::GetTime();
    while (now - lastT >= 1.0 / 30.0) {
        lastT = now - lastT > 1.0 ? now : lastT + 1.0 / 30.0;
        vh[head] = on ? tel.aiVoice.load(std::memory_order_relaxed) : 0.0f;
        rh[head] = on ? tel.aiReductionDb.load(std::memory_order_relaxed) : 0.0f;
        head = (head + 1) % kN;
    }
    const float mid = std::floor(r.Min.y + r.GetHeight() * 0.55f);
    const float top = r.Min.y + (detail ? 20 : 14) * s, bot = r.Max.y - 4 * s;
    dl->AddLine(ImVec2(r.Min.x, mid), ImVec2(r.Max.x, mid), col::grid);
    const float dx = r.GetWidth() / (float)(kN - 1);
    const float th = (detail ? 2.0f : 1.5f) * s;
    for (int i = 0; i + 1 < kN; ++i) {
        const int i0 = (head + i) % kN, i1 = (head + i + 1) % kN;
        const float x0 = r.Min.x + dx * (float)i, x1 = x0 + dx;
        const float y0 = mid - 3 * s - vh[i0] * (mid - 3 * s - top), y1 = mid - 3 * s - vh[i1] * (mid - 3 * s - top);
        dl->AddQuadFilled(ImVec2(x0, mid), ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(x1, mid), withAlpha(ac, 60));
        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), ac, th);
        const float q0 = mid + std::clamp(-rh[i0] / 40.0f, 0.0f, 1.0f) * (bot - mid);
        const float q1 = mid + std::clamp(-rh[i1] / 40.0f, 0.0f, 1.0f) * (bot - mid);
        dl->AddQuadFilled(ImVec2(x0, mid), ImVec2(x0, q0), ImVec2(x1, q1), ImVec2(x1, mid), withAlpha(col::warm, 55));
        dl->AddLine(ImVec2(x0, q0), ImVec2(x1, q1), col::warm, th);
    }
    ImGui::PushFont(fontTiny());
    label(dl, ImVec2(r.Min.x + 6 * s, r.Min.y + 4 * s), ac, detail ? "VOICE  (how sure the network is that you're talking)" : "VOICE");
    label(dl, ImVec2(r.Min.x + 6 * s, mid + 3 * s), col::warm, detail ? "REMOVED  (down to -40 dB)" : "REMOVED");
    ImGui::PopFont();
}

} // namespace

bool Layouts::moduleOn(App& a, int m) {
    const int32_t* pw = modulePower(a.p, m);
    return (!pw || *pw) && !a.p.bypassAll;
}

void Layouts::moduleStatus(App& a, int m, char* info, size_t size, ImU32* color) {
    const auto& p = a.p;
    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    ImU32 c = col::textDim;
    info[0] = '\0';
    switch (m) {
    case kModInput: std::snprintf(info, size, "%s", p.input.channelMode == 0 ? "Mono L" : p.input.channelMode == 1 ? "Mono R" : "L + R"); break;
    case kModDenoise:
        if (a.learning()) {
            std::snprintf(info, size, "learning %.0f %%", a.learnProgress() * 100.0f);
            c = moduleColor(m);
        } else std::snprintf(info, size, "%s", p.denoise.learned ? "profile learned" : "no profile yet");
        break;
    case kModGate: {
        const bool open = last.flags & 1;
        std::snprintf(info, size, "%s", open ? "OPEN" : "CLOSED");
        c = open ? col::open : col::closed;
        break;
    }
    case kModAi:
        std::snprintf(info, size, "%.1f dB", a.shared().tel.aiReductionDb.load(std::memory_order_relaxed));
        if (a.shared().tel.aiVoice.load(std::memory_order_relaxed) > 0.5f) c = moduleColor(m);
        break;
    case kModEq: {
        int nb = 0;
        for (auto& b : p.eq.bands) nb += b.enabled;
        std::snprintf(info, size, "%d band%s", nb, nb == 1 ? "" : "s");
        break;
    }
    case kModComp:
        std::snprintf(info, size, "%+.1f dB", std::fabs(last.compGrDb) < 0.05f ? 0.0f : last.compGrDb);
        if (last.compGrDb < -0.5f) c = col::warm;
        else if (last.compGrDb > 0.5f) c = col::boost;
        break;
    case kModColor: std::snprintf(info, size, "%d band%s", p.sat.numBands, p.sat.numBands == 1 ? "" : "s"); break;
    case kModOutput: std::snprintf(info, size, "%+.1f dB", p.output.gainDb); break;
    default: {   // a module this file doesn't know yet
        const int32_t* pw = modulePower(a.p, m);
        std::snprintf(info, size, "%s", !pw || *pw ? "on" : "");
        break;
    }
    }
    if (a.shared().tel.idle.load(std::memory_order_relaxed) != 0 && m >= kModAi && m <= kModColor && moduleOn(a, m)) {
        std::snprintf(info, size, "sleeping");
        c = col::textFaint;
    }
    if (!moduleOn(a, m)) {
        std::snprintf(info, size, "bypassed");
        c = col::textFaint;
    }
    if (color) *color = c;
}

void Layouts::moduleScreen(App& a, int m, const ImRect& r, bool detail) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Not PlotFrame(): that repaints a large screen's rounded corners in the panel colour,
    // and these screens also sit on pedals and cards of other colours.
    const float rnd = std::min(uiRound(3.0f * S()), 4.0f * S());
    dl->AddRectFilled(r.Min, r.Max, col::plotBg, rnd);
    beginScreenInk();
    dl->PushClipRect(r.Min, r.Max, true);
    const ImU32 ac = moduleColor(m);
    switch (m) {
    case kModInput: scopeScreen(dl, r, a.shared().preScope, withAlpha(ac, 220), "IN", a.inHold, detail); break;
    case kModDenoise: denoiseScreen(a, dl, r, ac, detail); break;
    case kModGate: gateScreen(a, dl, r, ac, detail); break;
    case kModAi: aiScreen(a, dl, r, ac, detail); break;
    case kModEq: eqScreen(a, dl, r, ac, detail); break;
    case kModComp: compScreen(a, dl, r, ac, detail); break;
    case kModColor: colorScreen(a, dl, r, ac, detail); break;
    case kModOutput: scopeScreen(dl, r, a.shared().postScope, withAlpha(ac, 220), "OUT", a.outHold, detail); break;
    default: {
        char info[64];
        ImU32 c;
        moduleStatus(a, m, info, sizeof(info), &c);
        centered(dl, r, c, info);
        break;
    }
    }
    if (!moduleOn(a, m)) dl->AddRectFilled(r.Min, r.Max, withAlpha(col::plotBg, 150));
    dl->PopClipRect();
    endScreenInk();
    dl->AddRect(r.Min, r.Max, col::plotBorder, rnd);
    dl->AddRect(ImVec2(r.Min.x - 1, r.Min.y - 1), ImVec2(r.Max.x + 1, r.Max.y + 1), IM_COL32(0, 0, 0, 90), rnd + 1);
}

int Layouts::keyKnobs(App& a, int m, KeyKnob out[3]) {
    auto& p = a.p;
    static const VoiceParams d = defaultVoiceParams();
    switch (m) {
    case kModInput:
        out[0] = {"gain", "GAIN", &p.input.gainDb, -24, 24, d.input.gainDb, Unit::DbSigned, Scale::Linear,
                  "Level into the chain. Aim for loud speech peaking around -12 dB on the IN meter."};
        return 1;
    case kModDenoise:
        out[0] = {"red", "REDUCE", &p.denoise.reductionDb, 0, 30, d.denoise.reductionDb, Unit::Db, Scale::Linear,
                  "How far noise is turned down, also underneath your voice. 8-14 dB sounds natural; more can sound watery."};
        out[1] = {"margin", "SENS", &p.denoise.marginDb, 0, 15, d.denoise.marginDb, Unit::Db, Scale::Linear,
                  "Sensitivity: treat everything up to this far above the learned noise as noise."};
        return 2;
    case kModGate:
        out[0] = {"thr", "OPEN", &p.gate.thresholdDb, -90, 0, d.gate.thresholdDb, Unit::Db, Scale::Linear,
                  "The gate opens when the mic gets louder than this. Set it just above your background noise."};
        out[1] = {"hold", "HOLD", &p.gate.holdMs, 0, 500, d.gate.holdMs, Unit::Ms, Scale::Linear,
                  "How long the gate stays open after the level drops. Bridges short pauses between words."};
        out[2] = {"rel", "RELEASE", &p.gate.releaseMs, 5, 2000, d.gate.releaseMs, Unit::Ms, Scale::Log, "How slowly the gate fades out when it closes."};
        return 3;
    case kModAi:
        out[0] = {"strength", "STRENGTH", &p.ai.strength, 0, 1, d.ai.strength, Unit::Percent, Scale::Linear,
                  "How much of the cleaned voice you hear. 100 % = fully cleaned; lower it if your voice sounds processed."};
        return 1;
    case kModEq:
        out[0] = {"eqout", "EQ GAIN", &p.eq.outputDb, -24, 24, d.eq.outputDb, Unit::DbSigned, Scale::Linear, "Level after the EQ, to make up for what the bands add or remove."};
        return 1;
    case kModComp:
        out[0] = {"thr", "THRESH", &p.comp.thresholdDb, -60, 0, d.comp.thresholdDb, Unit::Db, Scale::Linear, "Levels above this get turned down. Lower = more compression."};
        out[1] = {"ratio", "RATIO", &p.comp.ratio, 1, 20, d.comp.ratio, Unit::Ratio, Scale::Log,
                  "How strongly levels above the threshold are reduced. 3:1 is gentle, 8:1 is firm."};
        out[2] = {"mk", "MAKEUP", &p.comp.makeupDb, -12, 24, d.comp.makeupDb, Unit::DbSigned, Scale::Linear, "Extra gain after compression."};
        return 3;
    case kModColor: {
        const int bi = std::clamp(a.satBand, 0, std::max(0, p.sat.numBands - 1));
        out[0] = {"drive", "DRIVE", &p.sat.bands[bi].driveDb, 0, 36, d.sat.bands[bi].driveDb, Unit::Db, Scale::Linear,
                  "Pushes the selected band into its saturation style."};
        out[1] = {"mix", "MIX", &p.sat.mix, 0, 1, d.sat.mix, Unit::Percent, Scale::Linear, "Blend of the coloured and the clean signal."};
        return 2;
    }
    case kModOutput:
        out[0] = {"gain", "GAIN", &p.output.gainDb, -24, 12, d.output.gainDb, Unit::DbSigned, Scale::Linear, "Final level. Aim for peaks around -6 dB on the OUT meter."};
        return 1;
    default: return 0;
    }
}

} // namespace gib::ui
