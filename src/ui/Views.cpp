// GibAudio - module views.
#include "dsp/Compressor.h"
#include "dsp/Equalizer.h"
#include "dsp/Saturator.h"
#include "ui/App.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <imgui_internal.h>
#include <cstdio>

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }
float knobRowH() { return 68.0f * S() * 0.82f + ImGui::GetTextLineHeight() * 2.0f + 6.0f * S(); }

void dashedHLine(ImDrawList* dl, float x0, float x1, float y, ImU32 c, float th) {
    const float dash = 6 * S(), gap = 4 * S();
    for (float x = x0; x < x1; x += dash + gap) dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + dash, x1), y), c, th);
}

void plotFrame(ImDrawList* dl, const ImRect& r) {
    dl->AddRectFilled(r.Min, r.Max, col::plotBg, 4 * S());
}

void dbGrid(ImDrawList* dl, const ImRect& r, const DbAxis& ax, float step, bool labels, bool rightSide = false) {
    ImGui::PushFont(fontSmall());
    for (float d = std::ceil(ax.dbMin / step) * step; d <= ax.dbMax + 0.01f; d += step) {
        const float y = ax.toY(d);
        dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), d == 0.0f ? col::gridStrong : col::grid);
        if (labels) {
            char b[16];
            std::snprintf(b, sizeof(b), "%+.0f", d);
            if (d == 0.0f) std::snprintf(b, sizeof(b), "0");
            const float tx = rightSide ? r.Max.x - ImGui::CalcTextSize(b).x - 4 * S() : r.Min.x + 4 * S();
            dl->AddText(ImVec2(tx, y - 14 * S()), col::textDim, b);
        }
    }
    ImGui::PopFont();
}

// Aggregates the history into one value per pixel column.
struct Column {
    float in = -120, out = -120, det = -120, gain = 0, compIn = -120, gr = 0;
    bool open = true, valid = false;
};
void aggregate(const App& a, float seconds, int cols, std::vector<Column>& outCols) {
    outCols.assign(cols, Column{});
    const int n = a.histCount();
    const float per = seconds * a.entriesPerSecond() / cols;
    const int visible = (int)(seconds * a.entriesPerSecond());
    for (int c = 0; c < cols; ++c) {
        const int i0 = n - visible + (int)(c * per), i1 = n - visible + (int)((c + 1) * per);
        Column& col = outCols[c];
        bool anyOpen = false;
        for (int i = std::max(0, i0); i < std::min(n, std::max(i1, i0 + 1)); ++i) {
            const HistoryEntry& h = a.histAt(i);
            col.in = std::max(col.in, h.inDb);
            col.out = std::max(col.out, h.outDb);
            col.det = std::max(col.det, h.gateDetDb);
            col.gain = col.valid ? std::min(col.gain, h.gateGainDb) : h.gateGainDb;
            col.compIn = std::max(col.compIn, h.compInDb);
            col.gr = std::min(col.gr, h.compGrDb);
            anyOpen |= (h.flags & 1) != 0;
            col.valid = true;
        }
        col.open = anyOpen;
    }
}

float recentMax(const App& a, float seconds, float HistoryEntry::*field) {
    float m = -120.0f;
    const int n = a.histCount(), k = std::min(n, (int)(seconds * a.entriesPerSecond()));
    for (int i = n - k; i < n; ++i) m = std::max(m, a.histAt(i).*field);
    return m;
}

void header(const char* title, const char* hint) {
    ImGui::PushFont(fontBold());
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (hint) {
        ImGui::SameLine();
        Caption(hint);
    }
}

} // namespace

// =================================================================== INPUT

void inputView(App& a) {
    const float s = S();
    auto& in = a.p.input;
    header("INPUT", "Pick the channel your mic is on. Most single-input USB interfaces report stereo with the mic on the left only.");
    ImGui::Spacing();

    const char* chNames[2] = {"L  (Input 1)", "R  (Input 2)"};
    for (int c = 0; c < 2; ++c) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(chNames[c]);
        ImGui::SameLine(110 * s);
        HMeter(a.rawDb[c], a.rawHold[c], ImVec2(ImGui::GetContentRegionAvail().x - 90 * s, 18 * s));
        ImGui::SameLine();
        ImGui::Text("%6.1f dB", a.rawHold[c]);
    }
    ImGui::Spacing();

    // Auto-detect hint
    const float l = a.rawEnergy[0], r = a.rawEnergy[1];
    if (l > 1e-4f || r > 1e-4f) {
        const int suggested = l > r * 4.0f ? 0 : r > l * 4.0f ? 1 : 2;
        if (suggested != in.channelMode) {
            ImGui::TextColored(toVec4(col::warm), "Signal looks like it's on %s.",
                               suggested == 0 ? "the left channel only" : suggested == 1 ? "the right channel only" : "both channels");
            ImGui::SameLine();
            if (ImGui::SmallButton("Use that")) {
                in.channelMode = suggested;
                a.commit();
            }
        }
    }
    ImGui::Spacing();
    Caption("CHANNEL");
    int mode = in.channelMode;
    const char* modes[] = {"Mono from L", "Mono from R", "Mono L + R"};
    if (Segmented("mode", &mode, modes, 3, 420 * s)) {
        in.channelMode = mode;
        a.commit();
    }
    ImGui::Spacing();
    bool ch = false;
    ch |= Knob("gain", "GAIN", &in.gainDb, -24, 24, 0, "%+.1f dB");
    ImGui::SameLine(0, 20 * s);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, 18 * s));
    ch |= PillToggle("Invert polarity", &in.invertPolarity);
    ImGui::EndGroup();
    if (ch) a.commit();
}

// =================================================================== DENOISE

void denoiseView(App& a) {
    auto& d = a.p.denoise;
    auto& tel = a.shared().tel;
    header("DENOISE", "Learns your room's background noise, then gently turns down bands where only noise is present.");
    ImGui::Spacing();
    static uint32_t pending = 0;
    const uint32_t done = tel.learnDone.load(std::memory_order_acquire);
    if (pending && done == pending) {   // copy the learned profile into params
        for (int b = 0; b < kDenoiseBands; ++b) d.floorDb[b] = tel.learnedFloorDb[b].load();
        d.learned = 1;
        d.enabled = 1;
        pending = 0;
        a.commit();
    }
    if (pending) {
        ImGui::Text("Learning... stay quiet  %.0f%%", tel.learnProgress.load() * 100.0f);
    } else if (ImGui::Button(d.learned ? "Re-learn noise (4 s, stay quiet)" : "Learn noise (4 s, stay quiet)")) {
        pending = a.shared().learnRequest.fetch_add(1) + 1;
    }
    bool ch = false;
    ch |= Knob("red", "REDUCTION", &d.reductionDb, 0, 24, 10, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("margin", "MARGIN", &d.marginDb, 1, 20, 6, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("att", "ATTACK", &d.attackMs, 0.5f, 50, 4, "%.1f ms", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("rel", "RELEASE", &d.releaseMs, 10, 1000, 120, "%.0f ms", Scale::Log);
    for (int b = 0; b < kDenoiseBands; ++b)
        ImGui::Text("%6.0f Hz  level %6.1f dB  floor %6.1f dB  gain %5.1f dB", kDenoiseBandHz[b], tel.denoiseBandDb[b].load(),
                    d.floorDb[b], tel.denoiseGainDb[b].load());
    if (ch) a.commit();
}

// =================================================================== GATE

void gateView(App& a) {
    const float s = S();
    auto& g = a.p.gate;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    header("NOISE GATE", "Drag the OPEN / CLOSE lines. The gate opens above OPEN and closes below CLOSE (after Hold).");

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float meterW = 86 * s;
    const float plotH = std::max(120.0f * s, avail.y - knobRowH() - 14 * s);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImRect r(p0, ImVec2(p0.x + avail.x - meterW - 10 * s, p0.y + plotH));
    ImGui::InvisibleButton("##gateplot", r.GetSize());
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const DbAxis ax{r.Min.y + 4 * s, r.Max.y - 4 * s, -90.0f, 0.0f};

    plotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    const int cols = std::max(1, (int)(r.GetWidth() / 2));
    static std::vector<Column> cs;
    aggregate(a, 6.0f, cols, cs);
    const float cw = r.GetWidth() / cols;
    // closed regions
    for (int c = 0; c < cols; ++c)
        if (cs[c].valid && !cs[c].open)
            dl->AddRectFilled(ImVec2(r.Min.x + c * cw, r.Min.y), ImVec2(r.Min.x + (c + 1) * cw + 1, r.Max.y), IM_COL32(235, 75, 85, 26));
    dbGrid(dl, r, ax, 12.0f, true);
    // input (what the gate hears) as a filled area
    for (int c = 0; c < cols; ++c)
        if (cs[c].valid)
            dl->AddRectFilled(ImVec2(r.Min.x + c * cw, ax.toY(cs[c].det)), ImVec2(r.Min.x + (c + 1) * cw + 0.5f, r.Max.y),
                              IM_COL32(150, 165, 185, 70));
    // output level + gate gain lines
    std::vector<ImVec2> outPts, gainPts;
    for (int c = 0; c < cols; ++c) {
        if (!cs[c].valid) continue;
        const float x = r.Min.x + (c + 0.5f) * cw;
        outPts.emplace_back(x, ax.toY(cs[c].out));
        gainPts.emplace_back(x, ax.toY(cs[c].gain));
    }
    if (outPts.size() > 1) dl->AddPolyline(outPts.data(), (int)outPts.size(), IM_COL32(240, 244, 250, 200), 0, 1.4f * s);
    if (gainPts.size() > 1) dl->AddPolyline(gainPts.data(), (int)gainPts.size(), IM_COL32(80, 220, 120, 170), 0, 1.4f * s);

    // threshold lines
    const float yOpen = ax.toY(g.thresholdDb), yClose = ax.toY(g.thresholdDb - g.hysteresisDb);
    static int drag = 0;
    const ImVec2 m = ImGui::GetIO().MousePos;
    int near = 0;
    if (hov) near = std::fabs(m.y - yOpen) < 7 * s ? 1 : std::fabs(m.y - yClose) < 7 * s ? 2 : 0;
    if (ImGui::IsItemActivated()) drag = near;
    if (!act) drag = 0;
    if (near || drag) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (drag && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const float db = std::clamp(ax.toDb(m.y), -90.0f, 0.0f);
        if (drag == 1) g.thresholdDb = db;
        else g.hysteresisDb = std::clamp(g.thresholdDb - db, 0.0f, 30.0f);
        a.commit();
    }
    const bool hiOpen = near == 1 || drag == 1, hiClose = near == 2 || drag == 2;
    dl->AddLine(ImVec2(r.Min.x, yOpen), ImVec2(r.Max.x, yOpen), col::accent, (hiOpen ? 3.0f : 2.0f) * s);
    dashedHLine(dl, r.Min.x, r.Max.x, yClose, IM_COL32(56, 214, 196, 170), (hiClose ? 2.5f : 1.5f) * s);
    char b[64];
    ImGui::PushFont(fontSmall());
    std::snprintf(b, sizeof(b), "OPEN  %.1f dB", g.thresholdDb);
    ImVec2 ts = ImGui::CalcTextSize(b);
    dl->AddText(ImVec2(r.Max.x - ts.x - 8 * s, yOpen - ts.y - 2 * s), col::accent, b);
    std::snprintf(b, sizeof(b), "CLOSE  %.1f dB", g.thresholdDb - g.hysteresisDb);
    ts = ImGui::CalcTextSize(b);
    dl->AddText(ImVec2(r.Max.x - ts.x - 8 * s, yClose + 2 * s), IM_COL32(56, 214, 196, 200), b);
    // legend
    float lx = r.Min.x + 40 * s;
    const float ly = r.Min.y + 6 * s;
    auto legend = [&](ImU32 c, const char* t) {
        dl->AddRectFilled(ImVec2(lx, ly + 4 * s), ImVec2(lx + 10 * s, ly + 10 * s), c);
        dl->AddText(ImVec2(lx + 14 * s, ly), col::textDim, t);
        lx += ImGui::CalcTextSize(t).x + 30 * s;
    };
    legend(IM_COL32(150, 165, 185, 160), "mic level (gate detector)");
    legend(IM_COL32(240, 244, 250, 200), "output");
    legend(IM_COL32(80, 220, 120, 200), "gate gain");
    legend(IM_COL32(235, 75, 85, 90), "closed");
    ImGui::PopFont();
    dl->PopClipRect();

    // detector meter + state
    ImGui::SameLine(0, 10 * s);
    ImGui::BeginGroup();
    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    static float det = -120, detHold = -120, holdT = 0;
    const float recent = recentMax(a, 0.05f, &HistoryEntry::gateDetDb);
    det = recent > det ? recent : std::max(recent, det - 0.5f);
    holdT += ImGui::GetIO().DeltaTime;
    if (recent >= detHold || holdT > 1.5f) { detHold = recent; holdT = 0; }
    const bool open = (last.flags & 1) != 0;
    ImGui::PushFont(fontBold());
    ImGui::TextColored(toVec4(open ? col::open : col::closed), open ? " OPEN" : " CLOSED");
    ImGui::PopFont();
    VMeter("DETECTOR", det, detHold, ImVec2(meterW - 8 * s, plotH - ImGui::GetTextLineHeightWithSpacing()), g.thresholdDb);
    ImGui::EndGroup();

    // knobs
    ImGui::Spacing();
    bool ch = false;
    ch |= Knob("thr", "THRESHOLD", &g.thresholdDb, -90, 0, -48, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("hys", "HYSTERESIS", &g.hysteresisDb, 0, 24, 6, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("att", "ATTACK", &g.attackMs, 0.1f, 50, 1, "%.1f ms", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("hold", "HOLD", &g.holdMs, 0, 500, 80, "%.0f ms");
    ImGui::SameLine();
    ch |= Knob("rel", "RELEASE", &g.releaseMs, 5, 2000, 150, "%.0f ms", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("range", "RANGE", &g.rangeDb, -90, 0, -70, "%.0f dB");
    ImGui::SameLine(0, 18 * s);
    ImGui::BeginGroup();
    ch |= PillToggle("Sidechain HPF", &g.sidechainHpEnabled);
    ImGui::SetNextItemWidth(120 * s);
    float hp = g.sidechainHpHz;
    if (ImGui::SliderFloat("##schp", &hp, 20, 1000, "%.0f Hz", ImGuiSliderFlags_Logarithmic)) {
        g.sidechainHpHz = hp;
        ch = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The gate ignores rumble and desk thumps below this frequency.");
    if (ImGui::Button("Set from noise floor")) {
        const float noise = recentMax(a, 2.0f, &HistoryEntry::gateDetDb);
        g.thresholdDb = std::clamp(noise + 6.0f, -80.0f, -10.0f);
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Stay quiet for 2 seconds, then click: sets OPEN 6 dB above the loudest background noise.");
    ImGui::EndGroup();
    if (ch) a.commit();
}

// =================================================================== EQ

void eqView(App& a) {
    const float s = S();
    auto& eq = a.p.eq;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    header("EQUALIZER", "Drag nodes · wheel = Q · double-click empty space to add a band · right-click a node for type/slope");

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float plotH = std::max(140.0f * s, avail.y - knobRowH() - 50 * s);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImRect r(p0, ImVec2(p0.x + avail.x, p0.y + plotH));
    ImGui::InvisibleButton("##eqplot", r.GetSize(), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis eqAx{r.Min.y + 6 * s, r.Max.y - 6 * s, -24.0f, 24.0f};
    const DbAxis spAx{r.Min.y, r.Max.y, -90.0f, 6.0f};
    const double fs = a.sampleRate();

    plotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    drawFreqGrid(dl, fx, r.Min.y, r.Max.y, true);
    dbGrid(dl, r, eqAx, 6.0f, true, true);

    // spectra
    const float step = 2.0f;
    std::vector<ImVec2> pre, post;
    for (float x = r.Min.x; x < r.Max.x; x += step) {
        const float f0 = fx.toFreq(x), f1 = fx.toFreq(x + step);
        pre.emplace_back(x, spAx.toY(a.preSpec.levelDb(f0, f1)));
        const float yp = spAx.toY(a.postSpec.levelDb(f0, f1));
        post.emplace_back(x, yp);
        dl->AddRectFilled(ImVec2(x, yp), ImVec2(x + step, r.Max.y), IM_COL32(56, 214, 196, 28));
    }
    dl->AddPolyline(pre.data(), (int)pre.size(), IM_COL32(170, 180, 200, 70), 0, 1.0f * s);
    dl->AddPolyline(post.data(), (int)post.size(), IM_COL32(56, 214, 196, 150), 0, 1.2f * s);

    // band curves + total
    BiquadCoeffs cf[Equalizer::kMaxSections];
    std::vector<ImVec2> pts;
    auto bandDb = [&](const EqBand& b, double f) {
        const int n = Equalizer::bandCoeffs(b, fs, cf);
        double d = 0;
        for (int k = 0; k < n; ++k) d += design::magnitudeDb(cf[k], fs, f);
        return (float)d;
    };
    for (int i = 0; i < kEqBands; ++i) {
        const EqBand& b = eq.bands[i];
        if (!b.enabled) continue;
        const bool sel = i == a.eqBand;
        pts.clear();
        for (float x = r.Min.x; x <= r.Max.x; x += step) pts.emplace_back(x, eqAx.toY(std::clamp(bandDb(b, fx.toFreq(x)), -30.0f, 30.0f)));
        if (sel) {   // solid fill between 0 dB and the band's curve (no AA: avoids seams)
            const float y0 = eqAx.toY(0);
            const ImDrawListFlags fl = dl->Flags;
            dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
            for (size_t k = 0; k + 1 < pts.size(); ++k)
                dl->AddQuadFilled(ImVec2(pts[k].x, y0), pts[k], pts[k + 1], ImVec2(pts[k + 1].x, y0), bandColor(i, 40));
            dl->Flags = fl;
        }
        dl->AddPolyline(pts.data(), (int)pts.size(), bandColor(i, sel ? 200 : 90), 0, 1.2f * s);
    }
    pts.clear();
    for (float x = r.Min.x; x <= r.Max.x; x += step)
        pts.emplace_back(x, eqAx.toY(std::clamp((float)Equalizer::responseDb(eq, fs, fx.toFreq(x)), -30.0f, 30.0f)));
    dl->AddPolyline(pts.data(), (int)pts.size(), eq.enabled ? col::white : col::textDim, 0, 2.2f * s);

    // nodes
    auto nodePos = [&](int i) {
        const EqBand& b = eq.bands[i];
        const float x = fx.toX(b.freq);
        const EqType t = (EqType)b.type;
        float y = eqAx.toY(0);
        if (t == EqType::Bell || t == EqType::LowShelf || t == EqType::HighShelf) y = eqAx.toY(b.gainDb);
        else if (t == EqType::LowCut || t == EqType::HighCut) y = eqAx.toY(std::max(-24.0f, bandDb(b, b.freq)));
        return ImVec2(x, y);
    };
    const ImVec2 m = io.MousePos;
    int hot = -1;
    float best = 12 * s;
    for (int i = 0; i < kEqBands; ++i) {
        const ImVec2 np = nodePos(i);
        const float d = std::hypot(np.x - m.x, np.y - m.y);
        if (d < best && (eq.bands[i].enabled || i == a.eqBand)) { best = d; hot = i; }
    }
    static int drag = -1;
    bool ch = false;
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag = hov ? hot : -1;
        if (drag >= 0) a.eqBand = drag;
    }
    if (!act) drag = -1;
    if (drag >= 0 && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) {
        EqBand& b = eq.bands[drag];
        const float k = io.KeyShift ? 0.15f : 1.0f;
        b.freq = std::clamp(b.freq * std::pow(fx.fmax / fx.fmin, io.MouseDelta.x * k / r.GetWidth()), 20.0f, 20000.0f);
        const EqType t = (EqType)b.type;
        if (t == EqType::Bell || t == EqType::LowShelf || t == EqType::HighShelf)
            b.gainDb = std::clamp(b.gainDb - io.MouseDelta.y * k * 48.0f / (eqAx.y1 - eqAx.y0), -24.0f, 24.0f);
        ch = true;
    }
    if (hov && hot >= 0 && io.MouseWheel != 0) {
        EqBand& b = eq.bands[hot];
        b.q = std::clamp(b.q * std::pow(1.12f, io.MouseWheel), 0.1f, 18.0f);
        a.eqBand = hot;
        ch = true;
    }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        if (hot >= 0) {
            eq.bands[hot].enabled = !eq.bands[hot].enabled;
            ch = true;
        } else {
            for (int i = 0; i < kEqBands; ++i)
                if (!eq.bands[i].enabled) {
                    eq.bands[i] = {1, (int32_t)EqType::Bell, fx.toFreq(m.x), std::clamp(eqAx.toDb(m.y), -24.0f, 24.0f), 1.0f, 24};
                    a.eqBand = i;
                    ch = true;
                    break;
                }
        }
    }
    static int menuBand = 0;
    if (hov && hot >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        menuBand = hot;
        a.eqBand = hot;
        ImGui::OpenPopup("bandmenu");
    }
    for (int i = 0; i < kEqBands; ++i) {
        const EqBand& b = eq.bands[i];
        if (!b.enabled && i != a.eqBand) continue;
        const ImVec2 np = nodePos(i);
        const float rad = (i == hot || i == drag ? 9.0f : 7.5f) * s;
        if (b.enabled) dl->AddCircleFilled(np, rad, bandColor(i), 20);
        else dl->AddCircle(np, rad, bandColor(i, 160), 20, 1.5f * s);
        if (i == a.eqBand) dl->AddCircle(np, rad + 3 * s, col::white, 20, 1.5f * s);
        char n[4];
        std::snprintf(n, sizeof(n), "%d", i + 1);
        ImGui::PushFont(fontSmall());
        const ImVec2 ts = ImGui::CalcTextSize(n);
        dl->AddText(ImVec2(np.x - ts.x * 0.5f, np.y - ts.y * 0.5f), b.enabled ? IM_COL32(10, 12, 16, 255) : col::text, n);
        ImGui::PopFont();
    }
    if (hov && hot >= 0 && drag < 0) {
        const EqBand& b = eq.bands[hot];
        ImGui::SetTooltip("Band %d  ·  %s  ·  %s  ·  %+.1f dB  ·  Q %.2f", hot + 1, toString((EqType)b.type),
                          formatFreq(b.freq).c_str(), b.gainDb, b.q);
    } else if (hov && hot < 0 && drag < 0) {
        ImGui::SetTooltip("%s  ·  %+.1f dB", formatFreq(fx.toFreq(m.x)).c_str(), eqAx.toDb(m.y));
    }
    dl->PopClipRect();

    if (ImGui::BeginPopup("bandmenu")) {
        EqBand& b = eq.bands[menuBand];
        ImGui::TextDisabled("Band %d", menuBand + 1);
        for (int t = 0; t < (int)EqType::Count; ++t)
            if (ImGui::MenuItem(toString((EqType)t), nullptr, b.type == t)) { b.type = t; ch = true; }
        if (b.type == (int)EqType::LowCut || b.type == (int)EqType::HighCut) {
            ImGui::Separator();
            for (int sl : {12, 24, 36, 48}) {
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d dB/oct", sl);
                if (ImGui::MenuItem(lbl, nullptr, b.slopeDbOct == sl)) { b.slopeDbOct = sl; ch = true; }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(b.enabled ? "Disable band" : "Enable band")) { b.enabled = !b.enabled; ch = true; }
        ImGui::EndPopup();
    }

    // ---- band selector + controls
    ImGui::Spacing();
    for (int i = 0; i < kEqBands; ++i) {
        if (i) ImGui::SameLine(0, 4 * s);
        const bool sel = i == a.eqBand;
        const bool on = eq.bands[i].enabled;
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? toVec4(bandColor(i, 120)) : toVec4(on ? bandColor(i, 45) : col::panel2));
        ImGui::PushStyleColor(ImGuiCol_Text, toVec4(on || sel ? col::white : col::textDim));
        char lbl[8];
        std::snprintf(lbl, sizeof(lbl), "%d", i + 1);
        if (ImGui::Button(lbl, ImVec2(30 * s, 0))) a.eqBand = i;
        ImGui::PopStyleColor(2);
    }
    EqBand& b = eq.bands[a.eqBand];
    ImGui::SameLine(0, 16 * s);
    ch |= PowerButton("bandon", &b.enabled, ImGui::GetFrameHeight());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130 * s);
    if (ImGui::BeginCombo("##type", toString((EqType)b.type))) {
        for (int t = 0; t < (int)EqType::Count; ++t)
            if (ImGui::Selectable(toString((EqType)t), b.type == t)) { b.type = t; ch = true; }
        ImGui::EndCombo();
    }
    const bool isCut = b.type == (int)EqType::LowCut || b.type == (int)EqType::HighCut;
    if (isCut) {
        ImGui::SameLine();
        int slopeIdx = std::clamp(b.slopeDbOct / 12 - 1, 0, 3);
        const char* slopes[] = {"12", "24", "36", "48 dB/oct"};
        if (Segmented("slope", &slopeIdx, slopes, 4)) { b.slopeDbOct = (slopeIdx + 1) * 12; ch = true; }
    }

    ImGui::Spacing();
    const ImU32 bc = bandColor(a.eqBand);
    ch |= Knob("freq", "FREQUENCY", &b.freq, 20, 20000, 1000, b.freq >= 1000 ? "%.0f Hz" : "%.1f Hz", Scale::Log, bc);
    ImGui::SameLine();
    const bool hasGain = !isCut && b.type != (int)EqType::Notch;
    ImGui::BeginDisabled(!hasGain);
    ch |= Knob("gain", "GAIN", &b.gainDb, -24, 24, 0, "%+.1f dB", Scale::Linear, bc);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(isCut && b.slopeDbOct != 12);
    ch |= Knob("q", "Q", &b.q, 0.1f, 18, 0.707f, "%.2f", Scale::Log, bc);
    ImGui::EndDisabled();
    ImGui::SameLine(0, 30 * s);
    ch |= Knob("eqout", "EQ OUTPUT", &eq.outputDb, -24, 24, 0, "%+.1f dB");
    if (ch) a.commit();
}

// =================================================================== COMPRESSOR

void compView(App& a) {
    const float s = S();
    auto& c = a.p.comp;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    header("COMPRESSOR", "Evens out your level. Drag the threshold point on the curve.");
    bool ch = false;

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float plotH = std::max(140.0f * s, avail.y - knobRowH() - 14 * s);
    const float sq = std::min(plotH, avail.x * 0.36f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();

    // ---- transfer curve
    const ImRect tr(p0, ImVec2(p0.x + sq, p0.y + sq));
    ImGui::InvisibleButton("##curve", tr.GetSize());
    const bool act = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
    plotFrame(dl, tr);
    const float lo = -60.0f;
    auto X = [&](float db) { return tr.Min.x + (db - lo) / -lo * tr.GetWidth(); };
    auto Y = [&](float db) { return tr.Max.y - (db - lo) / -lo * tr.GetHeight(); };
    ImGui::PushFont(fontSmall());
    for (float d = lo; d <= 0.0f; d += 12.0f) {
        dl->AddLine(ImVec2(X(d), tr.Min.y), ImVec2(X(d), tr.Max.y), col::grid);
        dl->AddLine(ImVec2(tr.Min.x, Y(d)), ImVec2(tr.Max.x, Y(d)), col::grid);
        char b[8];
        std::snprintf(b, sizeof(b), "%.0f", d);
        dl->AddText(ImVec2(X(d) + 2 * s, tr.Max.y - 14 * s), col::textDim, b);
    }
    ImGui::PopFont();
    dl->AddLine(ImVec2(X(lo), Y(lo)), ImVec2(X(0), Y(0)), col::gridStrong, 1.0f);
    std::vector<ImVec2> pts;
    for (float d = lo; d <= 0.0f; d += 0.5f) pts.emplace_back(X(d), Y(Compressor::staticCurveDb(c, d)));
    dl->AddPolyline(pts.data(), (int)pts.size(), c.enabled ? col::accent : col::textDim, 0, 2.5f * s);
    const ImVec2 tp(X(c.thresholdDb), Y(c.thresholdDb));
    dl->AddCircleFilled(tp, (hov || act ? 7.0f : 5.5f) * s, col::white, 16);
    if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const float d = lo + (ImGui::GetIO().MousePos.x - tr.Min.x) / tr.GetWidth() * -lo;
        c.thresholdDb = std::clamp(d, -60.0f, 0.0f);
        ch = true;
    }
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    const float inNow = recentMax(a, 0.06f, &HistoryEntry::compInDb);
    if (inNow > lo) {
        const ImVec2 dp(X(inNow), Y(Compressor::staticCurveDb(c, inNow)));
        dl->AddCircleFilled(dp, 5 * s, col::warm, 16);
        dl->AddLine(ImVec2(dp.x, tr.Max.y), dp, IM_COL32(255, 160, 64, 80), 1.0f);
    }

    // ---- GR history
    ImGui::SameLine(0, 10 * s);
    const ImVec2 p1 = ImGui::GetCursorScreenPos();
    const float hw = avail.x - sq - 10 * s - 70 * s;
    const ImRect hr(p1, ImVec2(p1.x + hw, p1.y + sq));
    ImGui::Dummy(hr.GetSize());
    plotFrame(dl, hr);
    dl->PushClipRect(hr.Min, hr.Max, true);
    const DbAxis lvl{hr.Min.y, hr.Max.y, -72.0f, 0.0f};
    dbGrid(dl, hr, lvl, 12.0f, true);
    const int cols = std::max(1, (int)(hr.GetWidth() / 2));
    static std::vector<Column> cs;
    aggregate(a, 6.0f, cols, cs);
    const float cw = hr.GetWidth() / cols;
    const float grScale = hr.GetHeight() / 24.0f;   // GR drawn from the top, 24 dB full scale
    for (int i = 0; i < cols; ++i) {
        if (!cs[i].valid) continue;
        const float x = hr.Min.x + i * cw;
        if (cs[i].compIn > -120) dl->AddRectFilled(ImVec2(x, lvl.toY(cs[i].compIn)), ImVec2(x + cw + 0.5f, hr.Max.y), IM_COL32(150, 165, 185, 60));
        if (cs[i].gr < -0.05f) dl->AddRectFilled(ImVec2(x, hr.Min.y), ImVec2(x + cw + 0.5f, hr.Min.y - cs[i].gr * grScale), IM_COL32(255, 160, 64, 150));
    }
    ImGui::PushFont(fontSmall());
    dl->AddText(ImVec2(hr.Max.x - 150 * s, hr.Min.y + 4 * s), col::warm, "gain reduction (24 dB scale)");
    ImGui::PopFont();
    dl->PopClipRect();

    // ---- GR meter
    ImGui::SameLine(0, 10 * s);
    ImGui::BeginGroup();
    const float gr = recentMax(a, 0.05f, &HistoryEntry::compGrDb) > -0.01f ? 0.0f : [&] {
        float m = 0.0f;
        const int n = a.histCount(), k = std::min(n, (int)(0.05f * a.entriesPerSecond()));
        for (int i = n - k; i < n; ++i) m = std::min(m, a.histAt(i).compGrDb);
        return m;
    }();
    const ImVec2 mp = ImGui::GetCursorScreenPos();
    const float mh = sq - 20 * s, mw = 22 * s;
    dl->AddRectFilled(mp, ImVec2(mp.x + mw, mp.y + mh), col::plotBg, 3 * s);
    dl->AddRectFilled(mp, ImVec2(mp.x + mw, mp.y + std::min(mh, -gr / 24.0f * mh)), col::warm, 3 * s);
    ImGui::Dummy(ImVec2(mw, mh));
    ImGui::Text("%.1f", gr);
    ImGui::EndGroup();

    // ---- knobs
    ImGui::Spacing();
    ch |= Knob("thr", "THRESHOLD", &c.thresholdDb, -60, 0, -22, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("ratio", "RATIO", &c.ratio, 1, 20, 3, "%.1f:1", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("knee", "KNEE", &c.kneeDb, 0, 24, 6, "%.1f dB");
    ImGui::SameLine();
    ch |= Knob("att", "ATTACK", &c.attackMs, 0.1f, 100, 5, "%.1f ms", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("rel", "RELEASE", &c.releaseMs, 10, 1000, 90, "%.0f ms", Scale::Log);
    ImGui::SameLine();
    ch |= Knob("mk", "MAKEUP", &c.makeupDb, -12, 24, 0, "%+.1f dB");
    ImGui::SameLine();
    float mix = c.mix * 100.0f;
    if (Knob("mix", "MIX", &mix, 0, 100, 100, "%.0f %%")) { c.mix = mix / 100.0f; ch = true; }
    ImGui::SameLine(0, 18 * s);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, 14 * s));
    ch |= PillToggle("Auto makeup", &c.autoMakeup);
    ImGui::TextDisabled("total makeup %+.1f dB", Compressor::effectiveMakeupDb(c));
    ImGui::EndGroup();
    if (ch) a.commit();
}

// =================================================================== COLOR

void colorView(App& a) {
    const float s = S();
    auto& sp = a.p.sat;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    header("COLOR", "Multiband saturation. Drag the crossovers, click a band to edit it.");
    bool ch = false;

    // ---- toolbar: bands / oversampling / cpu
    Caption("BANDS");
    ImGui::SameLine();
    if (ImGui::Button("-", ImVec2(24 * s, 0)) && sp.numBands > 1) { --sp.numBands; ch = true; }
    ImGui::SameLine();
    ImGui::Text("%d", sp.numBands);
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(24 * s, 0)) && sp.numBands < kSatMaxBands) { ++sp.numBands; ch = true; }
    ImGui::SameLine(0, 20 * s);
    Caption("OVERSAMPLING");
    ImGui::SameLine();
    int os = sp.oversampling;
    const char* osNames[] = {"Off", "2x", "4x"};
    if (Segmented("os", &os, osNames, 3, 150 * s)) { sp.oversampling = os; ch = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reduces aliasing (harshness) from heavy drive. 2x adds ~0.65 ms latency.");
    ImGui::SameLine(0, 20 * s);
    ch |= PillToggle("Auto gain", &sp.autoGain);
    ImGui::SameLine(0, 20 * s);
    const float load = a.shared().tel.moduleLoad[kModColor].load(std::memory_order_relaxed) * 100.0f;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(toVec4(load > 1.0f ? col::warm : col::textDim), "CPU %.3f%% of one core  (%.3f%% per band)", load,
                       load / std::max(1, sp.numBands));
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("Cost grows with bands x oversampling. Benchmark (one modern desktop core):");
        if (ImGui::BeginTable("cost", 5, ImGuiTableFlags_Borders)) {
            const char* hdr[] = {"", "1 band", "2 bands", "3 bands", "6 bands"};
            for (auto* h : hdr) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            const float t[3][4] = {{0.05f, 0.07f, 0.10f, 0.29f}, {0.13f, 0.17f, 0.25f, 0.66f}, {0.23f, 0.32f, 0.48f, 1.32f}};
            for (int r = 0; r < 3; ++r) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(osNames[r]);
                for (int c = 0; c < 4; ++c) {
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f%%", t[r][c]);
                }
            }
            ImGui::EndTable();
        }
        ImGui::TextUnformatted("While the gate is closed, Color sleeps and costs nothing.");
        ImGui::EndTooltip();
    }
    a.satBand = std::clamp(a.satBand, 0, sp.numBands - 1);

    // ---- band display
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float plotH = std::max(120.0f * s, avail.y - knobRowH() - 16 * s);
    const float curveW = std::min(plotH, avail.x * 0.28f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImRect r(p0, ImVec2(p0.x + avail.x - curveW - 10 * s, p0.y + plotH));
    ImGui::InvisibleButton("##bands", r.GetSize());
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis spAx{r.Min.y, r.Max.y, -90.0f, 6.0f};
    plotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    // band regions
    float edges[kSatMaxBands + 1];
    edges[0] = fx.fmin;
    for (int k = 0; k < sp.numBands - 1; ++k) edges[k + 1] = sp.crossoverHz[k];
    edges[sp.numBands] = fx.fmax;
    for (int b = 0; b < sp.numBands; ++b) {
        const bool sel = b == a.satBand;
        dl->AddRectFilled(ImVec2(fx.toX(edges[b]), r.Min.y), ImVec2(fx.toX(edges[b + 1]), r.Max.y),
                          bandColor(b, sel ? 34 : sp.bands[b].enabled ? 16 : 5));
    }
    drawFreqGrid(dl, fx, r.Min.y, r.Max.y, true);
    std::vector<ImVec2> post;
    for (float x = r.Min.x; x < r.Max.x; x += 2.0f) post.emplace_back(x, spAx.toY(a.postSpec.levelDb(fx.toFreq(x), fx.toFreq(x + 2))));
    dl->AddPolyline(post.data(), (int)post.size(), IM_COL32(220, 228, 240, 110), 0, 1.2f * s);
    // labels
    ImGui::PushFont(fontSmall());
    for (int b = 0; b < sp.numBands; ++b) {
        const SatBand& sb = sp.bands[b];
        char t[48];
        std::snprintf(t, sizeof(t), "%d  %s", b + 1, sb.enabled ? toString((SatStyle)sb.style) : "off");
        const float x0 = fx.toX(edges[b]) + 6 * s;
        dl->AddText(ImVec2(x0, r.Min.y + 6 * s), bandColor(b), t);
        std::snprintf(t, sizeof(t), "drive %+.1f dB", sb.driveDb);
        dl->AddText(ImVec2(x0, r.Min.y + 22 * s), col::textDim, t);
    }
    ImGui::PopFont();
    // crossover handles
    static int drag = -1;
    const ImVec2 m = io.MousePos;
    int hot = -1;
    for (int k = 0; k < sp.numBands - 1; ++k)
        if (std::fabs(fx.toX(sp.crossoverHz[k]) - m.x) < 6 * s) hot = k;
    if (ImGui::IsItemActivated()) {
        drag = hov ? hot : -1;
        if (drag < 0 && hov) {
            const float f = fx.toFreq(m.x);
            for (int b = 0; b < sp.numBands; ++b)
                if (f >= edges[b] && f < edges[b + 1]) a.satBand = b;
        }
    }
    if (!act) drag = -1;
    if (hot >= 0 || drag >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (drag >= 0 && io.MouseDelta.x != 0) {
        const float lo = drag > 0 ? sp.crossoverHz[drag - 1] * 1.12f : 30.0f;
        const float hi = drag < sp.numBands - 2 ? sp.crossoverHz[drag + 1] / 1.12f : 18000.0f;
        sp.crossoverHz[drag] = std::clamp(fx.toFreq(m.x), lo, hi);
        ch = true;
    }
    for (int k = 0; k < sp.numBands - 1; ++k) {
        const float x = fx.toX(sp.crossoverHz[k]);
        dl->AddLine(ImVec2(x, r.Min.y), ImVec2(x, r.Max.y), k == hot || k == drag ? col::white : IM_COL32(255, 255, 255, 120),
                    (k == drag ? 2.5f : 1.5f) * s);
        const std::string f = formatFreq(sp.crossoverHz[k]);
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(x + 4 * s, r.Max.y - 30 * s), col::text, f.c_str());
        ImGui::PopFont();
    }
    dl->PopClipRect();

    // ---- transfer curve of the selected band
    ImGui::SameLine(0, 10 * s);
    const ImVec2 cp = ImGui::GetCursorScreenPos();
    const ImRect cr(cp, ImVec2(cp.x + curveW, cp.y + plotH));
    ImGui::Dummy(cr.GetSize());
    plotFrame(dl, cr);
    {
        const SatBand& sb = sp.bands[a.satBand];
        const float drive = std::exp(sb.driveDb * 0.115129f);
        const float g = sp.autoGain ? Saturator::autoGainFor(sb) : 1.0f;
        auto X = [&](float v) { return cr.Min.x + (v + 1) * 0.5f * cr.GetWidth(); };
        auto Y = [&](float v) { return cr.Max.y - (std::clamp(v, -1.2f, 1.2f) / 1.2f + 1) * 0.5f * cr.GetHeight(); };
        dl->AddLine(ImVec2(cr.Min.x, Y(0)), ImVec2(cr.Max.x, Y(0)), col::grid);
        dl->AddLine(ImVec2(X(0), cr.Min.y), ImVec2(X(0), cr.Max.y), col::grid);
        dl->AddLine(ImVec2(X(-1), Y(-1)), ImVec2(X(1), Y(1)), col::gridStrong);
        std::vector<ImVec2> pts;
        const float off = Saturator::shape((SatStyle)sb.style, 0.0f, sb.bias);
        for (int i = 0; i <= 120; ++i) {
            const float v = -1.0f + 2.0f * i / 120.0f;
            const float y = (Saturator::shape((SatStyle)sb.style, v * drive, sb.bias) - off) * g;
            pts.emplace_back(X(v), Y(v + (y - v) * sb.mix));
        }
        dl->AddPolyline(pts.data(), (int)pts.size(), bandColor(a.satBand), 0, 2.2f * s);
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(cr.Min.x + 6 * s, cr.Min.y + 4 * s), col::textDim, "transfer curve");
        ImGui::PopFont();
    }

    // ---- band + global controls
    ImGui::Spacing();
    SatBand& sb = sp.bands[a.satBand];
    const ImU32 bc = bandColor(a.satBand);
    ImGui::BeginGroup();
    ImGui::PushFont(fontBold());
    ImGui::TextColored(toVec4(bc), "BAND %d", a.satBand + 1);
    ImGui::PopFont();
    ch |= PowerButton("bandon", &sb.enabled, ImGui::GetFrameHeight());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120 * s);
    if (ImGui::BeginCombo("##style", toString((SatStyle)sb.style))) {
        for (int t = 0; t < (int)SatStyle::Count; ++t)
            if (ImGui::Selectable(toString((SatStyle)t), sb.style == t)) { sb.style = t; ch = true; }
        ImGui::EndCombo();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, 12 * s);
    ch |= Knob("drive", "DRIVE", &sb.driveDb, 0, 36, 6, "%.1f dB", Scale::Linear, bc);
    ImGui::SameLine();
    ch |= Knob("bias", "BIAS", &sb.bias, -1, 1, 0, "%+.2f", Scale::Linear, bc);
    ImGui::SameLine();
    float bm = sb.mix * 100.0f;
    if (Knob("bmix", "BAND MIX", &bm, 0, 100, 100, "%.0f %%", Scale::Linear, bc)) { sb.mix = bm / 100.0f; ch = true; }
    ImGui::SameLine();
    ch |= Knob("bout", "BAND LEVEL", &sb.outputDb, -24, 12, 0, "%+.1f dB", Scale::Linear, bc);
    ImGui::SameLine(0, 30 * s);
    float gm = sp.mix * 100.0f;
    if (Knob("gmix", "MIX", &gm, 0, 100, 100, "%.0f %%")) { sp.mix = gm / 100.0f; ch = true; }
    ImGui::SameLine();
    ch |= Knob("gout", "OUTPUT", &sp.outputDb, -24, 12, 0, "%+.1f dB");
    if (ch) a.commit();
}

// =================================================================== OUTPUT

void outputView(App& a) {
    const float s = S();
    auto& o = a.p.output;
    header("OUTPUT", nullptr);
    ImGui::Spacing();
    HMeter(a.outDb, a.outHold, ImVec2(ImGui::GetContentRegionAvail().x, 20 * s));
    ImGui::Text("Peak %.1f dBFS", a.outHold);
    ImGui::Spacing();
    bool ch = Knob("gain", "GAIN", &o.gainDb, -24, 12, 0, "%+.1f dB");
    ImGui::SameLine(0, 20 * s);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, 18 * s));
    ch |= PillToggle("Soft clip (safety)", &o.softClip);
    ImGui::EndGroup();
    if (ch) a.commit();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    Caption("HOW TO USE THE PROCESSED MIC");
    ImGui::TextWrapped(
        "Set SEND TO (top bar) to a virtual input, e.g. \"Voicemeeter Input (VAIO)\" or \"CABLE Input\". "
        "Apps then pick the matching virtual output as their microphone (e.g. \"Voicemeeter Out B1\" or \"CABLE Output\"). "
        "To just listen to yourself, choose your headphones instead.");
    ImGui::Spacing();
    ImGui::TextWrapped(
        "Coming next: the GibAudio APO, which processes the mic inside Windows itself (like Equalizer APO), "
        "so no virtual cable is needed and latency drops to the audio engine's own buffer.");
    ImGui::Spacing();
    ImGui::TextDisabled("DSP latency %.2f ms  ·  estimated end-to-end %.1f ms", a.shared().tel.latencyMs.load(), a.status.estLatencyMs);
}

} // namespace gib::ui
