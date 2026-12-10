// gibAudio - module views. Each one fills the area under the module header with
// titled panels: displays on top, a row of control panels at the bottom.
#include "dsp/Compressor.h"
#include "dsp/Equalizer.h"
#include "dsp/Saturator.h"
#include "ui/App.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }
float gapPx() { return std::floor(8.0f * S()); }
int glowA(int a) { return std::clamp((int)((float)a * spec().glow + 0.5f), 0, 255); }
// Height of a control panel that holds one row of knobs.
float ctrlRowH() { return PanelHeaderH() + KnobSize().y + std::floor(14.0f * S()); }
// Width of a control panel that holds n knobs.
float knobPanelW(int n, float cell = 84.0f) { return std::floor(((float)n * cell + 16.0f) * S()); }

ImRect contentArea() {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 a = ImGui::GetContentRegionAvail();
    return ImRect(p, ImVec2(p.x + std::floor(a.x), p.y + std::floor(a.y)));
}

// Lays knobs out left to right inside a panel's content rect.
struct KnobRow {
    float x, y, cell;
    KnobRow(const ImRect& r, int n, float maxCell = 84.0f) {
        cell = std::floor(std::min(r.GetWidth() / (float)n, maxCell * S()));
        x = r.Min.x + std::floor((r.GetWidth() - cell * (float)n) * 0.5f);
        y = r.Min.y + std::floor((r.GetHeight() - KnobSize().y) * 0.5f);
    }
    KnobStyle style(const char* tip, ImU32 color = 0) const {
        KnobStyle k;
        k.tip = tip;
        k.color = color;
        k.width = cell / S();
        return k;
    }
    void place() {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        x += cell;
    }
};

void dbGrid(ImDrawList* dl, const ImRect& r, const DbAxis& ax, float step, bool labels, bool rightSide = false) {
    ImGui::PushFont(fontTiny());
    for (float d = std::ceil(ax.dbMin / step) * step; d <= ax.dbMax + 0.01f; d += step) {
        const float y = std::floor(ax.toY(d)) + 0.5f;
        dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), d == 0.0f ? col::gridStrong : col::grid);
        if (labels) {
            char b[16];
            std::snprintf(b, sizeof(b), "%+.0f", d);
            if (d == 0.0f) std::snprintf(b, sizeof(b), "0 dB");
            const float tx = rightSide ? r.Max.x - ImGui::CalcTextSize(b).x - 5 * S() : r.Min.x + 5 * S();
            if (y - 13 * S() > r.Min.y) dl->AddText(ImVec2(tx, y - 13 * S()), col::textDim, b);
        }
    }
    ImGui::PopFont();
}

// Wrapped helper text filling a panel's content rect.
void panelText(const ImRect& r, const char* text, bool small = false, ImU32 color = col::textDim) {
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x + 2 * S(), r.Min.y));
    ImGui::PushClipRect(r.Min, r.Max, true);
    ImGui::PushTextWrapPos(r.Max.x - ImGui::GetWindowPos().x);
    ImGui::PushFont(small ? fontSmall() : ImGui::GetIO().Fonts->Fonts[0]);
    ImGui::TextColored(toVec4(color), "%s", text);
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    ImGui::PopClipRect();
}

// Aggregates the history into one value per pixel column.
struct Column {
    float in = -120, out = -120, det = -120, gain = 0, compIn = -120, gr = 0, boost = 0;
    bool open = true, valid = false;
};
void aggregate(const App& a, float seconds, int cols, std::vector<Column>& outCols) {
    outCols.assign((size_t)cols, Column{});
    const int n = a.histCount();
    const float per = seconds * a.entriesPerSecond() / (float)cols;
    const int visible = (int)(seconds * a.entriesPerSecond());
    for (int c = 0; c < cols; ++c) {
        const int i0 = n - visible + (int)((float)c * per), i1 = n - visible + (int)((float)(c + 1) * per);
        Column& col = outCols[(size_t)c];
        bool anyOpen = false;
        for (int i = std::max(0, i0); i < std::min(n, std::max(i1, i0 + 1)); ++i) {
            const HistoryEntry& h = a.histAt(i);
            col.in = std::max(col.in, h.inDb);
            col.out = std::max(col.out, h.outDb);
            col.det = std::max(col.det, h.gateDetDb);
            col.gain = col.valid ? std::min(col.gain, h.gateGainDb) : h.gateGainDb;
            col.compIn = std::max(col.compIn, h.compInDb);
            col.gr = std::min(col.gr, h.compGrDb);
            col.boost = std::max(col.boost, h.compGrDb);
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

// Live waveform (min/max per pixel column) of one of the scope rings.
void drawScope(ImDrawList* dl, const ImRect& r, const LatestRing<float, kScopeSize>& ring, ImU32 color, float fs) {
    static std::vector<float> buf(kScopeSize);
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    const float cy = std::floor(r.GetCenter().y) + 0.5f, half = r.GetHeight() * 0.5f - 6 * s;
    ImGui::PushFont(fontTiny());
    // Square-root amplitude scale: quiet speech stays visible. 0 dBFS = edge, -12 dB = half way, -24 dB = a quarter.
    auto warp = [](float v) { return v < 0.0f ? -std::sqrt(std::min(1.0f, -v)) : std::sqrt(std::min(1.0f, v)); };
    for (float lv : {1.0f, 0.5f, 0.25f, -0.25f, -0.5f, -1.0f}) {
        const float y = std::floor(cy - lv * half) + 0.5f;
        dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), col::grid);
    }
    dl->AddText(ImVec2(r.Min.x + 5 * s, cy - half + 1 * s), col::textDim, "0 dBFS");
    dl->AddText(ImVec2(r.Min.x + 5 * s, cy - half * 0.5f + 1 * s), col::textDim, "-12");
    dl->AddText(ImVec2(r.Min.x + 5 * s, cy - half * 0.25f + 1 * s), col::textDim, "-24");
    {
        char span[32];
        std::snprintf(span, sizeof(span), "last %.0f ms", (float)kScopeSize / fs * 1000.0f);
        dl->AddText(ImVec2(r.Max.x - ImGui::CalcTextSize(span).x - 6 * s, r.Max.y - 16 * s), col::textDim, span);
    }
    ImGui::PopFont();
    dl->AddLine(ImVec2(r.Min.x, cy), ImVec2(r.Max.x, cy), col::gridStrong);
    const uint32_t n = kScopeSize;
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
    dl->PopClipRect();
    PlotFrameBorder(dl, r);
}

} // namespace

// =================================================================== INPUT

void inputView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& in = a.p.input;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx();
    const float topH = std::floor(200 * s);
    const float trimW = std::floor(250 * s);
    bool ch = false;

    // ---- channels
    const ImRect chR(area.Min, ImVec2(area.Max.x - trimW - gap, area.Min.y + topH));
    const ImRect c = Panel(dl, chR, "CHANNELS FROM YOUR DEVICE");
    const char* chNames[2] = {"L   Input 1", "R   Input 2"};
    const float labelW = 86 * s, readW = 78 * s, rowH = 44 * s;
    for (int i = 0; i < 2; ++i) {
        const float y = c.Min.y + 4 * s + (float)i * rowH;
        const bool used = in.channelMode == 2 || in.channelMode == i;
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(c.Min.x + 4 * s, y + 3 * s), used ? col::text : col::textFaint, chNames[i]);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + labelW, y));
        HMeter(a.rawDb[i], a.rawHold[i], ImVec2(c.GetWidth() - labelW - readW - 4 * s, 38 * s), true);
        char b[24];
        if (a.rawHold[i] > -99.0f) std::snprintf(b, sizeof(b), "%.1f dB", a.rawHold[i]);
        else std::snprintf(b, sizeof(b), "-inf dB");
        const ImVec2 ts = ImGui::CalcTextSize(b);
        dl->AddText(ImVec2(c.Max.x - ts.x - 2 * s, y + 3 * s), used ? col::text : col::textDim, b);
    }
    const float selY = c.Min.y + 2 * rowH + 14 * s;
    ImGui::PushFont(fontSmallBold());
    dl->AddText(ImVec2(c.Min.x + 4 * s, selY + (ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f + 1 * s), col::textDim, "USE");
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(c.Min.x + labelW, selY));
    int mode = in.channelMode;
    const char* modes[] = {"Left only", "Right only", "Left + Right"};
    if (Segmented("mode", &mode, modes, 3, 330 * s)) {
        in.channelMode = mode;
        ch = true;
    }
    Tip("Which device channel carries your mic. Most single-input USB interfaces report stereo with the mic on the left only.");
    // Auto-detect hint
    const float l = a.rawEnergy[0], r = a.rawEnergy[1];
    if (l > 1e-4f || r > 1e-4f) {
        const int suggested = l > r * 4.0f ? 0 : r > l * 4.0f ? 1 : 2;
        if (suggested != in.channelMode) {
            const float hx = c.Min.x + labelW + 330 * s + 16 * s;
            DrawIcon(dl, Icon::Warning, ImVec2(hx + 8 * s, selY + ImGui::GetFrameHeight() * 0.5f), 16 * s, col::warm);
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Signal is on %s.", suggested == 0 ? "the left channel only" : suggested == 1 ? "the right channel only" : "both channels");
            dl->AddText(ImVec2(hx + 22 * s, selY + (ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f), col::warm, msg);
            ImGui::SetCursorScreenPos(ImVec2(hx + 30 * s + ImGui::CalcTextSize(msg).x, selY));
            if (TextButton("Use that", Icon::Check, "Switch to the channel that actually carries signal.")) {
                in.channelMode = suggested;
                ch = true;
            }
        }
    }

    // ---- trim
    const ImRect trR(ImVec2(chR.Max.x + gap, area.Min.y), ImVec2(area.Max.x, area.Min.y + topH));
    const ImRect t = Panel(dl, trR, "TRIM");
    {
        KnobStyle ks;
        ks.diameter = 64.0f;
        ks.width = 110.0f;
        ks.tip = "Level into the chain. Aim for loud speech peaking around -12 dB on the IN meter.";
        const ImVec2 ksz = KnobSize(ks);
        ImGui::SetCursorScreenPos(ImVec2(t.Min.x + 2 * s, t.Min.y + std::floor((t.GetHeight() - ksz.y) * 0.5f)));
        ch |= Knob("gain", "GAIN", &in.gainDb, -24, 24, 0, Unit::DbSigned, Scale::Linear, ks);
        ImGui::SetCursorScreenPos(ImVec2(t.Min.x + ksz.x + 8 * s, t.GetCenter().y - ImGui::GetFrameHeight() * 0.5f));
        ch |= Toggle("Invert", &in.invertPolarity, "Flips the waveform's polarity. Only matters when this mic is mixed with another source.",
                     t.Max.x - (t.Min.x + ksz.x + 8 * s) - 2 * s);
    }

    // ---- scope
    const ImRect scR(ImVec2(area.Min.x, area.Min.y + topH + gap), area.Max);
    const ImRect sc = Panel(dl, scR, "WAVEFORM  ·  AFTER THE INPUT STAGE (WHAT THE CHAIN RECEIVES)");
    drawScope(dl, sc, a.shared().preScope, accent(220), a.sampleRate());

    if (ch) a.commit();
}

// =================================================================== DENOISE

void denoiseView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& d = a.p.denoise;
    auto& tel = a.shared().tel;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    bool ch = false;
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - ctrlH - gap));
    const float learnW = std::floor(286 * s);

    // ---- profile display
    const ImRect prR(top.Min, ImVec2(top.Max.x - learnW - gap, top.Max.y));
    const ImRect r = Panel(dl, prR, "NOISE PROFILE  ·  32 BANDS");
    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    const FreqAxis fx{r.Min.x, r.Max.x, 40.0f, 22000.0f};
    const float grH = std::floor(r.GetHeight() * 0.24f);   // top strip: reduction per band
    const DbAxis ax{r.Min.y + grH + 14 * s, r.Max.y - 18 * s, -100.0f, -10.0f};
    dbGrid(dl, ImRect(ImVec2(r.Min.x, ax.y0), r.Max), ax, 20.0f, true);
    const float grTop = r.Min.y + 16 * s, grBot = r.Min.y + grH;
    dl->AddLine(ImVec2(r.Min.x, grBot + 6 * s), ImVec2(r.Max.x, grBot + 6 * s), hl(30));
    const bool active = d.enabled && d.learned;
    float prevX = 0, prevFloorY = 0;
    ImGui::PushFont(fontTiny());
    for (int b = 0; b < kDenoiseBands; ++b) {
        const float fc = kDenoiseBandHz[b];
        const float fLo = b ? std::sqrt(fc * kDenoiseBandHz[b - 1]) : fc * fc / std::sqrt(fc * kDenoiseBandHz[1]);
        const float fHi = b < kDenoiseBands - 1 ? std::sqrt(fc * kDenoiseBandHz[b + 1]) : fc * fc / std::sqrt(fc * kDenoiseBandHz[b - 1]);
        const float x0 = std::floor(fx.toX(fLo)) + 3 * s, x1 = std::floor(fx.toX(fHi)) - 3 * s, xc = (x0 + x1) * 0.5f;
        const float level = tel.denoiseBandDb[b].load(std::memory_order_relaxed);
        const float gain = active ? tel.denoiseGainDb[b].load(std::memory_order_relaxed) : 0.0f;
        // column background
        dl->AddRectFilled(ImVec2(x0, ax.y0), ImVec2(x1, ax.y1), hl(6), 2 * s);
        // live level
        if (level > ax.dbMin && (active || a.learning()))
            GradRect(dl, ImVec2(x0, ax.toY(std::min(level, ax.dbMax))), ImVec2(x1, ax.y1), withAlpha(col::level, 120), withAlpha(col::levelLo, 50));
        if (d.learned) {
            const float fy = std::floor(ax.toY(std::clamp(d.floorDb[b], ax.dbMin, ax.dbMax))) + 0.5f;
            const float my = std::floor(ax.toY(std::clamp(d.floorDb[b] + d.marginDb, ax.dbMin, ax.dbMax))) + 0.5f;
            dl->AddRectFilled(ImVec2(x0, fy), ImVec2(x1, ax.y1), withAlpha(ac, 34));                       // noise
            dl->AddRectFilled(ImVec2(x0, my), ImVec2(x1, fy), withAlpha(ac, 14));                          // margin
            DashedHLine(dl, x0, x1, my, withAlpha(ac, 150), 1.0f * lw);
            dl->AddLine(ImVec2(x0, fy), ImVec2(x1, fy), ac, 2.0f * lw);
            if (b) dl->AddLine(ImVec2(prevX, prevFloorY), ImVec2(x0, fy), withAlpha(ac, 110), 1.0f * s);
            prevX = x1;
            prevFloorY = fy;
        }
        // reduction, hanging from the top
        const float gh = std::clamp(-gain / 24.0f, 0.0f, 1.0f) * (grBot - grTop);
        dl->AddRectFilled(ImVec2(x0, grTop), ImVec2(x1, grBot), hl(6), 2 * s);
        if (gh > 0.5f) GradRect(dl, ImVec2(x0, grTop), ImVec2(x1, grTop + gh), col::warmHi, col::warmLo);
        char t[16];
        if (gain < -0.05f) {
            std::snprintf(t, sizeof(t), "%.1f", gain);
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2(std::floor(xc - ts.x * 0.5f), std::min(grTop + gh + 2 * s, grBot - ts.y)), col::warm, t);
        }
        // band label
        if (fc >= 1000.0f) std::snprintf(t, sizeof(t), fc >= 10000.0f || std::fmod(fc, 1000.0f) < 1.0f ? "%.0fk" : "%.1fk", fc / 1000.0f);
        else std::snprintf(t, sizeof(t), "%.0f", fc);
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(std::floor(xc - ts.x * 0.5f), r.Max.y - 15 * s), col::textDim, t);
    }
    dl->AddText(ImVec2(r.Min.x + 6 * s, r.Min.y + 3 * s), col::warm, "REDUCTION PER BAND (dB)");
    dl->AddText(ImVec2(r.Max.x - ImGui::CalcTextSize("Hz").x - 6 * s, r.Max.y - 15 * s), col::textFaint, "Hz");
    ImGui::PopFont();
    if (!d.learned && !a.learning()) {
        ImGui::PushFont(fontBold());
        const char* m1 = "No noise profile yet";
        const ImVec2 ts = ImGui::CalcTextSize(m1);
        const ImVec2 c(r.GetCenter().x, (ax.y0 + ax.y1) * 0.5f);
        dl->AddText(ImVec2(std::floor(c.x - ts.x * 0.5f), c.y - ts.y - 2 * s), col::text, m1);
        ImGui::PopFont();
        const char* m2 = "Stay quiet and click \"Learn noise\" on the right. Until then this module does nothing.";
        const ImVec2 t2 = ImGui::CalcTextSize(m2);
        dl->AddText(ImVec2(std::floor(c.x - t2.x * 0.5f), c.y + 4 * s), col::textDim, m2);
    }
    dl->PopClipRect();
    PlotFrameBorder(dl, r);
    {
        float lx = prR.Max.x;
        PanelLegend(dl, prR, lx, withAlpha(ac, 120), "floor + sensitivity (dashed)");
        PanelLegend(dl, prR, lx, ac, "learned noise floor");
        PanelLegend(dl, prR, lx, withAlpha(col::level, 170), "live level");
    }

    // ---- learn
    const ImRect lR(ImVec2(prR.Max.x + gap, top.Min.y), top.Max);
    const ImRect lc = Panel(dl, lR, "LEARN YOUR ROOM");
    {
        float y = lc.Min.y + 4 * s;
        const float w = lc.GetWidth();
        const float bh = std::floor(44 * s);
        ImGui::SetCursorScreenPos(ImVec2(lc.Min.x, y));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * s, (bh - ImGui::GetFontSize()) * 0.5f));
        ImGui::PushFont(fontBold());
        if (a.learning()) {
            // progress bar in place of the button
            const float pr = std::clamp(a.learnProgress(), 0.0f, 1.0f);
            const ImRect br(ImVec2(lc.Min.x, y), ImVec2(lc.Min.x + w, y + bh));
            PlotFrame(dl, br);
            GradRect(dl, ImVec2(br.Min.x + 2 * s, br.Min.y + 2 * s), ImVec2(br.Min.x + 2 * s + (br.GetWidth() - 4 * s) * pr, br.Max.y - 2 * s),
                     mixCol(ac, col::white, 0.15f), mixCol(ac, col::bg, 0.35f), 3 * s);
            char t[48];
            std::snprintf(t, sizeof(t), "Listening...  %.0f %%", pr * 100.0f);
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2(std::floor(br.GetCenter().x - ts.x * 0.5f), std::floor(br.GetCenter().y - ts.y * 0.5f)), col::white, t);
            PlotFrameBorder(dl, br);
            ImGui::Dummy(br.GetSize());
        } else if (TextButton(d.learned ? "Learn noise again" : "Learn noise", Icon::Learn,
                              "Measures 4 seconds of your room's background noise. Stay quiet while it runs.", w, true)) {
            a.startLearn();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        y += bh + 10 * s;

        // status line with LED
        const ImU32 led = a.learning() ? col::warm : d.learned ? col::open : col::textFaint;
        dl->AddCircleFilled(ImVec2(lc.Min.x + 7 * s, y + 9 * s), 6.5f * s, withAlpha(led, 45), 16);
        dl->AddCircleFilled(ImVec2(lc.Min.x + 7 * s, y + 9 * s), 3.8f * s, led, 12);
        dl->AddText(ImVec2(lc.Min.x + 20 * s, y), a.learning() ? col::warm : col::text,
                    a.learning() ? "Stay quiet: measuring the room" : d.learned ? "Profile learned" : "No profile yet");
        y += 26 * s;
        panelText(ImRect(ImVec2(lc.Min.x, y), ImVec2(lc.Max.x, lc.Max.y - (d.learned ? 34 * s : 0))),
                  "1. Leave fans, PC and anything else that's normally on running.\n"
                  "2. Don't talk, type or move for 4 seconds.\n"
                  "3. Click the button. Denoise switches on by itself when it's done.\n\n"
                  "Learn again whenever your room or mic gain changes.");
        if (d.learned && !a.learning()) {
            ImGui::SetCursorScreenPos(ImVec2(lc.Min.x, lc.Max.y - ImGui::GetFrameHeight()));
            if (TextButton("Forget profile", Icon::Reset, "Deletes the learned noise floor. Denoise does nothing until you learn again. Can be undone.", w))
                a.clearLearnedProfile();
        }
    }

    // ---- controls
    const float by = top.Max.y + gap;
    float bx = area.Min.x;
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(2), area.Max.y));
        const ImRect c = Panel(dl, pr, "AMOUNT");
        KnobRow row(c, 2);
        row.place();
        ch |= Knob("red", "REDUCTION", &d.reductionDb, 0, 30, 10, Unit::Db, Scale::Linear,
                   row.style("How far noise is turned down, also underneath your voice. 8-14 dB sounds natural; more can sound watery."));
        row.place();
        ch |= Knob("margin", "SENSITIVITY", &d.marginDb, 0, 15, 3, Unit::Db, Scale::Linear,
                   row.style("Treat everything up to this far above the learned noise as noise. Raise it if noise remains behind your voice; lower it if your voice sounds thin or watery."));
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(2), area.Max.y));
        const ImRect c = Panel(dl, pr, "TIMING");
        KnobRow row(c, 2);
        row.place();
        ch |= Knob("att", "ATTACK", &d.attackMs, 0.5f, 50, 2, Unit::Ms, Scale::Log, row.style("How fast a frequency opens when your voice appears in it."));
        row.place();
        ch |= Knob("rel", "RELEASE", &d.releaseMs, 10, 500, 40, Unit::Ms, Scale::Log,
                   row.style("How fast noise is pulled back down as a word fades. Shorter = cleaner word endings; too short can sound grainy."));
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(2), area.Max.y));
        const ImRect c = Panel(dl, pr, "QUALITY");
        static const char* const q[] = {"Fast", "Quality"};
        int qi = d.quality ? 1 : 0;
        const float w = c.GetWidth() - 24.0f * S();
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 12.0f * S(), c.GetCenter().y - ImGui::GetFrameHeight()));
        if (Segmented("quality", &qi, q, 2, w)) {
            d.quality = qi;
            ch = true;
        }
        Tip("Fast: 256-point analysis, ~5 ms delay, coarser.\nQuality: 512-point analysis, ~11 ms delay, cleaner on low voices and hum.");
        char lat[64];
        std::snprintf(lat, sizeof(lat), "adds ~%.1f ms delay", (d.quality ? 512.0f : 256.0f) * 1000.0f / a.sampleRate());
        ImGui::PushFont(fontSmall());
        const ImVec2 ts = ImGui::CalcTextSize(lat);
        dl->AddText(ImVec2(c.GetCenter().x - ts.x * 0.5f, c.GetCenter().y + 8.0f * S()), col::textDim, lat);
        ImGui::PopFont();
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), area.Max);
        const ImRect c = Panel(dl, pr, "HOW IT WORKS");
        panelText(c, "Your voice is split into ~250 narrow frequency slices. Each slice is compared with the noise learned from your room: "
                     "slices that are mostly noise are turned down by up to REDUCTION, slices carrying your voice stay open. "
                     "Because voice and noise rarely share the same slice, noise is reduced underneath your words and in their tails, not only in pauses.\n\n"
                     "Best on steady noise (fans, PC, AC, hiss, hum). QUALITY adds ~11 ms delay, FAST ~5 ms.");
    }
    if (ch) a.commit();
}

// =================================================================== GATE

void aiView(App& a) {
    const float s = S();
    auto& d = a.p.ai;
    auto& tel = a.shared().tel;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    bool ch = false;
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - ctrlH - gap));
    const float sideW = std::floor(286 * s);
    const bool on = d.enabled && !a.p.bypassAll;
    const bool gateOn = a.p.gate.enabled != 0;
    const bool gateOpen = !gateOn || (a.histCount() && (a.histAt(a.histCount() - 1).flags & 1));
    const float voice = on ? tel.aiVoice.load(std::memory_order_relaxed) : 0.0f;
    const float red = on ? tel.aiReductionDb.load(std::memory_order_relaxed) : 0.0f;

    // ---- history: what the network hears, and what it removes (UI-side ring, ~30 Hz)
    constexpr int kN = 240;   // 8 s
    static float vh[kN] = {}, rh[kN] = {};
    static int head = 0;
    static double lastT = 0.0;
    const double now = ImGui::GetTime();
    while (now - lastT >= 1.0 / 30.0) {
        lastT = now - lastT > 1.0 ? now : lastT + 1.0 / 30.0;
        vh[head] = voice;
        rh[head] = red;
        head = (head + 1) % kN;
    }
    const ImRect hR(top.Min, ImVec2(top.Max.x - sideW - gap, top.Max.y));
    const ImRect r = Panel(dl, hR, "WHAT THE NETWORK HEARS  ·  LAST 8 SECONDS");
    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    {
        const float splitY = std::floor(r.Min.y + r.GetHeight() * 0.5f);
        const ImRect vr(ImVec2(r.Min.x, r.Min.y + 18 * s), ImVec2(r.Max.x, splitY - 6 * s));
        const ImRect rr(ImVec2(r.Min.x, splitY + 18 * s), ImVec2(r.Max.x, r.Max.y - 8 * s));
        dl->AddLine(ImVec2(r.Min.x, splitY), ImVec2(r.Max.x, splitY), hl(30));
        for (const float f : {0.0f, 0.5f, 1.0f}) {
            const float y = std::floor(vr.Max.y - f * vr.GetHeight()) + 0.5f;
            dl->AddLine(ImVec2(vr.Min.x, y), ImVec2(vr.Max.x, y), withAlpha(col::grid, f == 0.5f ? 120 : 200));
        }
        for (const float db : {0.0f, -20.0f, -40.0f}) {
            const float y = std::floor(rr.Min.y + (-db / 40.0f) * rr.GetHeight()) + 0.5f;
            dl->AddLine(ImVec2(rr.Min.x, y), ImVec2(rr.Max.x, y), withAlpha(col::grid, 200));
            char t[16];
            std::snprintf(t, sizeof(t), "%.0f dB", db);
            ImGui::PushFont(fontTiny());
            dl->AddText(ImVec2(rr.Max.x - ImGui::CalcTextSize(t).x - 6 * s, y - 12 * s), col::textFaint, t);
            ImGui::PopFont();
        }
        const float dx = r.GetWidth() / (float)(kN - 1);
        for (int i = 0; i + 1 < kN; ++i) {   // voice probability: filled columns
            const float v0 = vh[(head + i) % kN], v1 = vh[(head + i + 1) % kN];
            const float x0 = r.Min.x + dx * (float)i, x1 = x0 + dx;
            const float y0 = vr.Max.y - v0 * vr.GetHeight(), y1 = vr.Max.y - v1 * vr.GetHeight();
            dl->AddQuadFilled(ImVec2(x0, vr.Max.y), ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(x1, vr.Max.y), withAlpha(ac, 70));
            dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), ac, 1.5f * s);
            const float q0 = rr.Min.y + std::clamp(-rh[(head + i) % kN] / 40.0f, 0.0f, 1.0f) * rr.GetHeight();
            const float q1 = rr.Min.y + std::clamp(-rh[(head + i + 1) % kN] / 40.0f, 0.0f, 1.0f) * rr.GetHeight();
            dl->AddQuadFilled(ImVec2(x0, rr.Min.y), ImVec2(x0, q0), ImVec2(x1, q1), ImVec2(x1, rr.Min.y), withAlpha(col::warm, 60));
            dl->AddLine(ImVec2(x0, q0), ImVec2(x1, q1), col::warm, 1.5f * s);
        }
        ImGui::PushFont(fontTiny());
        dl->AddText(ImVec2(r.Min.x + 6 * s, r.Min.y + 3 * s), ac, "VOICE  (how sure the network is that you're talking)");
        dl->AddText(ImVec2(r.Min.x + 6 * s, splitY + 3 * s), col::warm, "REMOVED  (output vs input level)");
        ImGui::PopFont();
        if (!on) {
            const char* m1 = d.enabled ? "Bypassed" : "AI Denoise is off";
            const char* m2 = "Switch it on with the power button. It removes keyboard, fan, traffic and TV noise, and needs no learning.";
            ImGui::PushFont(fontBold());
            const ImVec2 ts = ImGui::CalcTextSize(m1);
            ImGui::PopFont();
            const ImVec2 t2 = ImGui::CalcTextSize(m2);
            const ImVec2 c = r.GetCenter();
            const float bw = std::max(ts.x, t2.x) * 0.5f + 18 * s, bh = (ts.y + t2.y) * 0.5f + 14 * s;
            dl->AddRectFilled(ImVec2(c.x - bw, c.y - bh), ImVec2(c.x + bw, c.y + bh), withAlpha(col::plotBg, 235), 6 * s);
            dl->AddRect(ImVec2(c.x - bw, c.y - bh), ImVec2(c.x + bw, c.y + bh), col::plotBorder, 6 * s);
            ImGui::PushFont(fontBold());
            dl->AddText(ImVec2(std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y - 2 * s)), col::text, m1);
            ImGui::PopFont();
            dl->AddText(ImVec2(std::floor(c.x - t2.x * 0.5f), std::floor(c.y + 4 * s)), col::textDim, m2);
        }
    }
    dl->PopClipRect();
    PlotFrameBorder(dl, r);

    // ---- status
    const ImRect sR(ImVec2(hR.Max.x + gap, top.Min.y), top.Max);
    const ImRect sc = Panel(dl, sR, "STATUS");
    {
        float y = sc.Min.y + 4 * s;
        auto row = [&](const char* label, const char* value, ImU32 vc) {
            ImGui::PushFont(fontSmall());
            dl->AddText(ImVec2(sc.Min.x, y + 3 * s), col::textDim, label);
            ImGui::PopFont();
            ImGui::PushFont(fontBold());
            const ImVec2 ts = ImGui::CalcTextSize(value);
            dl->AddText(ImVec2(sc.Max.x - ts.x, y), vc, value);
            ImGui::PopFont();
            y += 26 * s;
        };
        char t[64];
        const char* state = !on ? "off" : gateOpen ? "listening" : "resting";
        row("NETWORK", state, !on ? col::textFaint : gateOpen ? col::open : col::textDim);
        std::snprintf(t, sizeof(t), "%.0f %%", voice * 100.0f);
        row("VOICE", on ? t : "-", ac);
        std::snprintf(t, sizeof(t), "%.1f dB", red);
        row("REMOVED", on ? t : "-", col::warm);
        std::snprintf(t, sizeof(t), "+%.0f ms", d.enabled ? 30.0f : 0.0f);
        row("ADDED DELAY", t, col::text);
        std::snprintf(t, sizeof(t), "%.2f %%", tel.moduleLoad[kModAi].load(std::memory_order_relaxed) * 100.0f);
        row("CPU NOW", t, col::text);
        y += 6 * s;
        panelText(ImRect(ImVec2(sc.Min.x, y), sc.Max),
                  gateOn ? "The network only runs while the gate is open. Between phrases it rests and costs almost nothing."
                         : "The gate is off, so the network runs all the time (about 1 % of one core). Turn the gate on and it rests "
                           "between phrases.",
                  true);
    }

    // ---- controls
    const float by = top.Max.y + gap;
    float bx = area.Min.x;
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(1, 100.0f), area.Max.y));
        const ImRect c = Panel(dl, pr, "AMOUNT");
        KnobRow row(c, 1, 100.0f);
        row.place();
        ch |= Knob("strength", "STRENGTH", &d.strength, 0.0f, 1.0f, 1.0f, Unit::Percent, Scale::Linear,
                   row.style("How much of the cleaned voice you hear. 100 % = fully cleaned. Lower it to keep a little of the room "
                             "(at 50 % noise drops by about 6 dB) if your voice sounds processed."));
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), area.Max);
        const ImRect c = Panel(dl, pr, "HOW IT WORKS");
        panelText(c, "A small neural network (RNNoise, by Xiph) trained on thousands of hours of speech and noise decides, 100 times a "
                     "second and for each part of the spectrum, what is voice and what is noise. It handles noise that changes - "
                     "keyboards, fans, traffic, a TV - which the learned-profile Denoise can't, and needs no learning.\n\n"
                     "It sits after the gate and adds a fixed ~30 ms delay while on. Use it with or instead of Denoise.");
    }
    if (ch) a.commit();
}

void gateView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& g = a.p.gate;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    bool ch = false;
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - ctrlH - gap));
    const float detW = std::floor(96 * s);

    // ---- activity plot
    const ImRect actR(top.Min, ImVec2(top.Max.x - detW - gap, top.Max.y));
    const ImRect r = Panel(dl, actR, "GATE ACTIVITY  ·  LAST 6 SECONDS");
    ImGui::SetCursorScreenPos(r.Min);
    ImGui::InvisibleButton("##gateplot", r.GetSize());
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const DbAxis ax{r.Min.y + 6 * s, r.Max.y - 6 * s, -90.0f, 0.0f};

    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    const int cols = std::max(1, (int)(r.GetWidth() / 2));
    static std::vector<Column> cs;
    aggregate(a, 6.0f, cols, cs);
    const float cw = r.GetWidth() / (float)cols;
    // closed regions
    for (int c = 0; c < cols; ++c)
        if (cs[(size_t)c].valid && !cs[(size_t)c].open)
            dl->AddRectFilled(ImVec2(r.Min.x + (float)c * cw, r.Min.y), ImVec2(r.Min.x + (float)(c + 1) * cw + 1, r.Max.y), withAlpha(col::closed, 24));
    dbGrid(dl, r, ax, 12.0f, true);
    // input (what the gate hears) as a filled area
    for (int c = 0; c < cols; ++c)
        if (cs[(size_t)c].valid)
            dl->AddRectFilled(ImVec2(r.Min.x + (float)c * cw, ax.toY(cs[(size_t)c].det)), ImVec2(r.Min.x + (float)(c + 1) * cw + 0.5f, r.Max.y),
                              withAlpha(col::mic, spec().lightScreens ? 110 : 72));
    // output level + gate gain lines
    static std::vector<ImVec2> outPts, gainPts;
    outPts.clear();
    gainPts.clear();
    for (int c = 0; c < cols; ++c) {
        if (!cs[(size_t)c].valid) continue;
        const float x = r.Min.x + ((float)c + 0.5f) * cw;
        outPts.emplace_back(x, ax.toY(cs[(size_t)c].out));
        gainPts.emplace_back(x, ax.toY(cs[(size_t)c].gain));
    }
    if (outPts.size() > 1) dl->AddPolyline(outPts.data(), (int)outPts.size(), withAlpha(col::white, 210), 0, 1.4f * lw);
    if (gainPts.size() > 1) dl->AddPolyline(gainPts.data(), (int)gainPts.size(), withAlpha(col::open, spec().lightScreens ? 230 : 180), 0, 1.4f * lw);

    // threshold lines (draggable)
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
        else g.hysteresisDb = std::clamp(g.thresholdDb - db, 0.0f, 24.0f);
        ch = true;
    }
    const bool hiOpen = near == 1 || drag == 1, hiClose = near == 2 || drag == 2;
    dl->AddRectFilled(ImVec2(r.Min.x, yOpen), ImVec2(r.Max.x, yClose), withAlpha(ac, 14));
    dl->AddLine(ImVec2(r.Min.x, yOpen), ImVec2(r.Max.x, yOpen), ac, (hiOpen ? 3.0f : 2.0f) * lw);
    DashedHLine(dl, r.Min.x, r.Max.x, yClose, withAlpha(ac, 180), (hiClose ? 2.5f : 1.5f) * lw);
    // grips at the right edge
    for (int k = 0; k < 2; ++k) {
        const float y = k == 0 ? yOpen : yClose;
        const bool hi = k == 0 ? hiOpen : hiClose;
        const ImRect gr(ImVec2(r.Max.x - 16 * s, y - 7 * s), ImVec2(r.Max.x - 4 * s, y + 7 * s));
        dl->AddRectFilled(gr.Min, gr.Max, hi ? col::white : ac, 3 * s);
        for (float o : {-2.5f, 0.0f, 2.5f}) dl->AddLine(ImVec2(gr.Min.x + 3 * s, y + o * s), ImVec2(gr.Max.x - 3 * s, y + o * s), withAlpha(col::onAccent, 200));
    }
    char b[64];
    ImGui::PushFont(fontSmallBold());
    std::snprintf(b, sizeof(b), "OPEN  %.1f dB", g.thresholdDb);
    ImVec2 ts = ImGui::CalcTextSize(b);
    // dark chip behind each label so the traces passing underneath never cut through the text
    auto chip = [&](ImVec2 tp, ImU32 colr) {
        dl->AddRectFilled(ImVec2(tp.x - 4 * s, tp.y), ImVec2(tp.x + ts.x + 4 * s, tp.y + ts.y + 1 * s), withAlpha(col::plotBg, 215), 3 * s);
        dl->AddText(tp, colr, b);
    };
    chip(ImVec2(std::floor(r.Max.x - ts.x - 24 * s), std::floor(yOpen - ts.y - 4 * s)), ac);
    std::snprintf(b, sizeof(b), "CLOSE  %.1f dB", g.thresholdDb - g.hysteresisDb);
    ts = ImGui::CalcTextSize(b);
    chip(ImVec2(std::floor(r.Max.x - ts.x - 24 * s), std::floor(yClose + 4 * s)), withAlpha(ac, 230));
    ImGui::PopFont();
    dl->PopClipRect();
    PlotFrameBorder(dl, r);
    {
        float lx = actR.Max.x;
        PanelLegend(dl, actR, lx, withAlpha(col::closed, 130), "gate closed");
        PanelLegend(dl, actR, lx, withAlpha(col::open, 220), "gate gain");
        PanelLegend(dl, actR, lx, withAlpha(col::white, 230), "output level");
        PanelLegend(dl, actR, lx, withAlpha(col::mic, 190), "mic level (what the gate hears)");
    }
    if (hov && !drag && !near && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Drag the OPEN (solid) or CLOSE (dashed) line.\nThe gate opens when your level rises above OPEN\nand closes once it stays below CLOSE for the hold time.");

    // ---- detector meter + state
    const ImRect detR(ImVec2(actR.Max.x + gap, top.Min.y), top.Max);
    const ImRect dc = Panel(dl, detR, "DETECTOR");
    {
        const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
        static float det = -120, detHold = -120, holdT = 0;
        const float recent = recentMax(a, 0.05f, &HistoryEntry::gateDetDb);
        det = recent > det ? recent : std::max(recent, det - 0.5f);
        holdT += ImGui::GetIO().DeltaTime;
        if (recent >= detHold || holdT > 1.5f) {
            detHold = recent;
            holdT = 0;
        }
        const bool open = (last.flags & 1) != 0;
        const ImU32 lc = open ? col::open : col::closed;
        const ImRect lamp(dc.Min, ImVec2(dc.Max.x, dc.Min.y + 26 * s));
        dl->AddRectFilled(lamp.Min, lamp.Max, withAlpha(lc, 46), uiRound(4 * s));
        dl->AddRect(lamp.Min, lamp.Max, withAlpha(lc, 200), uiRound(4 * s));
        ImGui::PushFont(fontBold());
        const char* t = open ? "OPEN" : "CLOSED";
        const ImVec2 sz = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(std::floor(lamp.GetCenter().x - sz.x * 0.5f), std::floor(lamp.GetCenter().y - sz.y * 0.5f)), lc, t);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(dc.Min.x + 4 * s, lamp.Max.y + 8 * s));
        VMeter("LEVEL", det, detHold, ImVec2(dc.GetWidth() - 8 * s, dc.Max.y - lamp.Max.y - 8 * s), g.thresholdDb);
    }

    // ---- controls
    const float by = top.Max.y + gap;
    float bx = area.Min.x;
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(3), area.Max.y));
        const ImRect c = Panel(dl, pr, "THRESHOLD");
        KnobRow row(c, 3);
        row.place();
        ch |= Knob("thr", "OPEN", &g.thresholdDb, -90, 0, -48, Unit::Db, Scale::Linear,
                   row.style("The gate opens when the mic gets louder than this. Set it just above your background noise."));
        row.place();
        ch |= Knob("hys", "HYSTERESIS", &g.hysteresisDb, 0, 24, 6, Unit::Db, Scale::Linear,
                   row.style("How far below OPEN the level must fall before the gate may close. Stops chattering on quiet word endings."));
        row.place();
        ch |= Knob("range", "RANGE", &g.rangeDb, -90, 0, -70, Unit::Db, Scale::Linear,
                   row.style("How much the closed gate turns the mic down. -70 dB = silence, -20 dB = just quieter (more natural)."));
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(3), area.Max.y));
        const ImRect c = Panel(dl, pr, "TIMING");
        KnobRow row(c, 3);
        row.place();
        ch |= Knob("att", "ATTACK", &g.attackMs, 0.1f, 50, 1, Unit::Ms, Scale::Log, row.style("How fast the gate opens. Keep it short so word beginnings aren't clipped."));
        row.place();
        ch |= Knob("hold", "HOLD", &g.holdMs, 0, 500, 80, Unit::Ms, Scale::Linear,
                   row.style("How long the gate stays open after the level drops below CLOSE. Bridges short pauses between words."));
        row.place();
        ch |= Knob("rel", "RELEASE", &g.releaseMs, 5, 2000, 150, Unit::Ms, Scale::Log, row.style("How slowly the gate fades out when it closes."));
        bx = pr.Max.x + gap;
    }
    {
        const float w = std::floor(230 * s);
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + w, area.Max.y));
        const ImRect c = Panel(dl, pr, "SIDECHAIN FILTER");
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, c.GetCenter().y - ImGui::GetFrameHeight() * 0.5f));
        ch |= Toggle("High-pass", &g.sidechainHpEnabled, "The gate ignores everything below the cutoff when deciding to open: rumble, desk thumps, plosives.", 116 * s);
        KnobRow row(ImRect(ImVec2(c.Min.x + 122 * s, c.Min.y), c.Max), 1);
        row.place();
        ImGui::BeginDisabled(!g.sidechainHpEnabled);
        ch |= Knob("schp", "CUTOFF", &g.sidechainHpHz, 20, 1000, 120, Unit::Hz, Scale::Log, row.style("Frequencies below this don't count for the gate's decision. Your voice itself is not filtered."));
        ImGui::EndDisabled();
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), area.Max);
        const ImRect c = Panel(dl, pr, "QUICK SETUP");
        ImGui::SetCursorScreenPos(c.Min);
        if (TextButton("Set from noise floor", Icon::Bolt, "Stay quiet for 2 seconds, then click: sets OPEN 6 dB above the loudest background noise.",
                       std::min(c.GetWidth(), 220 * s), true)) {
            const float noise = recentMax(a, 2.0f, &HistoryEntry::gateDetDb);
            g.thresholdDb = std::clamp(noise + 6.0f, -80.0f, -10.0f);
            ch = true;
        }
        panelText(ImRect(ImVec2(c.Min.x, c.Min.y + ImGui::GetFrameHeight() + 8 * s), c.Max),
                  "Stay quiet for two seconds, then click: OPEN lands 6 dB above your loudest background noise.\n"
                  "Word endings cut off? Raise HOLD or RELEASE, or lower OPEN.", true);
    }
    if (ch) a.commit();
}

// =================================================================== EQ

void eqView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& eq = a.p.eq;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - ctrlH - gap));

    const ImRect r = Panel(dl, top, "FREQUENCY RESPONSE  ·  SPECTRUM BEFORE (GREY) AND AFTER (FILLED)");
    ImGui::SetCursorScreenPos(r.Min);
    ImGui::InvisibleButton("##eqplot", r.GetSize(), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis eqAx{r.Min.y + 8 * s, r.Max.y - 8 * s, -24.0f, 24.0f};
    const DbAxis spAx{r.Min.y, r.Max.y, -90.0f, 6.0f};
    const double fs = a.sampleRate();

    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    drawFreqGrid(dl, fx, r.Min.y, r.Max.y, true);
    dbGrid(dl, r, eqAx, 6.0f, true, true);

    // spectra
    const float step = 2.0f;
    static std::vector<ImVec2> pre, post, pts;
    pre.clear();
    post.clear();
    for (float x = r.Min.x; x < r.Max.x; x += step) {
        const float f0 = fx.toFreq(x), f1 = fx.toFreq(x + step);
        pre.emplace_back(x, spAx.toY(a.preSpec.levelDb(f0, f1)));
        const float yp = spAx.toY(a.postSpec.levelDb(f0, f1));
        post.emplace_back(x, yp);
        dl->AddRectFilledMultiColor(ImVec2(x, yp), ImVec2(x + step, r.Max.y), withAlpha(ac, 46), withAlpha(ac, 46), withAlpha(ac, 8), withAlpha(ac, 8));
    }
    dl->AddPolyline(pre.data(), (int)pre.size(), withAlpha(col::level, spec().lightScreens ? 130 : 80), 0, 1.0f * lw);
    dl->AddPolyline(post.data(), (int)post.size(), withAlpha(ac, 170), 0, 1.2f * lw);

    // band curves + total
    BiquadCoeffs cf[Equalizer::kMaxSections];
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
                dl->AddQuadFilled(ImVec2(pts[k].x, y0), pts[k], pts[k + 1], ImVec2(pts[k + 1].x, y0), bandColor(i, 44));
            dl->Flags = fl;
        }
        dl->AddPolyline(pts.data(), (int)pts.size(), bandColor(i, sel ? 210 : 95), 0, 1.2f * lw);
    }
    pts.clear();
    for (float x = r.Min.x; x <= r.Max.x; x += step)
        pts.emplace_back(x, eqAx.toY(std::clamp((float)Equalizer::responseDb(eq, fs, fx.toFreq(x)), -30.0f, 30.0f)));
    if (eq.enabled && spec().glow > 0.0f) dl->AddPolyline(pts.data(), (int)pts.size(), withAlpha(spec().lightScreens ? ac : IM_COL32_WHITE, glowA(40)), 0, 5.0f * lw);   // glow
    dl->AddPolyline(pts.data(), (int)pts.size(), eq.enabled ? col::white : col::textDim, 0, 2.2f * lw);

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
        if (d < best && (eq.bands[i].enabled || i == a.eqBand)) {
            best = d;
            hot = i;
        }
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
    ImGui::PushFont(fontSmallBold());
    for (int i = 0; i < kEqBands; ++i) {
        const EqBand& b = eq.bands[i];
        if (!b.enabled && i != a.eqBand) continue;
        const ImVec2 np = nodePos(i);
        const float rad = (i == hot || i == drag ? 10.0f : 8.5f) * s;
        if (b.enabled) {
            dl->AddCircleFilled(ImVec2(np.x, np.y + 1.5f * s), rad + 1 * s, shade(120), 24);
            dl->AddCircleFilled(np, rad, bandColor(i), 24);
            dl->AddCircle(np, rad, hl(90), 24, 1.0f * s);
        } else {
            dl->AddCircleFilled(np, rad, withAlpha(col::panelLo, 230), 24);
            dl->AddCircle(np, rad, bandColor(i, 180), 24, 1.5f * s);
        }
        if (i == a.eqBand) dl->AddCircle(np, rad + 3.5f * s, col::white, 24, 1.5f * s);
        char n[4];
        std::snprintf(n, sizeof(n), "%d", i + 1);
        const ImVec2 ts = ImGui::CalcTextSize(n);
        dl->AddText(ImVec2(std::floor(np.x - ts.x * 0.5f), std::floor(np.y - ts.y * 0.5f)), b.enabled ? col::onAccent : col::text, n);
    }
    ImGui::PopFont();
    if (hov && hot >= 0 && drag < 0) {
        const EqBand& b = eq.bands[hot];
        ImGui::SetTooltip("Band %d  ·  %s  ·  %s  ·  %+.1f dB  ·  Q %.2f\nDrag: frequency / gain   Wheel: Q   Double-click: on/off   Right-click: type", hot + 1,
                          toString((EqType)b.type), formatFreq(b.freq).c_str(), b.gainDb, b.q);
    } else if (hov && hot < 0 && drag < 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s  ·  %+.1f dB\nDouble-click to add a band here", formatFreq(fx.toFreq(m.x)).c_str(), eqAx.toDb(m.y));
    }
    dl->PopClipRect();
    PlotFrameBorder(dl, r);

    if (ImGui::BeginPopup("bandmenu")) {
        EqBand& b = eq.bands[menuBand];
        ImGui::PushFont(fontSmallBold());
        ImGui::TextColored(toVec4(bandColor(menuBand)), "BAND %d", menuBand + 1);
        ImGui::PopFont();
        ImGui::Separator();
        for (int t = 0; t < (int)EqType::Count; ++t)
            if (ImGui::MenuItem(toString((EqType)t), nullptr, b.type == t)) {
                b.type = t;
                ch = true;
            }
        if (b.type == (int)EqType::LowCut || b.type == (int)EqType::HighCut) {
            ImGui::Separator();
            for (int sl : {12, 24, 36, 48}) {
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d dB/oct", sl);
                if (ImGui::MenuItem(lbl, nullptr, b.slopeDbOct == sl)) {
                    b.slopeDbOct = sl;
                    ch = true;
                }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(b.enabled ? "Turn band off" : "Turn band on")) {
            b.enabled = !b.enabled;
            ch = true;
        }
        if (ImGui::MenuItem("Reset band to default")) {
            b = defaultVoiceParams().eq.bands[menuBand];
            ch = true;
        }
        ImGui::EndPopup();
    }

    // ---- controls
    const float by = top.Max.y + gap;
    float bx = area.Min.x;
    {   // band selector: 8 chips in two rows
        const float w = std::floor(196 * s);
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + w, area.Max.y));
        const ImRect c = Panel(dl, pr, "BANDS");
        const float cwid = std::floor((c.GetWidth() - 3 * 5 * s) / 4), chh = std::floor(30 * s);
        const float y0 = c.Min.y + std::floor((c.GetHeight() - 2 * chh - 6 * s - 20 * s) * 0.5f);
        ImGui::PushFont(fontBold());
        for (int i = 0; i < kEqBands; ++i) {
            const ImVec2 cp(c.Min.x + (float)(i % 4) * (cwid + 5 * s), y0 + (float)(i / 4) * (chh + 6 * s));
            ImGui::SetCursorScreenPos(cp);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##chip", ImVec2(cwid, chh))) a.eqBand = i;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                eq.bands[i].enabled = !eq.bands[i].enabled;
                ch = true;
            }
            const bool chov = ImGui::IsItemHovered();
            ImGui::PopID();
            const bool sel = i == a.eqBand, on = eq.bands[i].enabled != 0;
            const ImRect cr(cp, ImVec2(cp.x + cwid, cp.y + chh));
            const ImU32 bc = bandColor(i);
            if (on) GradRect(dl, cr.Min, cr.Max, mixCol(col::panel3, bc, sel ? 0.85f : 0.4f), mixCol(col::panel2, bc, sel ? (spec().light ? 0.8f : 0.6f) : 0.22f), uiRound(5 * s));
            else GradRect(dl, cr.Min, cr.Max, chov ? col::panel3 : col::panel2, spec().light ? col::btnLo : col::panelLo, uiRound(5 * s));
            dl->AddRect(cr.Min, cr.Max, sel ? col::white : on ? withAlpha(bc, 170) : hl(24), uiRound(5 * s), 0, sel ? 1.6f * s : 1.0f);
            char n[4];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            const ImVec2 ts = ImGui::CalcTextSize(n);
            dl->AddText(ImVec2(std::floor(cr.GetCenter().x - ts.x * 0.5f), std::floor(cr.GetCenter().y - ts.y * 0.5f)),
                        on ? (sel ? col::onAccent : col::white) : col::textFaint, n);
            if (chov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                const EqBand& b = eq.bands[i];
                ImGui::PushFont(io.Fonts->Fonts[0]);
                ImGui::SetTooltip("Band %d: %s, %s%s\nClick to select, double-click to turn on/off.", i + 1, toString((EqType)b.type), formatFreq(b.freq).c_str(),
                                  on ? "" : " (off)");
                ImGui::PopFont();
            }
        }
        ImGui::PopFont();
        ImGui::PushFont(fontTiny());
        const char* hint = "click: select  ·  double-click: on/off";
        dl->AddText(ImVec2(c.Min.x + std::floor((c.GetWidth() - ImGui::CalcTextSize(hint).x) * 0.5f), y0 + 2 * chh + 12 * s), col::textFaint, hint);
        ImGui::PopFont();
        bx = pr.Max.x + gap;
    }
    EqBand& b = eq.bands[a.eqBand];
    const ImU32 bc = bandColor(a.eqBand);
    const bool isCut = b.type == (int)EqType::LowCut || b.type == (int)EqType::HighCut;
    {
        const float colW = std::floor(186 * s);
        const float w = colW + knobPanelW(3);
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + w, area.Max.y));
        char title[48];
        std::snprintf(title, sizeof(title), "BAND %d  ·  %s", a.eqBand + 1, toString((EqType)b.type));
        for (char* q = title; *q; ++q) *q = (char)std::toupper((unsigned char)*q);
        const ImRect c = Panel(dl, pr, title, bc);
        setAccent(bc);
        const float fh = ImGui::GetFrameHeight();
        const float y0 = c.Min.y + std::floor((c.GetHeight() - 2 * fh - 10 * s) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, y0));
        ch |= PowerButton("bandon", &b.enabled, fh, bc);
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + fh + 10 * s, y0));
        if (ComboBegin("##type", toString((EqType)b.type), colW - fh - 22 * s)) {
            for (int t = 0; t < (int)EqType::Count; ++t)
                if (ImGui::Selectable(toString((EqType)t), b.type == t)) {
                    b.type = t;
                    ch = true;
                }
            ImGui::EndCombo();
        }
        Tip("Filter shape. Bell: boost/cut around a frequency. Shelf: everything above/below. Cut: remove everything beyond. Notch: remove one frequency.");
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, y0 + fh + 10 * s));
        ImGui::BeginDisabled(!isCut);
        int slopeIdx = std::clamp(b.slopeDbOct / 12 - 1, 0, 3);
        const char* slopes[] = {"12", "24", "36", "48"};
        if (Segmented("slope", &slopeIdx, slopes, 4, colW - 60 * s)) {
            b.slopeDbOct = (slopeIdx + 1) * 12;
            ch = true;
        }
        ImGui::EndDisabled();
        Tip("Steepness of a Low Cut / High Cut band, in dB per octave.");
        ImGui::PushFont(fontTiny());
        dl->AddText(ImVec2(c.Min.x + colW - 54 * s, y0 + fh + 10 * s + (fh - ImGui::GetFontSize()) * 0.5f), isCut ? col::textDim : col::textFaint, "dB/oct");
        ImGui::PopFont();

        KnobRow row(ImRect(ImVec2(c.Min.x + colW, c.Min.y), c.Max), 3);
        row.place();
        ch |= Knob("freq", "FREQUENCY", &b.freq, 20, 20000, defaultVoiceParams().eq.bands[a.eqBand].freq, Unit::Hz, Scale::Log,
                   row.style("Center / corner frequency of this band.", bc));
        const bool hasGain = !isCut && b.type != (int)EqType::Notch;
        row.place();
        ImGui::BeginDisabled(!hasGain);
        ch |= Knob("gain", "GAIN", &b.gainDb, -24, 24, 0, Unit::DbSigned, Scale::Linear, row.style("Boost or cut. Cut and notch bands have no gain.", bc));
        ImGui::EndDisabled();
        row.place();
        ImGui::BeginDisabled(isCut && b.slopeDbOct != 12);
        ch |= Knob("q", "Q", &b.q, 0.1f, 18, 0.707f, Unit::Q, Scale::Log, row.style("Width of the band: low Q = wide and gentle, high Q = narrow and surgical.", bc));
        ImGui::EndDisabled();
        setAccent(ac);
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, by), ImVec2(bx + knobPanelW(1, 96.0f), area.Max.y));
        const ImRect c = Panel(dl, pr, "OUTPUT");
        KnobRow row(c, 1, 96.0f);
        row.place();
        ch |= Knob("eqout", "EQ GAIN", &eq.outputDb, -24, 24, 0, Unit::DbSigned, Scale::Linear,
                   row.style("Level after the EQ. Use it to compensate when your boosts or cuts change the overall loudness."));
        bx = pr.Max.x + gap;
    }
    if (area.Max.x - bx > 150 * s) {
        const ImRect pr(ImVec2(bx, by), area.Max);
        const ImRect c = Panel(dl, pr, "ON THE GRAPH");
        panelText(c, "Drag a node: frequency and gain (Shift = fine)\n"
                     "Mouse wheel on a node: Q\n"
                     "Double-click empty space: new band\n"
                     "Double-click a node: on / off\n"
                     "Right-click a node: type, slope, reset");
    }
    if (ch) a.commit();
}

// =================================================================== COMPRESSOR

void compView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& c = a.p.comp;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    bool ch = false;
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - ctrlH - gap));
    const float lo = -80.0f;
    const bool lev = c.upEnabled != 0;

    // ---- gain map (transfer curve)
    const float side = std::min(top.GetHeight() - PanelHeaderH() - 16 * s, top.GetWidth() * 0.38f);
    const ImRect mapR(top.Min, ImVec2(top.Min.x + side + 16 * s, top.Max.y));
    const ImRect mc = Panel(dl, mapR, "GAIN MAP  ·  INPUT > OUTPUT LEVEL");
    const ImRect tr(ImVec2(mc.Min.x, mc.Min.y + std::floor((mc.GetHeight() - side) * 0.5f)), ImVec2(mc.Min.x + side, mc.Min.y + std::floor((mc.GetHeight() - side) * 0.5f) + side));
    ImGui::SetCursorScreenPos(tr.Min);
    ImGui::InvisibleButton("##curve", tr.GetSize());
    const bool act = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
    PlotFrame(dl, tr);
    dl->PushClipRect(tr.Min, tr.Max, true);
    auto X = [&](float db) { return tr.Min.x + (db - lo) / -lo * tr.GetWidth(); };
    auto Y = [&](float db) { return tr.Max.y - (db - lo) / -lo * tr.GetHeight(); };
    auto toDb = [&](float x) { return lo + (x - tr.Min.x) / tr.GetWidth() * -lo; };

    // zones of the leveler
    ImGui::PushFont(fontTiny());
    if (lev) {
        const float xf = X(c.floorDb), xt = X(c.upThresholdDb);
        // protected noise zone: hatched
        dl->AddRectFilled(tr.Min, ImVec2(xf, tr.Max.y), withAlpha(col::closed, 20));
        dl->PushClipRect(tr.Min, ImVec2(xf, tr.Max.y), true);
        for (float o = -tr.GetHeight(); o < xf - tr.Min.x; o += 9 * s)
            dl->AddLine(ImVec2(tr.Min.x + o, tr.Max.y), ImVec2(tr.Min.x + o + tr.GetHeight(), tr.Min.y), withAlpha(col::closed, 26));
        dl->PopClipRect();
        // leveling window
        dl->AddRectFilledMultiColor(ImVec2(xf, tr.Min.y), ImVec2(xt, tr.Max.y), withAlpha(col::boost, 40), withAlpha(col::boost, 40), withAlpha(col::boost, 12),
                                    withAlpha(col::boost, 12));
        auto zoneLabel = [&](float x0, float x1, const char* full, const char* brief, ImU32 colr) {
            const char* t = ImGui::CalcTextSize(full).x < x1 - x0 - 8 * s ? full : brief;
            const ImVec2 ts = ImGui::CalcTextSize(t);
            if (ts.x < x1 - x0 - 4 * s) dl->AddText(ImVec2(std::floor((x0 + x1 - ts.x) * 0.5f), tr.Min.y + 5 * s), colr, t);
        };
        zoneLabel(tr.Min.x, xf, c.belowRatio > 1.0f && c.belowRangeDb > 0.0f ? "QUIET SOUNDS PUSHED DOWN" : "PROTECTED NOISE ZONE", "NOISE", withAlpha(col::closedSoft, 230));
        zoneLabel(xf, xt, "LEVELING WINDOW", "LEVEL", col::boost);
    }
    for (float d = lo; d <= 0.0f; d += 10.0f) {
        const bool major = std::fmod(-d, 20.0f) < 0.5f;
        dl->AddLine(ImVec2(std::floor(X(d)) + 0.5f, tr.Min.y), ImVec2(std::floor(X(d)) + 0.5f, tr.Max.y), major ? col::grid : withAlpha(col::grid, (int)(col::grid >> 24) / 2));
        dl->AddLine(ImVec2(tr.Min.x, std::floor(Y(d)) + 0.5f), ImVec2(tr.Max.x, std::floor(Y(d)) + 0.5f), major ? col::grid : withAlpha(col::grid, (int)(col::grid >> 24) / 2));
        if (major && d > lo && d < 0.0f) {
            char b[8];
            std::snprintf(b, sizeof(b), "%.0f", d);
            dl->AddText(ImVec2(X(d) + 3 * s, tr.Max.y - 14 * s), col::textDim, b);
            dl->AddText(ImVec2(tr.Min.x + 4 * s, Y(d) - 13 * s), col::textDim, b);
        }
    }
    dl->AddText(ImVec2(tr.Max.x - ImGui::CalcTextSize("in dB").x - 5 * s, tr.Max.y - 14 * s), col::textFaint, "in dB");
    dl->AddText(ImVec2(tr.Min.x + 4 * s, tr.Min.y + (lev ? 18 * s : 4 * s)), col::textFaint, "out dB");
    ImGui::PopFont();
    dl->AddLine(ImVec2(X(lo), Y(lo)), ImVec2(X(0), Y(0)), col::gridStrong, 1.0f);

    // curve, with the gain it applies shaded against the 1:1 diagonal
    static std::vector<ImVec2> pts;
    pts.clear();
    for (float d = lo; d <= 0.0f; d += 0.5f) pts.emplace_back(X(d), Y(Compressor::staticCurveDb(c, d)));
    if (c.enabled) {
        const ImDrawListFlags fl = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        for (size_t k = 0; k + 1 < pts.size(); ++k) {
            const float d0 = lo + 0.5f * (float)k;
            const ImVec2 u0(pts[k].x, Y(d0)), u1(pts[k + 1].x, Y(d0 + 0.5f));
            const bool boost = pts[k].y + pts[k + 1].y < u0.y + u1.y;
            dl->AddQuadFilled(u0, pts[k], pts[k + 1], u1, boost ? withAlpha(col::boost, 60) : withAlpha(col::warm, 60));
        }
        dl->Flags = fl;
        if (spec().glow > 0.0f) dl->AddPolyline(pts.data(), (int)pts.size(), withAlpha(ac, glowA(50)), 0, 6.0f * lw);
    }
    dl->AddPolyline(pts.data(), (int)pts.size(), c.enabled ? col::white : col::textDim, 0, 2.2f * lw);

    // handles: threshold point, leveler floor + target lines
    static int drag = 0;   // 1 threshold, 2 floor, 3 target
    const ImVec2 m = ImGui::GetIO().MousePos;
    const ImVec2 tp(X(c.thresholdDb), Y(Compressor::staticCurveDb(c, c.thresholdDb)));
    int near = 0;
    if (hov) {
        if (std::hypot(m.x - tp.x, m.y - tp.y) < 12 * s) near = 1;
        else if (lev && std::fabs(m.x - X(c.upThresholdDb)) < 7 * s) near = 3;
        else if (lev && std::fabs(m.x - X(c.floorDb)) < 7 * s) near = 2;
    }
    if (ImGui::IsItemActivated()) drag = near ? near : 1;
    if (!act) drag = 0;
    if (drag && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const float d = toDb(m.x);
        if (drag == 1) c.thresholdDb = std::clamp(d, -60.0f, 0.0f);
        else if (drag == 2) c.floorDb = std::clamp(d, -80.0f, std::min(-20.0f, c.upThresholdDb - 3.0f));
        else c.upThresholdDb = std::clamp(d, std::max(-60.0f, c.floorDb + 3.0f), -6.0f);
        ch = true;
    }
    if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    ImGui::PushFont(fontTiny());
    if (lev) {
        auto handle = [&](float db, ImU32 colr, const char* name, bool hi, bool dashed, float labelY) {
            const float x = std::floor(X(db)) + 0.5f;
            if (dashed) DashedVLine(dl, x, tr.Min.y, tr.Max.y, colr, (hi ? 2.5f : 1.5f) * lw);
            else dl->AddLine(ImVec2(x, tr.Min.y), ImVec2(x, tr.Max.y), colr, (hi ? 2.5f : 1.5f) * lw);
            const ImRect gr(ImVec2(x - 6 * s, tr.Max.y - 40 * s), ImVec2(x + 6 * s, tr.Max.y - 20 * s));
            dl->AddRectFilled(gr.Min, gr.Max, hi ? col::white : colr, 3 * s);
            for (float o : {-3.0f, 0.0f, 3.0f}) dl->AddLine(ImVec2(x + o * s, gr.Min.y + 5 * s), ImVec2(x + o * s, gr.Max.y - 5 * s), withAlpha(col::onAccent, 200));
            char b[40];
            std::snprintf(b, sizeof(b), "%s %.0f dB", name, db);
            const ImVec2 ts = ImGui::CalcTextSize(b);
            const float lx = x + 9 * s + ts.x < tr.Max.x ? x + 9 * s : x - 9 * s - ts.x;
            dl->AddRectFilled(ImVec2(lx - 3 * s, labelY - 1 * s), ImVec2(lx + ts.x + 3 * s, labelY + ts.y + 1 * s), withAlpha(col::plotBg, 200), 2 * s);
            dl->AddText(ImVec2(lx, labelY), colr, b);
        };
        handle(c.floorDb, col::closedSoft, "FLOOR", near == 2 || drag == 2, true, tr.Max.y - 37 * s);
        handle(c.upThresholdDb, col::boost, "TARGET", near == 3 || drag == 3, false, tr.Max.y - 56 * s);
    }
    {
        DashedVLine(dl, std::floor(tp.x) + 0.5f, tr.Min.y, tr.Max.y, withAlpha(col::warm, 120), 1.0f * lw);
        char b[40];
        std::snprintf(b, sizeof(b), "THRESHOLD %.0f dB", c.thresholdDb);
        const ImVec2 ts = ImGui::CalcTextSize(b);
        const float lx = tp.x - 8 * s - ts.x > tr.Min.x + 30 * s ? tp.x - 8 * s - ts.x : tp.x + 10 * s;
        const float lyy = std::max(tr.Min.y + 20 * s, tp.y - 22 * s);
        dl->AddRectFilled(ImVec2(lx - 3 * s, lyy - 1 * s), ImVec2(lx + ts.x + 3 * s, lyy + ts.y + 1 * s), withAlpha(col::plotBg, 200), 2 * s);
        dl->AddText(ImVec2(lx, lyy), col::warm, b);
    }
    ImGui::PopFont();
    const bool hiT = near == 1 || drag == 1;
    dl->AddCircleFilled(ImVec2(tp.x, tp.y + 1.5f * s), (hiT ? 8.5f : 7.0f) * s, shade(130), 20);
    dl->AddCircleFilled(tp, (hiT ? 7.5f : 6.0f) * s, col::white, 20);
    dl->AddCircle(tp, (hiT ? 7.5f : 6.0f) * s, col::warm, 20, 2.0f * s);
    const float inNow = recentMax(a, 0.06f, &HistoryEntry::compInDb);
    if (inNow > lo) {
        const ImVec2 dp(X(inNow), Y(Compressor::staticCurveDb(c, inNow)));
        dl->AddLine(ImVec2(dp.x, tr.Max.y), dp, withAlpha(ac, 90), 1.0f);
        dl->AddCircleFilled(dp, 8 * s, withAlpha(ac, 60), 16);
        dl->AddCircleFilled(dp, 4.5f * s, ac, 16);
    }
    dl->PopClipRect();
    PlotFrameBorder(dl, tr);
    if (hov && !drag && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        const float d = std::clamp(toDb(m.x), lo, 0.0f);
        const float o = Compressor::staticCurveDb(c, d);
        ImGui::SetTooltip("In %.1f dB  >  out %.1f dB   (gain %+.1f dB, before makeup)\n%s", d, o, o - d,
                          near == 1 ? "Drag: compressor threshold" : near == 2 ? "Drag: leveler floor (nothing below it is boosted)"
                          : near == 3 ? "Drag: leveler target (quieter speech is lifted towards it)" : "Drag anywhere: compressor threshold");
    }

    // ---- gain meter (bipolar)
    const float meterW = std::floor(92 * s);
    const ImRect gmR(ImVec2(top.Max.x - meterW, top.Min.y), top.Max);
    const ImRect gm = Panel(dl, gmR, "GAIN");
    {
        float grMin = 0.0f, grMax = 0.0f;
        const int n = a.histCount(), k = std::min(n, (int)(0.05f * a.entriesPerSecond()));
        for (int i = n - k; i < n; ++i) {
            grMin = std::min(grMin, a.histAt(i).compGrDb);
            grMax = std::max(grMax, a.histAt(i).compGrDb);
        }
        const float gr = grMin < -0.05f ? grMin : grMax;
        const ImRect rd(gm.Min, ImVec2(gm.Max.x, gm.Min.y + 30 * s));
        dl->AddRectFilled(rd.Min, rd.Max, col::well, uiRound(4 * s));
        dl->AddRect(rd.Min, rd.Max, spec().hairline ? col::wellBorder : hl(20), uiRound(4 * s));
        char b[16];
        std::snprintf(b, sizeof(b), "%+.1f", std::fabs(gr) < 0.05f ? 0.0f : gr);
        ImGui::PushFont(fontBold());
        ImVec2 ts = ImGui::CalcTextSize(b);
        dl->AddText(ImVec2(std::floor(rd.GetCenter().x - ts.x * 0.5f), std::floor(rd.GetCenter().y - ts.y * 0.5f)),
                    gr < -0.05f ? col::warm : gr > 0.05f ? col::boost : col::textDim, b);
        ImGui::PopFont();
        const ImRect bar(ImVec2(gm.Min.x + 2 * s, rd.Max.y + 12 * s), ImVec2(gm.Min.x + std::floor(gm.GetWidth() * 0.42f), gm.Max.y - 6 * s));
        PlotFrame(dl, bar, PlotKind::Screen);
        const DbAxis gx{bar.Min.y + 3 * s, bar.Max.y - 3 * s, -24.0f, 24.0f};
        const float y0 = std::floor(gx.toY(0)) + 0.5f;
        if (gr < -0.05f) GradRect(dl, ImVec2(bar.Min.x + 2 * s, y0), ImVec2(bar.Max.x - 2 * s, gx.toY(std::max(gr, -24.0f))), col::warmHi, col::warmLo);
        if (gr > 0.05f) GradRect(dl, ImVec2(bar.Min.x + 2 * s, gx.toY(std::min(gr, 24.0f))), ImVec2(bar.Max.x - 2 * s, y0), col::boostHi, col::boostLo);
        dl->AddLine(ImVec2(bar.Min.x, y0), ImVec2(bar.Max.x, y0), col::white, 1.0f);
        PlotFrameBorder(dl, bar, PlotKind::Screen);
        ImGui::PushFont(fontTiny());
        for (float d = -24.0f; d <= 24.0f; d += 6.0f) {
            const float yy = std::floor(gx.toY(d)) + 0.5f;
            const bool major = std::fmod(std::fabs(d), 12.0f) < 0.5f;
            dl->AddLine(ImVec2(bar.Max.x + 2 * s, yy), ImVec2(bar.Max.x + (major ? 7 : 4.5f) * s, yy), hl(major ? 90 : 45));
            if (major) {
                std::snprintf(b, sizeof(b), d == 0.0f ? "0" : "%+.0f", d);
                ts = ImGui::CalcTextSize(b);
                dl->AddText(ImVec2(gm.Max.x - ts.x, std::floor(yy - ts.y * 0.5f)), d > 0 ? col::boost : d < 0 ? col::warm : col::textDim, b);
            }
        }
        ImGui::PopFont();
        if (ImGui::IsMouseHoveringRect(gmR.Min, gmR.Max) && ImGui::IsWindowHovered())
            ImGui::SetTooltip("Gain applied right now (dB, before makeup).\nOrange, downwards: compression.\nBlue, upwards: leveler boost.");
    }

    // ---- level + gain history
    const ImRect hR(ImVec2(mapR.Max.x + gap, top.Min.y), ImVec2(gmR.Min.x - gap, top.Max.y));
    const ImRect hc = Panel(dl, hR, "LEVEL AND GAIN  ·  LAST 6 SECONDS");
    {
        float lx = hR.Max.x;
        PanelLegend(dl, hR, lx, col::warm, "reduction");
        PanelLegend(dl, hR, lx, col::boost, "boost");
        PanelLegend(dl, hR, lx, withAlpha(col::level, 190), "level into the compressor");
    }
    {
        const float stripH = std::floor(hc.GetHeight() * 0.30f);
        const ImRect lr(hc.Min, ImVec2(hc.Max.x, hc.Max.y - stripH - 6 * s));
        const ImRect gr(ImVec2(hc.Min.x, lr.Max.y + 6 * s), hc.Max);
        const int cols = std::max(1, (int)(lr.GetWidth() / 2));
        static std::vector<Column> cs;
        aggregate(a, 6.0f, cols, cs);
        const float cw = lr.GetWidth() / (float)cols;

        // level
        PlotFrame(dl, lr);
        dl->PushClipRect(lr.Min, lr.Max, true);
        const DbAxis lvl{lr.Min.y + 4 * s, lr.Max.y, -80.0f, 0.0f};
        if (lev) {
            dl->AddRectFilled(ImVec2(lr.Min.x, lvl.toY(c.floorDb)), lr.Max, withAlpha(col::closed, 16));
            dl->AddRectFilled(ImVec2(lr.Min.x, lvl.toY(c.upThresholdDb)), ImVec2(lr.Max.x, lvl.toY(c.floorDb)), withAlpha(col::boost, 18));
        }
        dbGrid(dl, lr, lvl, 20.0f, true);
        for (int i = 0; i < cols; ++i) {
            const Column& k = cs[(size_t)i];
            if (!k.valid || k.compIn <= -120) continue;
            const float x = lr.Min.x + (float)i * cw;
            dl->AddRectFilledMultiColor(ImVec2(x, lvl.toY(k.compIn)), ImVec2(x + cw + 0.5f, lr.Max.y), withAlpha(col::level, 110), withAlpha(col::level, 110),
                                        withAlpha(col::levelLo, 40), withAlpha(col::levelLo, 40));
        }
        ImGui::PushFont(fontTiny());
        auto hline = [&](float db, ImU32 colr, const char* name, bool dashed, bool labelBelow) {
            const float y = std::floor(lvl.toY(db)) + 0.5f;
            if (dashed) DashedHLine(dl, lr.Min.x, lr.Max.x, y, colr, 1.2f * lw);
            else dl->AddLine(ImVec2(lr.Min.x, y), ImVec2(lr.Max.x, y), colr, 1.2f * lw);
            const ImVec2 ts = ImGui::CalcTextSize(name);
            dl->AddText(ImVec2(lr.Max.x - ts.x - 6 * s, labelBelow ? y + 2 * s : y - ts.y - 1 * s), colr, name);
        };
        hline(c.thresholdDb, col::warm, "THRESHOLD", false, false);
        if (lev) {
            hline(c.upThresholdDb, col::boost, "TARGET", false, true);   // below its line: never collides with THRESHOLD's label
            hline(c.floorDb, col::closedSoft, "FLOOR", true, false);
        }
        ImGui::PopFont();
        dl->PopClipRect();
        PlotFrameBorder(dl, lr);

        // gain: boost up, reduction down
        PlotFrame(dl, gr);
        dl->PushClipRect(gr.Min, gr.Max, true);
        const DbAxis gx{gr.Min.y + 3 * s, gr.Max.y - 3 * s, -24.0f, 24.0f};
        const float y0 = std::floor(gx.toY(0)) + 0.5f;
        ImGui::PushFont(fontTiny());
        for (float d : {-12.0f, 12.0f}) {
            const float y = std::floor(gx.toY(d)) + 0.5f;
            dl->AddLine(ImVec2(gr.Min.x, y), ImVec2(gr.Max.x, y), col::grid);
            char b[8];
            std::snprintf(b, sizeof(b), "%+.0f", d);
            dl->AddText(ImVec2(gr.Min.x + 5 * s, y - 6 * s), col::textDim, b);
        }
        for (int i = 0; i < cols; ++i) {
            const Column& k = cs[(size_t)i];
            if (!k.valid) continue;
            const float x = gr.Min.x + (float)i * cw;
            if (k.gr < -0.05f) dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + cw + 0.5f, gx.toY(std::max(k.gr, -24.0f))), withAlpha(col::warm, 220));
            if (k.boost > 0.05f) dl->AddRectFilled(ImVec2(x, gx.toY(std::min(k.boost, 24.0f))), ImVec2(x + cw + 0.5f, y0), withAlpha(col::boost, 220));
        }
        dl->AddLine(ImVec2(gr.Min.x, y0), ImVec2(gr.Max.x, y0), hl(90));
        ImGui::PopFont();
        dl->PopClipRect();
        PlotFrameBorder(dl, gr);
    }

    // ---- controls: compressor (8 knobs + toggle) | leveler (toggle + 6 knobs)
    const float by = top.Max.y + gap;
    const float toggleCol = std::floor(112 * s);
    const float cell = std::floor(std::min(84 * s, (area.GetWidth() - gap - 32 * s - 2 * toggleCol) / 14.0f));
    const float compW = 8 * cell + toggleCol + 16 * s;
    {
        const ImRect pr(ImVec2(area.Min.x, by), ImVec2(area.Min.x + compW, area.Max.y));
        const ImRect pc = Panel(dl, pr, "COMPRESSOR  ·  TURNS LOUD PARTS DOWN");
        KnobRow row(ImRect(pc.Min, ImVec2(pc.Min.x + 8 * cell, pc.Max.y)), 8);
        row.place();
        ch |= Knob("thr", "THRESHOLD", &c.thresholdDb, -60, 0, -22, Unit::Db, Scale::Linear, row.style("Levels above this get turned down. Lower = more compression."));
        row.place();
        ch |= Knob("ratio", "RATIO", &c.ratio, 1, 20, 3, Unit::Ratio, Scale::Log, row.style("How strongly levels above the threshold are reduced. 3:1 is gentle, 8:1 is firm."));
        row.place();
        ch |= Knob("knee", "KNEE", &c.kneeDb, 0, 24, 6, Unit::Db, Scale::Linear, row.style("Rounds the corner at the threshold so compression sets in gradually."));
        row.place();
        ch |= Knob("att", "ATTACK", &c.attackMs, 0.1f, 100, 5, Unit::Ms, Scale::Log, row.style("How fast the gain goes down when you get loud. Slower lets consonants punch through."));
        row.place();
        ch |= Knob("rel", "RELEASE", &c.releaseMs, 10, 1000, 90, Unit::Ms, Scale::Log, row.style("How fast the gain recovers afterwards. Too fast sounds restless, too slow dulls the next word."));
        row.place();
        ch |= Knob("det", "DETECTOR", &c.detectorMs, 1, 200, 10, Unit::Ms, Scale::Log, row.style("Smoothing of the level measurement (used by compressor and leveler). Larger = steadier, slower."));
        row.place();
        ch |= Knob("mk", "MAKEUP", &c.makeupDb, -12, 24, 0, Unit::DbSigned, Scale::Linear, row.style("Extra gain after compression (added on top of auto makeup when that is on)."));
        row.place();
        ch |= Knob("mix", "MIX", &c.mix, 0, 1, 1, Unit::Percent, Scale::Linear, row.style("Blend of compressed and uncompressed signal (parallel compression)."));
        const float tx = pc.Min.x + 8 * cell + 6 * s;
        const float fh = ImGui::GetFrameHeight();
        ImGui::SetCursorScreenPos(ImVec2(tx, pc.GetCenter().y - fh - 2 * s));
        ch |= Toggle("Auto makeup", &c.autoMakeup, "Automatically restores about half of the level the compressor takes away.", toggleCol - 8 * s);
        char b[48];
        std::snprintf(b, sizeof(b), "total %+.1f dB", Compressor::effectiveMakeupDb(c));
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(tx + 4 * s, pc.GetCenter().y + 6 * s), col::textDim, b);
        ImGui::PopFont();
    }
    {
        const ImRect pr(ImVec2(area.Min.x + compW + gap, by), area.Max);
        const ImRect pc = Panel(dl, pr, "LEVELER  ·  EVENS SPEECH, PUSHES QUIET SOUNDS DOWN", col::boost);
        setAccent(col::boost);
        const float fh = ImGui::GetFrameHeight();
        ImGui::SetCursorScreenPos(ImVec2(pc.Min.x + 2 * s, pc.GetCenter().y - fh - 2 * s));
        ch |= Toggle("Leveler", &c.upEnabled, "Speech between FLOOR and TARGET is lifted towards TARGET. Sounds below FLOOR (room noise, breaths, distant sounds) are turned down by BELOW RATIO, at most BELOW CUT.", toggleCol - 10 * s);
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(pc.Min.x + 6 * s, pc.GetCenter().y + 6 * s), lev ? col::boost : col::textFaint, lev ? "active" : "off");
        ImGui::PopFont();
        KnobRow row(ImRect(ImVec2(pc.Min.x + toggleCol, pc.Min.y), pc.Max), 6, cell / s);
        ImGui::BeginDisabled(!lev);
        row.place();
        ch |= Knob("upthr", "TARGET", &c.upThresholdDb, -60, -6, -30, Unit::Db, Scale::Linear, row.style("Speech quieter than this is lifted towards it. Top edge of the leveling window."));
        row.place();
        ch |= Knob("upratio", "RATIO", &c.upRatio, 1, 8, 2, Unit::Ratio, Scale::Log, row.style("How much of the distance to TARGET is made up. 2:1 halves it."));
        row.place();
        ch |= Knob("maxboost", "MAX BOOST", &c.maxBoostDb, 0, 24, 12, Unit::Db, Scale::Linear, row.style("Upper limit for the lift, however quiet you get."));
        row.place();
        ch |= Knob("floor", "FLOOR", &c.floorDb, -80, -20, -50, Unit::Db, Scale::Linear,
                   row.style("Anything below this is treated as background noise: never boosted, and turned down. Set it a little above your noise."));
        row.place();
        ch |= Knob("belowratio", "BELOW RATIO", &c.belowRatio, 1, 6, 2, Unit::Ratio, Scale::Log,
                   row.style("How hard sounds below FLOOR are pushed down. 2:1 = every dB under the floor becomes 2 dB under. 1:1 = off."));
        row.place();
        ch |= Knob("belowrange", "BELOW CUT", &c.belowRangeDb, 0, 40, 12, Unit::Db, Scale::Linear,
                   row.style("The most quiet sounds are turned down. 6-12 dB keeps the room natural; 20+ is close to a gate (but fades instead of chopping)."));
        ImGui::EndDisabled();
        setAccent(ac);
    }
    if (ch) a.commit();
}

// =================================================================== DRIVE (kModColor)

namespace {

// Small horizontal amount (-1..1) for the modulation matrix: drag left/right (Shift = fine),
// mouse wheel, double-click or right-click = 0. Returns true when the value changed.
bool modAmount(const char* id, float* v, const ImVec2& size, ImU32 color, const char* tip) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImRect r(p, ImVec2(p.x + size.x, p.y + size.y));
    ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const float old = *v;
    if (act && io.MouseDelta.x != 0.0f) *v += io.MouseDelta.x / size.x * (io.KeyShift ? 0.4f : 2.0f);
    if (hov && io.MouseWheel != 0.0f) *v += io.MouseWheel * (io.KeyShift ? 0.01f : 0.05f);
    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) *v = 0.0f;
    *v = std::clamp(*v, -1.0f, 1.0f);
    if (std::fabs(*v) < 0.005f) *v = 0.0f;
    if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

    PlotFrame(dl, r, PlotKind::Well);
    const float cx = std::floor(r.GetCenter().x) + 0.5f, pad = 2.0f * s;
    const bool dis = isDisabled();
    if (*v != 0.0f) {
        const float x = cx + *v * (size.x * 0.5f - pad);
        dl->AddRectFilled(ImVec2(std::min(cx, x), r.Min.y + pad), ImVec2(std::max(cx, x), r.Max.y - pad), withAlpha(color, dis ? 60 : act ? 230 : 170), 2.0f * s);
    }
    dl->AddLine(ImVec2(cx, r.Min.y + pad), ImVec2(cx, r.Max.y - pad), withAlpha(col::text, 70));
    if (*v != 0.0f) {
        char t[16];
        std::snprintf(t, sizeof(t), "%+.0f", *v * 100.0f);
        ImGui::PushFont(fontSmall());
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(std::floor(r.GetCenter().x - ts.x * 0.5f), std::floor(r.GetCenter().y - ts.y * 0.5f)), dis ? col::textFaint : col::text, t);
        ImGui::PopFont();
    }
    PlotFrameBorder(dl, r, PlotKind::Well);
    if (hov && !act && tip) Tip(tip);
    return *v != old;
}

// Roughly what one cost unit of Saturator::costEstimate is, in % of one core at 48 kHz on a
// current desktop CPU (dsp: drive_tests --bench). Only used while there is no live measurement.
constexpr float kDriveUnitPercent = 0.012f;

} // namespace

void colorView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& sp = a.p.sat;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImRect area = contentArea();
    const float gap = gapPx(), ctrlH = ctrlRowH();
    const ImU32 ac = accent();
    const float fh = ImGui::GetFrameHeight();
    bool ch = false;
    sp.numBands = std::clamp(sp.numBands, 1, kSatMaxBands);
    if (a.debugOpenNow("band2")) a.satBand = 1;   // screenshots
    a.satBand = std::clamp(a.satBand, 0, sp.numBands - 1);
    const ImRect top(area.Min, ImVec2(area.Max.x, area.Max.y - 2 * (ctrlH + gap)));

    // ---- where the CPU goes: the measured module load, split by the cost model
    const SatCost cost = Saturator::costEstimate(sp);
    static float loadShown = 0.0f;
    const float loadNow = a.shared().tel.moduleLoad[kModColor].load(std::memory_order_relaxed) * 100.0f;
    loadShown = loadNow > loadShown ? loadNow : loadShown + (loadNow - loadShown) * std::min(1.0f, io.DeltaTime * 0.5f);   // speech pauses don't zero it
    const bool live = sp.enabled && loadShown > 0.004f;
    const float perUnit = live ? loadShown / std::max(cost.total(), 0.01f) : kDriveUnitPercent * a.sampleRate() / 48000.0f;
    const char* approx = live ? "" : "~";

    // ---- band display
    const float side = std::clamp(top.GetHeight() - PanelHeaderH() - 16 * s, 150 * s, top.GetWidth() * 0.3f);
    const ImRect bandsR(top.Min, ImVec2(top.Max.x - side - 16 * s - gap, top.Max.y));
    const ImRect r = Panel(dl, bandsR, "BANDS AND CROSSOVERS  ·  OUTPUT SPECTRUM");
    ImGui::SetCursorScreenPos(r.Min);
    ImGui::InvisibleButton("##bands", r.GetSize());
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis spAx{r.Min.y, r.Max.y, -90.0f, 6.0f};
    PlotFrame(dl, r);
    dl->PushClipRect(r.Min, r.Max, true);
    float edges[kSatMaxBands + 1];
    edges[0] = fx.fmin;
    for (int k = 0; k < sp.numBands - 1; ++k) edges[k + 1] = sp.crossoverHz[k];
    edges[sp.numBands] = fx.fmax;
    const float stripH = std::floor(40 * s);   // band strip: name, style, CPU
    for (int b = 0; b < sp.numBands; ++b) {
        const bool sel = b == a.satBand;
        const int al = sel ? 52 : sp.bands[b].enabled ? 22 : 6;
        const float x0 = fx.toX(edges[b]), x1 = fx.toX(edges[b + 1]);
        dl->AddRectFilledMultiColor(ImVec2(x0, r.Min.y), ImVec2(x1, r.Max.y), bandColor(b, al), bandColor(b, al), bandColor(b, al / 4), bandColor(b, al / 4));
        dl->AddRectFilled(ImVec2(x0, r.Min.y), ImVec2(x1, r.Min.y + stripH), bandColor(b, sel ? 70 : 30));
        if (sel) dl->AddRectFilled(ImVec2(x0, r.Min.y), ImVec2(x1, r.Min.y + 3 * s), bandColor(b));
    }
    dl->AddLine(ImVec2(r.Min.x, r.Min.y + stripH), ImVec2(r.Max.x, r.Min.y + stripH), col::grid);
    drawFreqGrid(dl, fx, r.Min.y + stripH, r.Max.y, true);
    static std::vector<ImVec2> post, pts;
    post.clear();
    for (float x = r.Min.x; x < r.Max.x; x += 2.0f) post.emplace_back(x, std::max(spAx.toY(a.postSpec.levelDb(fx.toFreq(x), fx.toFreq(x + 2))), r.Min.y + stripH));
    dl->AddPolyline(post.data(), (int)post.size(), withAlpha(col::text, 130), 0, 1.3f * lw);
    for (int b = 0; b < sp.numBands; ++b) {
        const SatBand& sb = sp.bands[b];
        char t[64];
        const float x0 = fx.toX(edges[b]) + 8 * s;
        dl->PushClipRect(ImVec2(x0, r.Min.y), ImVec2(fx.toX(edges[b + 1]) - 4 * s, r.Max.y), true);
        ImGui::PushFont(fontBold());
        std::snprintf(t, sizeof(t), "%d  %s", b + 1, sb.enabled ? toString((SatStyle)sb.style) : "clean");
        dl->AddText(ImVec2(x0, r.Min.y + 5 * s), sb.enabled ? bandColor(b) : col::textFaint, t);
        ImGui::PopFont();
        ImGui::PushFont(fontSmall());
        std::snprintf(t, sizeof(t), "CPU %s%.2f %%", approx, cost.band[b] * perUnit);
        dl->AddText(ImVec2(x0, r.Min.y + 22 * s), col::textDim, t);
        if (sb.enabled && r.GetHeight() > stripH + 150 * s) {   // room for details between the strip and the crossover grips
            std::snprintf(t, sizeof(t), "drive %.1f dB", sb.driveDb);
            dl->AddText(ImVec2(x0, r.Min.y + stripH + 6 * s), col::textDim, t);
            std::snprintf(t, sizeof(t), "mix %.0f %%", sb.mix * 100.0f);
            dl->AddText(ImVec2(x0, r.Min.y + stripH + 21 * s), col::textDim, t);
            bool mod = sb.dynamics != 0.0f;
            for (int k = 0; k < kSatModTargets; ++k) mod |= sb.lfoDepth[k] != 0.0f || sb.envDepth[k] != 0.0f;
            const char* extra = mod && sb.feedback > 0.0f ? "modulated · feedback" : mod ? "modulated" : sb.feedback > 0.0f ? "feedback" : nullptr;
            if (extra) dl->AddText(ImVec2(x0, r.Min.y + stripH + 36 * s), bandColor(b, 200), extra);
        }
        ImGui::PopFont();
        dl->PopClipRect();
    }
    // crossover handles
    static int drag = -1;
    const ImVec2 m = io.MousePos;
    int hot = -1;
    if (hov)
        for (int k = 0; k < sp.numBands - 1; ++k)
            if (std::fabs(fx.toX(sp.crossoverHz[k]) - m.x) < 7 * s) hot = k;
    if (ImGui::IsItemActivated()) {
        drag = hov ? hot : -1;
        if (drag < 0 && hov) {
            const float f = fx.toFreq(m.x);
            for (int b = 0; b < sp.numBands; ++b)
                if (f >= edges[b] && f < edges[b + 1]) a.satBand = b;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                sp.bands[a.satBand].enabled = !sp.bands[a.satBand].enabled;
                ch = true;
            }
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
    ImGui::PushFont(fontSmallBold());
    const float gy = std::floor((r.Min.y + stripH + r.Max.y) * 0.5f);
    for (int k = 0; k < sp.numBands - 1; ++k) {
        const float x = std::floor(fx.toX(sp.crossoverHz[k])) + 0.5f;
        const bool hi = k == hot || k == drag;
        dl->AddLine(ImVec2(x, r.Min.y), ImVec2(x, r.Max.y), hi ? col::white : hl(140), (k == drag ? 2.5f : 1.5f) * s);
        const ImRect gr(ImVec2(x - 6 * s, gy - 11 * s), ImVec2(x + 6 * s, gy + 11 * s));
        dl->AddRectFilled(gr.Min, gr.Max, hi ? col::white : col::grip, 3 * s);
        for (float o : {-3.0f, 0.0f, 3.0f}) dl->AddLine(ImVec2(x + o * s, gr.Min.y + 5 * s), ImVec2(x + o * s, gr.Max.y - 5 * s), withAlpha(col::onAccent, 200));
        const std::string f = formatFreq(sp.crossoverHz[k]);
        const ImVec2 ts = ImGui::CalcTextSize(f.c_str());
        const ImVec2 lp(x + 10 * s, gy - ts.y * 0.5f);
        dl->AddRectFilled(ImVec2(lp.x - 3 * s, lp.y - 1 * s), ImVec2(lp.x + ts.x + 3 * s, lp.y + ts.y + 1 * s), withAlpha(col::plotBg, 200), 2 * s);
        dl->AddText(lp, col::text, f.c_str());
    }
    ImGui::PopFont();
    dl->PopClipRect();
    PlotFrameBorder(dl, r);
    if (hov && drag < 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip(hot >= 0 ? "Drag to move this crossover" : "Click a band to edit it, double-click to turn it on or off.\nDrag the white lines to move the crossovers.");

    // ---- transfer curve of the selected band
    SatBand& sb = sp.bands[a.satBand];
    sb.style = std::clamp(sb.style, 0, (int)SatStyle::Count - 1);
    const SatStyle style = (SatStyle)sb.style;
    const SatStyleInfo& info = satStyleInfo(style);
    const ImU32 bc = bandColor(a.satBand);
    const ImRect curveR(ImVec2(bandsR.Max.x + gap, top.Min.y), top.Max);
    char title[64];
    std::snprintf(title, sizeof(title), "CURVE  ·  BAND %d", a.satBand + 1);
    const ImRect cc = Panel(dl, curveR, title, bc);
    const float cs = std::min(cc.GetWidth(), cc.GetHeight());
    const ImVec2 co(cc.Min.x + std::floor((cc.GetWidth() - cs) * 0.5f), cc.Min.y + std::floor((cc.GetHeight() - cs) * 0.5f));
    const ImRect cr(co, ImVec2(co.x + cs, co.y + cs));
    PlotFrame(dl, cr);
    dl->PushClipRect(cr.Min, cr.Max, true);
    {
        const float drive = std::exp(sb.driveDb * 0.115129f);
        const float lo = a.satBand > 0 ? sp.crossoverHz[a.satBand - 1] : 20.0f, hi = a.satBand < sp.numBands - 1 ? sp.crossoverHz[a.satBand] : 20000.0f;
        const float g = sp.autoGain ? Saturator::autoGainFor(sb, lo, hi) : 1.0f;
        auto X = [&](float v) { return cr.Min.x + (v + 1) * 0.5f * cr.GetWidth(); };
        auto Y = [&](float v) { return cr.Max.y - (std::clamp(v, -1.2f, 1.2f) / 1.2f + 1) * 0.5f * cr.GetHeight(); };
        for (float v : {-0.5f, 0.5f}) {
            dl->AddLine(ImVec2(cr.Min.x, Y(v)), ImVec2(cr.Max.x, Y(v)), col::grid);
            dl->AddLine(ImVec2(X(v), cr.Min.y), ImVec2(X(v), cr.Max.y), col::grid);
        }
        dl->AddLine(ImVec2(cr.Min.x, Y(0)), ImVec2(cr.Max.x, Y(0)), col::gridStrong);
        dl->AddLine(ImVec2(X(0), cr.Min.y), ImVec2(X(0), cr.Max.y), col::gridStrong);
        dl->AddLine(ImVec2(X(-1), Y(-1)), ImVec2(X(1), Y(1)), col::gridStrong);
        pts.clear();
        const int N = style == SatStyle::BitCrush ? 480 : 120;
        for (int i = 0; i <= N; ++i) {
            const float v = -1.0f + 2.0f * (float)i / (float)N;
            float y;
            if (style == SatStyle::BitCrush) {   // the staircase: steps grow with drive
                const float q = drive / 256.0f;
                y = std::floor(v / q + 0.5f) * q;
            } else if (Saturator::timeBased(style)) {
                y = v;
            } else {
                y = Saturator::shape(style, v * drive, sb.bias) * g;
            }
            pts.emplace_back(X(v), Y(v + (y - v) * sb.mix));
        }
        if (sb.enabled && spec().glow > 0.0f) dl->AddPolyline(pts.data(), (int)pts.size(), withAlpha(bc, glowA(60)), 0, 6.0f * lw);
        dl->AddPolyline(pts.data(), (int)pts.size(), sb.enabled ? bc : col::textDim, 0, 2.2f * lw);
        ImGui::PushFont(fontTiny());
        dl->AddText(ImVec2(cr.Max.x - ImGui::CalcTextSize("in").x - 5 * s, Y(0) + 2 * s), col::textFaint, "in");
        dl->AddText(ImVec2(X(0) + 4 * s, cr.Min.y + 4 * s), col::textFaint, "out");
        dl->AddText(ImVec2(cr.Min.x + 5 * s, cr.Max.y - 15 * s), col::textFaint,
                    Saturator::timeBased(style) ? "works in time: no curve to show" : "diagonal = clean");
        ImGui::PopFont();
    }
    dl->PopClipRect();
    PlotFrameBorder(dl, cr);

    // ---- row 1: the selected band
    const float y1 = top.Max.y + gap, y2 = y1 + ctrlH + gap;
    const float styleW = std::floor(std::clamp(area.GetWidth() / s * 0.16f, 150.0f, 196.0f) * s);
    const float modW = std::floor(std::clamp(area.GetWidth() / s * 0.26f, 250.0f, 330.0f) * s);
    const float kc = std::clamp(((area.GetWidth() - modW - gap - styleW) / s - 16.0f) / 8.0f, 54.0f, 84.0f);
    {
        const ImRect pr(ImVec2(area.Min.x, y1), ImVec2(area.Max.x - modW - gap, y1 + ctrlH));
        std::snprintf(title, sizeof(title), "BAND %d  ·  %s", a.satBand + 1, toString(info.family));
        const ImRect c = Panel(dl, pr, title, bc);
        setAccent(bc);
        // power + state, then the style picker with previous / next
        const float colW = styleW - 12 * s;
        const float yA = c.Min.y + std::floor((c.GetHeight() - 3 * fh - 12 * s) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, yA));
        ch |= PowerButton("bandon", &sb.enabled, fh, bc);
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(c.Min.x + fh + 10 * s, yA + (fh - ImGui::GetFontSize()) * 0.5f), sb.enabled ? col::text : col::textDim,
                    sb.enabled ? "Processing" : "Clean (passes through)");
        ImGui::PopFont();

        const SatStyle* order = satStyleOrder();
        int pos = 0;
        for (int i = 0; i < (int)SatStyle::Count; ++i)
            if (order[i] == style) pos = i;
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, yA + fh + 6 * s));
        bool openPicker = TextButton((std::string(info.name) + "###stylebtn").c_str(), Icon::ChevronDown, nullptr, colW, false);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(340.0f * s);
            ImGui::TextUnformatted(info.about);
            ImGui::TextColored(toVec4(col::textDim), "DRIVE: %s.  Click to choose another style.", info.drive);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        openPicker |= a.debugOpenNow("styles");
        const float navW = std::floor((colW - 4 * s) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, yA + 2 * (fh + 6 * s)));
        if (TextButton("##prevstyle", Icon::Prev, "Previous style", navW)) {
            sb.style = (int)order[(pos + (int)SatStyle::Count - 1) % (int)SatStyle::Count];
            ch = true;
        }
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s + navW + 4 * s, yA + 2 * (fh + 6 * s)));
        if (TextButton("##nextstyle", Icon::Next, "Next style", navW)) {
            sb.style = (int)order[(pos + 1) % (int)SatStyle::Count];
            ch = true;
        }

        // The picker: one column per family.
        if (openPicker) ImGui::OpenPopup("##stylepicker");
        const float colPx = std::floor(124 * s), descH = std::floor(54 * s);
        ImGui::SetNextWindowPos(ImVec2(c.Min.x, std::max(area.Min.y, y1 - 12 * s)), ImGuiCond_Appearing, ImVec2(0.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * s, 10 * s));
        if (ImGui::BeginPopup("##stylepicker")) {
            static int hovered = -1;
            int hoveredNow = -1;
            const ImVec2 o = ImGui::GetCursorScreenPos();
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            float maxY = o.y;
            for (int f = 0; f < (int)SatFamily::Count; ++f) {
                float y = o.y;
                const float x = o.x + (float)f * colPx;
                ImGui::PushFont(fontSmallBold());
                pdl->AddText(ImVec2(x + 6 * s, y), bc, toString((SatFamily)f));
                y += ImGui::GetFontSize() + 4 * s;
                ImGui::PopFont();
                pdl->AddLine(ImVec2(x + 2 * s, y - 1), ImVec2(x + colPx - 8 * s, y - 1), withAlpha(bc, 110));
                y += 3 * s;
                for (int i = 0; i < (int)SatStyle::Count; ++i) {
                    const SatStyleInfo& si = satStyleInfo(order[i]);
                    if ((int)si.family != f) continue;
                    ImGui::SetCursorScreenPos(ImVec2(x, y));
                    ImGui::PushID(i);
                    if (ImGui::Selectable(si.name, order[i] == style, 0, ImVec2(colPx - 8 * s, 0))) {
                        sb.style = (int)order[i];
                        ch = true;
                    }
                    if (ImGui::IsItemHovered()) hoveredNow = (int)order[i];
                    ImGui::PopID();
                    y += ImGui::GetTextLineHeight() + 7 * s;
                }
                maxY = std::max(maxY, y);
            }
            hovered = hoveredNow >= 0 ? hoveredNow : hovered < 0 ? sb.style : hovered;
            if (ImGui::IsWindowAppearing()) hovered = sb.style;
            // description of the hovered (or current) style
            const SatStyleInfo& hi = satStyleInfo((SatStyle)hovered);
            const float wAll = colPx * (float)SatFamily::Count - 8 * s;
            pdl->AddLine(ImVec2(o.x, maxY + 3 * s), ImVec2(o.x + wAll, maxY + 3 * s), col::border);
            ImGui::SetCursorScreenPos(ImVec2(o.x + 4 * s, maxY + 9 * s));
            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wAll - 8 * s);
            ImGui::PushFont(fontSmallBold());
            ImGui::TextColored(toVec4(bc), "%s", hi.name);
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::PushFont(fontSmall());
            ImGui::TextColored(toVec4(col::textDim), "DRIVE = %s  ·  CPU x%.1f%s", hi.drive, hi.cost, hi.usesBias ? "" : "  ·  no bias");
            ImGui::TextUnformatted(hi.about);
            ImGui::PopFont();
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::SetCursorScreenPos(ImVec2(o.x, maxY + 9 * s));
            ImGui::Dummy(ImVec2(wAll, descH));
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();

        KnobRow row(ImRect(ImVec2(c.Min.x + styleW, c.Min.y), c.Max), 8, kc);
        const float defDrive = defaultVoiceParams().sat.bands[a.satBand].driveDb;
        char tip[256];
        ImGui::BeginDisabled(!sb.enabled);
        row.place();
        std::snprintf(tip, sizeof(tip), "How hard this band is pushed into the style. For %s: %s.", info.name, info.drive);
        ch |= Knob("drive", "DRIVE", &sb.driveDb, 0, 36, defDrive, Unit::Db, Scale::Linear, row.style(tip, bc));
        row.place();
        ch |= Knob("tone", "TONE", &sb.tone, -1, 1, 0, Unit::Bipolar, Scale::Linear,
                   row.style("Tilts the processed band after the style: left = darker, right = brighter (up to 6 dB each way).", bc));
        row.place();
        ImGui::BeginDisabled(!info.usesBias);
        ch |= Knob("bias", "BIAS", &sb.bias, -1, 1, 0, Unit::Bipolar, Scale::Linear,
                   row.style(info.usesBias ? "Asymmetry: treats the upper and lower half of the wave differently, which adds even harmonics (a thicker, 'tube-like' tone)."
                                           : "This style has no bias.",
                             bc));
        ImGui::EndDisabled();
        row.place();
        ch |= Knob("dyn", "DYNAMICS", &sb.dynamics, -1, 1, 0, Unit::Bipolar, Scale::Linear,
                   row.style("Lets the band's own level move the drive. Left: loud = more drive, quiet stays clean (touch-sensitive). "
                             "Right: quiet = more drive, loud = less (evens the band out, like a compressor).",
                             bc));
        row.place();
        ch |= Knob("fb", "FEEDBACK", &sb.feedback, 0, 1, 0, Unit::Percent, Scale::Linear,
                   row.style("Feeds the shaped signal back into the drive stage: a tuned, ringing resonance (metallic, robotic at high settings). "
                             "It cannot run away. Costs a little CPU when above 0.",
                             bc));
        row.place();
        ImGui::BeginDisabled(sb.feedback <= 0.0f);
        ch |= Knob("fbf", "FB PITCH", &sb.feedbackHz, 40, 4000, 400, Unit::Hz, Scale::Log, row.style("The pitch of the feedback resonance.", bc));
        ImGui::EndDisabled();
        row.place();
        ch |= Knob("bmix", "BAND MIX", &sb.mix, 0, 1, 1, Unit::Percent, Scale::Linear, row.style("Blend between the clean and the processed band.", bc));
        row.place();
        ch |= Knob("bout", "BAND LEVEL", &sb.outputDb, -24, 12, 0, Unit::DbSigned, Scale::Linear, row.style("Level of this band after processing.", bc));
        ImGui::EndDisabled();
        setAccent(ac);
    }
    // ---- modulation depths of the selected band
    {
        const ImRect pr(ImVec2(area.Max.x - modW, y1), ImVec2(area.Max.x, y1 + ctrlH));
        std::snprintf(title, sizeof(title), "MODULATION  ·  BAND %d", a.satBand + 1);
        const ImRect c = Panel(dl, pr, title, bc);
        static const char* const targets[kSatModTargets] = {"DRIVE", "TONE", "MIX", "LEVEL"};
        static const char* const range[kSatModTargets] = {"18 dB of drive", "the full TONE range", "100 % of BAND MIX", "12 dB of BAND LEVEL"};
        const float labelW = std::floor(38 * s), cellGap = 5 * s;
        const float cellW = std::floor((c.GetWidth() - labelW - 2 * s) / (float)kSatModTargets);
        ImGui::PushFont(fontSmallBold());
        const float capH = ImGui::GetFontSize();
        const float rowH = std::min(fh, std::floor((c.GetHeight() - capH - 12 * s) * 0.5f));
        const float y0 = c.Min.y + std::floor((c.GetHeight() - capH - 4 * s - 2 * rowH - 6 * s) * 0.5f);
        for (int t = 0; t < kSatModTargets; ++t) {
            const float x = c.Min.x + labelW + (float)t * cellW;
            const ImVec2 ts = ImGui::CalcTextSize(targets[t]);
            dl->AddText(ImVec2(std::floor(x + (cellW - cellGap - ts.x) * 0.5f), y0), col::textDim, targets[t]);
        }
        ImGui::BeginDisabled(!sb.enabled);
        for (int src = 0; src < 2; ++src) {
            const float y = y0 + capH + 4 * s + (float)src * (rowH + 6 * s);
            dl->AddText(ImVec2(c.Min.x + 2 * s, y + (rowH - capH) * 0.5f), col::textDim, src == 0 ? "LFO" : "ENV");
            for (int t = 0; t < kSatModTargets; ++t) {
                char id[16], tip[200];
                std::snprintf(id, sizeof(id), "##mod%d%d", src, t);
                std::snprintf(tip, sizeof(tip), "%s moves this band's %s. 100 = %s. Negative = the other way round.\nDrag, mouse wheel; double-click = off.",
                              src == 0 ? "The LFO (a slow, repeating wave)" : "The envelope (how loud you are right now)", targets[t], range[t]);
                ImGui::SetCursorScreenPos(ImVec2(c.Min.x + labelW + (float)t * cellW, y));
                ImGui::PopFont();
                ch |= modAmount(id, src == 0 ? &sb.lfoDepth[t] : &sb.envDepth[t], ImVec2(cellW - cellGap, rowH), bc, tip);
                ImGui::PushFont(fontSmallBold());
            }
        }
        ImGui::EndDisabled();
        ImGui::PopFont();
    }

    // ---- row 2: modulation sources, all bands, split and quality
    float bx = area.Min.x;
    const float kc2 = std::clamp(area.GetWidth() / s / 16.0f, 60.0f, 84.0f);
    {
        const float segW = std::floor(132 * s);
        const ImRect pr(ImVec2(bx, y2), ImVec2(bx + knobPanelW(1, kc2) + segW + 6 * s, area.Max.y));
        const ImRect c = Panel(dl, pr, "LFO");
        KnobRow row(c, 1, kc2);
        row.x = c.Min.x;
        row.place();
        ch |= Knob("lforate", "RATE", &sp.lfoRateHz, 0.05f, 20, 2, Unit::Hz, Scale::Log,
                   row.style("Speed of the LFO: a slow, repeating wave that moves whatever you give an LFO amount in MODULATION."));
        static const char* const shapes[] = {"Sine", "Tri", "Sqr", "Rnd"};
        int shape = std::clamp(sp.lfoShape, 0, 3);
        const float sx = c.Min.x + row.cell + 4 * s;
        ImGui::SetCursorScreenPos(ImVec2(sx, c.GetCenter().y - fh - 2 * s));
        if (Segmented("lfoshape", &shape, shapes, 2, segW)) {
            sp.lfoShape = shape;
            ch = true;
        }
        Tip("Sine and triangle: smooth sweeps.");
        int shape2 = shape - 2;
        ImGui::SetCursorScreenPos(ImVec2(sx, c.GetCenter().y + 2 * s));
        if (Segmented("lfoshape2", &shape2, shapes + 2, 2, segW)) {
            sp.lfoShape = shape2 + 2;
            ch = true;
        }
        Tip("Square: jumps between two states. Random: drifts to a new random value every cycle.");
        bx = pr.Max.x + gap;
    }
    {
        const ImRect pr(ImVec2(bx, y2), ImVec2(bx + knobPanelW(2, kc2), area.Max.y));
        const ImRect c = Panel(dl, pr, "ENVELOPE");
        KnobRow row(c, 2, kc2);
        row.place();
        ch |= Knob("envatt", "ATTACK", &sp.envAttackMs, 0.5f, 200, 10, Unit::Ms, Scale::Log,
                   row.style("The envelope follows how loud you are (before Drive). ATTACK: how fast it rises when you get louder."));
        row.place();
        ch |= Knob("envrel", "RELEASE", &sp.envReleaseMs, 10, 2000, 150, Unit::Ms, Scale::Log, row.style("How fast the envelope falls when you get quieter."));
        bx = pr.Max.x + gap;
    }
    {
        const float colW = std::floor(112 * s);
        const ImRect pr(ImVec2(bx, y2), ImVec2(bx + colW + knobPanelW(2, kc2), area.Max.y));
        const ImRect c = Panel(dl, pr, "ALL BANDS");
        KnobRow row(c, 2, kc2);
        row.x = c.Min.x;
        row.place();
        ch |= Knob("gmix", "MIX", &sp.mix, 0, 1, 1, Unit::Percent, Scale::Linear, row.style("Blend between the unprocessed signal and the whole Drive module."));
        row.place();
        ch |= Knob("gout", "OUTPUT", &sp.outputDb, -24, 12, 0, Unit::DbSigned, Scale::Linear, row.style("Level after the Drive module."));
        ImGui::SetCursorScreenPos(ImVec2(c.Max.x - colW + 4 * s, c.GetCenter().y - fh * 0.5f));
        ch |= Toggle("Auto gain", &sp.autoGain, "Compensates the loudness change that drive causes, so you can judge the tone instead of the volume.", colW - 6 * s);
        bx = pr.Max.x + gap;
    }
    if (area.Max.x - bx > 150 * s) {
        const ImRect pr(ImVec2(bx, y2), area.Max);
        const ImRect c = Panel(dl, pr, "SPLIT, QUALITY AND CPU");
        const float labelW = std::min(96 * s, c.GetWidth() * 0.34f);
        const float rowH = fh + 9 * s;
        float y = c.Min.y + std::floor((c.GetHeight() - 3 * rowH + 9 * s) * 0.5f);
        auto label = [&](const char* t) {
            ImGui::PushFont(fontSmallBold());
            dl->AddText(ImVec2(c.Min.x + 2 * s, y + (fh - ImGui::GetFontSize()) * 0.5f), col::textDim, t);
            ImGui::PopFont();
        };
        // What the module would cost with another band count / oversampling setting.
        auto costWith = [&](int bands, int os) {
            SatParams q = sp;
            q.numBands = bands;
            q.oversampling = os;
            return Saturator::costEstimate(q).total() * perUnit;
        };
        char tip[200];
        label("BANDS");
        IconButtonStyle st;
        st.size = fh;
        st.enabled = sp.numBands > 1;
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + labelW, y));
        std::snprintf(tip, sizeof(tip), "Fewer bands: %s%.2f %% CPU instead of %s%.2f %%", approx, costWith(std::max(1, sp.numBands - 1), sp.oversampling), approx,
                      cost.total() * perUnit);
        if (IconButton("##less", Icon::Minus, tip, st)) {
            --sp.numBands;
            ch = true;
        }
        const ImRect nb(ImVec2(c.Min.x + labelW + fh + 4 * s, y), ImVec2(c.Min.x + labelW + fh + 4 * s + 40 * s, y + fh));
        PlotFrame(dl, nb);
        PlotFrameBorder(dl, nb);
        char t[96];
        std::snprintf(t, sizeof(t), "%d", sp.numBands);
        ImGui::PushFont(fontBold());
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(std::floor(nb.GetCenter().x - ts.x * 0.5f), std::floor(nb.GetCenter().y - ts.y * 0.5f)), col::white, t);
        ImGui::PopFont();
        st.enabled = sp.numBands < kSatMaxBands;
        ImGui::SetCursorScreenPos(ImVec2(nb.Max.x + 4 * s, y));
        std::snprintf(tip, sizeof(tip), "More bands (up to 6): %s%.2f %% CPU instead of %s%.2f %%", approx, costWith(std::min(kSatMaxBands, sp.numBands + 1), sp.oversampling),
                      approx, cost.total() * perUnit);
        if (IconButton("##more", Icon::Plus, tip, st)) {
            ++sp.numBands;
            ch = true;
        }
        y += rowH;
        label("OVERSAMPLING");
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + labelW, y));
        int os = sp.oversampling;
        const char* osNames[] = {"Off", "2x", "4x"};
        const float osW = std::min(150 * s, c.GetWidth() - labelW);
        if (Segmented("os", &os, osNames, 3, osW)) {
            sp.oversampling = os;
            ch = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(340.0f * s);
            ImGui::TextUnformatted("Reduces aliasing (a harsh, glassy edge) from heavy drive. Off = zero latency.");
            const float fs = a.sampleRate();
            ImGui::Text("Off:  %s%.2f %% CPU, no latency", approx, costWith(sp.numBands, 0));
            ImGui::Text("2x:   %s%.2f %% CPU, %.2f ms latency", approx, costWith(sp.numBands, 1), 30.5f / fs * 1000.0f);
            ImGui::Text("4x:   %s%.2f %% CPU, %.2f ms latency", approx, costWith(sp.numBands, 2), 37.75f / fs * 1000.0f);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        // cost of the other oversampling settings, right of the selector
        if (c.Max.x - (c.Min.x + labelW + osW) > 120 * s) {
            ImGui::PushFont(fontSmall());
            std::snprintf(t, sizeof(t), "CPU %s%.2f / %.2f / %.2f %%", approx, costWith(sp.numBands, 0), costWith(sp.numBands, 1), costWith(sp.numBands, 2));
            dl->AddText(ImVec2(c.Min.x + labelW + osW + 10 * s, y + (fh - ImGui::GetFontSize()) * 0.5f), col::textFaint, t);
            ImGui::PopFont();
        }
        y += rowH;
        label("CPU");
        const float total = cost.total() * perUnit;
        float bandsPct = 0.0f;
        for (int b = 0; b < sp.numBands; ++b) bandsPct += cost.band[b] * perUnit;
        std::snprintf(t, sizeof(t), "%s%.2f %%", approx, total);
        ImGui::PushFont(fontBold());
        const float ty = y + (fh - ImGui::GetFontSize()) * 0.5f;
        dl->AddText(ImVec2(c.Min.x + labelW, ty), total > 1.0f ? col::warm : col::white, t);
        const float tw = ImGui::CalcTextSize(t).x;
        ImGui::PopFont();
        ImGui::PushFont(fontSmall());
        std::snprintf(t, sizeof(t), "bands %.2f · oversampling %.2f · modulation %.2f", bandsPct, cost.oversampling * perUnit, cost.modulation * perUnit);
        dl->PushClipRect(ImVec2(c.Min.x, y), ImVec2(c.Max.x, y + fh), true);
        dl->AddText(ImVec2(c.Min.x + labelW + tw + 10 * s, y + (fh - ImGui::GetFontSize()) * 0.5f), col::textDim, t);
        dl->PopClipRect();
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x, y));
        ImGui::InvisibleButton("##cpuinfo", ImVec2(c.GetWidth(), fh));
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(360.0f * s);
            if (live) ImGui::TextUnformatted("Share of one CPU core this module is using right now (measured on the audio thread), split between its parts by their relative cost.");
            else ImGui::TextUnformatted("Estimated share of one CPU core (the module is off or asleep, so there is nothing to measure).");
            ImGui::Separator();
            for (int b = 0; b < sp.numBands; ++b) {
                const SatBand& q = sp.bands[b];
                ImGui::TextColored(toVec4(bandColor(b)), "Band %d", b + 1);
                ImGui::SameLine(70 * s);
                ImGui::Text("%s%.3f %%   %s%s", approx, cost.band[b] * perUnit, q.enabled ? toString((SatStyle)q.style) : "clean", q.enabled && q.feedback > 0.0f ? " + feedback" : "");
            }
            ImGui::Text("Oversampling filters   %s%.3f %%", approx, cost.oversampling * perUnit);
            ImGui::Text("Modulation             %s%.3f %%", approx, cost.modulation * perUnit);
            ImGui::Text("Everything else        %s%.3f %%", approx, cost.base * perUnit);
            ImGui::Separator();
            ImGui::TextUnformatted("Cost grows with bands x oversampling; styles differ (the style picker shows each one's factor). "
                                   "While the gate is closed, Drive sleeps and costs nothing.");
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    if (ch) {
        a.satBand = std::clamp(a.satBand, 0, sp.numBands - 1);
        a.commit();
    }
}

// =================================================================== OUTPUT

void outputView(App& a) {
    const float s = S();
    [[maybe_unused]] const float lw = s * spec().line;
    auto& o = a.p.output;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect area = contentArea();
    const float gap = gapPx();
    const float topH = std::floor(170 * s);
    const float masterW = std::floor(250 * s);
    bool ch = false;

    // ---- level
    const ImRect lvR(area.Min, ImVec2(area.Max.x - masterW - gap, area.Min.y + topH));
    const ImRect c = Panel(dl, lvR, "OUTPUT LEVEL  ·  WHAT YOUR LISTENERS GET");
    {
        const float readW = 150 * s;
        ImGui::SetCursorScreenPos(ImVec2(c.Min.x + 2 * s, c.Min.y + 12 * s));
        HMeter(a.outDb, a.outHold, ImVec2(c.GetWidth() - readW - 12 * s, 62 * s), true);
        const ImRect rd(ImVec2(c.Max.x - readW, c.Min.y + 12 * s), ImVec2(c.Max.x - 2 * s, c.Min.y + 12 * s + 44 * s));
        PlotFrame(dl, rd);
        PlotFrameBorder(dl, rd);
        char b[24];
        if (a.outHold > -99.0f) std::snprintf(b, sizeof(b), "%.1f", a.outHold);
        else std::snprintf(b, sizeof(b), "-inf");
        ImGui::PushFont(fontBig());
        const ImVec2 ts = ImGui::CalcTextSize(b);
        const ImU32 pc = a.outHold > -0.3f ? col::closed : a.outHold > -6.0f ? spec().meterY : col::open;
        dl->AddText(ImVec2(std::floor(rd.GetCenter().x - ts.x * 0.5f - 14 * s), std::floor(rd.GetCenter().y - ts.y * 0.5f)), pc, b);
        ImGui::PopFont();
        dl->AddText(ImVec2(std::floor(rd.GetCenter().x + ts.x * 0.5f - 8 * s), rd.GetCenter().y - 2 * s), col::textDim, "dB");
        ImGui::PushFont(fontTiny());
        const char* cap = "PEAK (dBFS)";
        dl->AddText(ImVec2(std::floor(rd.GetCenter().x - ImGui::CalcTextSize(cap).x * 0.5f), rd.Max.y + 5 * s), col::textDim, cap);
        ImGui::PopFont();
        ImGui::PushFont(fontSmall());
        const char* advice = a.outHold > -0.3f   ? "Clipping: turn GAIN down."
                             : a.outHold > -3.0f ? "Hot. A little lower leaves headroom for loud moments."
                             : a.outHold > -14.0f ? "Good level."
                             : a.outHold > -99.0f ? "Quiet. Raise GAIN (or the compressor's makeup) until peaks reach about -6 dB." : "No signal.";
        dl->AddText(ImVec2(c.Min.x + 4 * s, c.Min.y + 86 * s), a.outHold > -0.3f ? col::closed : col::textDim, advice);
        ImGui::PopFont();
    }

    // ---- master
    const ImRect mR(ImVec2(lvR.Max.x + gap, area.Min.y), ImVec2(area.Max.x, area.Min.y + topH));
    const ImRect t = Panel(dl, mR, "MASTER");
    {
        KnobStyle ks;
        ks.diameter = 60.0f;
        ks.width = 110.0f;
        ks.tip = "Final level. Aim for peaks around -6 dB on the OUT meter.";
        const ImVec2 ksz = KnobSize(ks);
        ImGui::SetCursorScreenPos(ImVec2(t.Min.x + 2 * s, t.Min.y + std::floor((t.GetHeight() - ksz.y) * 0.5f)));
        ch |= Knob("gain", "GAIN", &o.gainDb, -24, 12, 0, Unit::DbSigned, Scale::Linear, ks);
        ImGui::SetCursorScreenPos(ImVec2(t.Min.x + ksz.x + 8 * s, t.GetCenter().y - ImGui::GetFrameHeight() * 0.5f));
        ch |= Toggle("Soft clip", &o.softClip, "Safety net: rounds off anything that would exceed 0 dBFS instead of letting it distort harshly. Leave it on.",
                     t.Max.x - (t.Min.x + ksz.x + 8 * s) - 2 * s);
    }

    // ---- scope + routing help
    const float helpW = std::floor(std::min(400 * s, area.GetWidth() * 0.36f));
    const ImRect scR(ImVec2(area.Min.x, area.Min.y + topH + gap), ImVec2(area.Max.x - helpW - gap, area.Max.y));
    const ImRect sc = Panel(dl, scR, "WAVEFORM  ·  FINAL OUTPUT");
    drawScope(dl, sc, a.shared().postScope, accent(220), a.sampleRate());

    const ImRect hR(ImVec2(scR.Max.x + gap, scR.Min.y), area.Max);
    const ImRect hc = Panel(dl, hR, "USING THE PROCESSED MIC IN OTHER APPS");
    char text[900];
    std::snprintf(text, sizeof(text),
                  "1. In the bottom bar, set SEND TO to a virtual input, for example \"CABLE Input\" (VB-Cable) or \"Voicemeeter Input (VAIO)\".\n\n"
                  "2. In Discord, OBS or your game, choose the matching virtual output as the microphone: \"CABLE Output\" or \"Voicemeeter Out B1\".\n\n"
                  "To just hear yourself, send to your headphones instead.\n\n"
                  "Latency now: DSP %.2f ms, about %.1f ms end to end.\n\n"
                  "Coming next: the gibAudio APO processes the mic inside Windows itself, so no virtual cable is needed.",
                  a.shared().tel.latencyMs.load(), a.status.estLatencyMs);
    panelText(hc, text);

    if (ch) a.commit();
}

} // namespace gib::ui
