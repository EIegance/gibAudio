// gibAudio - layout concept 4: the pedalboard.
//
// Every module is a stompbox on a board, signal left to right. The footswitch is the
// module's power switch; a pedal carries the two or three knobs that matter and a small
// live screen. Clicking a pedal puts its full view "on the bench" under the board.
//
// How the graphs get big without losing the board: the board has three sizes and moves
// between them with one eased animation (kAnimS).
//   FULL BOARD  pedals at full size, no bench: the overview.
//   COMPACT     pedals shrink to knobs + name + footswitch; the bench takes the rest.
//   MINI        pedals shrink to name + footswitch; the bench is as tall as the classic view.
// Opening a pedal from the full board goes to the last small size used. Pedals keep their
// horizontal position in every size (only the height changes), so the pedal under the
// mouse stays under the mouse, and nothing reacts to hover alone except a preview: resting
// on a pedal that is not on the bench shows its display large, without changing the layout.
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }

constexpr float kAnimS = 0.22f;       // board resize
constexpr float kSwitchS = 0.18f;     // bench content when another pedal is opened
constexpr float kPreviewDelayS = 0.45f;

enum BoardSize : int { kMini = 0, kCompact, kFull };

struct Anim {
    float from = 0, to = 0, t = 1;
    bool started = false;
    float value(float target, float dt, float seconds) {
        if (!started) from = to = target, t = 1, started = true;
        if (target != to) {
            from = current();
            to = target;
            t = 0;
        }
        t = std::min(1.0f, t + dt / seconds);
        return current();
    }
    float current() const {
        const float u = 1.0f - t;
        return from + (to - from) * (1.0f - u * u * u);   // ease-out cubic
    }
};

struct State {
    int size = kFull;
    int lastSmall = kCompact;
    Anim boardH;
    int benchModule = -1;
    float switchT = 1.0f;     // 0..1 since another pedal was opened
    float switchDir = 0.0f;
    float notchX = -1.0f;
    int hoverModule = -1;
    float hoverT = 0.0f;
    bool debugApplied = false;
} g;

ImU32 woodBase() { return spec().light ? col::rgba(176, 150, 116) : col::rgba(38, 28, 21); }
ImU32 woodDark() { return spec().light ? col::rgba(150, 124, 92) : col::rgba(26, 19, 14); }

void drawBoard(ImDrawList* dl, const ImRect& r) {
    const float s = S();
    const float rnd = uiRound(8.0f * s);
    dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2 * s), ImVec2(r.Max.x, r.Max.y + 2 * s), shade(90), rnd);
    GradRect(dl, r.Min, r.Max, woodBase(), woodDark(), rnd);
    dl->PushClipRect(r.Min, r.Max, true);
    // grain: long faint streaks at fixed pseudo-random heights
    unsigned seed = 7u;
    for (float y = r.Min.y + 5 * s; y < r.Max.y - 3 * s;) {
        seed = seed * 1664525u + 1013904223u;
        const float len = 0.35f + (float)((seed >> 8) & 255) / 255.0f * 0.65f;
        const float x0 = r.Min.x + (float)((seed >> 16) & 255) / 255.0f * r.GetWidth() * (1.0f - len);
        dl->AddLine(ImVec2(x0, std::floor(y) + 0.5f), ImVec2(x0 + r.GetWidth() * len, std::floor(y) + 0.5f),
                    (seed & 1) ? IM_COL32(0, 0, 0, spec().light ? 16 : 40) : IM_COL32(255, 255, 255, spec().light ? 22 : 7));
        y += (3.0f + (float)((seed >> 4) & 7)) * s;
    }
    dl->AddRectFilledMultiColor(r.Min, ImVec2(r.Max.x, r.Min.y + 14 * s), IM_COL32(0, 0, 0, 70), IM_COL32(0, 0, 0, 70), 0, 0);
    dl->PopClipRect();
    dl->AddRect(r.Min, r.Max, col::cardBorder, rnd);
}

void drawScrew(ImDrawList* dl, ImVec2 c, float r) {
    dl->AddCircleFilled(ImVec2(c.x, c.y + 0.7f), r + 0.8f, IM_COL32(0, 0, 0, 120), 12);
    dl->AddCircleFilled(c, r, IM_COL32(150, 154, 162, 255), 12);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.2f, c.y - r * 0.25f), r * 0.55f, IM_COL32(205, 208, 214, 255), 10);
    dl->AddLine(ImVec2(c.x - r * 0.6f, c.y + r * 0.35f), ImVec2(c.x + r * 0.6f, c.y - r * 0.35f), IM_COL32(60, 62, 68, 220), 1.0f);
}

// Patch cable from (a) to (b), sagging a little.
void drawCable(ImDrawList* dl, ImVec2 a, ImVec2 b, float sag) {
    const float s = S();
    const ImVec2 c1(a.x + (b.x - a.x) * 0.3f, a.y + sag), c2(a.x + (b.x - a.x) * 0.7f, b.y + sag);
    dl->AddBezierCubic(ImVec2(a.x, a.y + 2 * s), ImVec2(c1.x, c1.y + 2 * s), ImVec2(c2.x, c2.y + 2 * s), ImVec2(b.x, b.y + 2 * s), IM_COL32(0, 0, 0, 90), 5.0f * s);
    dl->AddBezierCubic(a, c1, c2, b, IM_COL32(16, 16, 18, 255), 4.0f * s);
    dl->AddBezierCubic(ImVec2(a.x, a.y - 1 * s), ImVec2(c1.x, c1.y - 1 * s), ImVec2(c2.x, c2.y - 1 * s), ImVec2(b.x, b.y - 1 * s), IM_COL32(255, 255, 255, 38), 1.0f * s);
}

void drawJack(ImDrawList* dl, ImVec2 at, bool left) {
    const float s = S();
    const float w = 7.0f * s, h = 14.0f * s;
    const ImVec2 a(left ? at.x - w : at.x, at.y - h * 0.5f), b(left ? at.x : at.x + w, at.y + h * 0.5f);
    GradRect(dl, a, b, IM_COL32(205, 208, 214, 255), IM_COL32(110, 114, 122, 255), 2.0f * s);
    dl->AddRect(a, b, IM_COL32(0, 0, 0, 140), 2.0f * s);
}

// Chrome footswitch. Returns true when clicked.
bool footswitch(ImVec2 center, float d, bool enabled) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(ImVec2(center.x - d * 0.5f, center.y - d * 0.5f));
    const bool clicked = ImGui::InvisibleButton("##foot", ImVec2(d, d));
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const float r = d * 0.5f;
    const float press = held ? 1.5f * s : 0.0f;
    dl->AddCircleFilled(ImVec2(center.x, center.y + 3.0f * s), r + 1.0f * s, IM_COL32(0, 0, 0, 110), 40);
    dl->AddCircleFilled(center, r, IM_COL32(52, 54, 60, 255), 40);                                           // collar
    dl->AddCircleFilled(center, r - 2.0f * s, IM_COL32(126, 130, 138, 255), 40);
    dl->AddCircleFilled(ImVec2(center.x, center.y - 1.0f * s), r - 3.0f * s, IM_COL32(88, 91, 98, 255), 40);
    const ImVec2 cc(center.x, center.y + press);
    const float cr = r - 6.5f * s;
    const int hi = enabled ? (hov ? 238 : 222) : 150;
    dl->AddCircleFilled(ImVec2(cc.x, cc.y + 1.5f * s), cr, IM_COL32(40, 42, 46, 255), 40);
    dl->AddCircleFilled(cc, cr, IM_COL32(hi - 62, hi - 60, hi - 54, 255), 40);
    dl->AddCircleFilled(ImVec2(cc.x - cr * 0.10f, cc.y - cr * 0.14f), cr * 0.80f, IM_COL32(hi - 26, hi - 24, hi - 18, 255), 36);
    dl->AddCircleFilled(ImVec2(cc.x - cr * 0.20f, cc.y - cr * 0.28f), cr * 0.48f, IM_COL32(hi, hi, std::min(255, hi + 4), held ? 150 : 255), 30);
    return clicked;
}

// The one switch or button a full-size pedal carries under its screen. Returns true when a parameter changed.
bool pedalExtra(App& a, int m, const ImRect& r) {
    const float s = S();
    const float w = r.GetWidth();
    ImGui::SetCursorScreenPos(r.Min);
    switch (m) {
    case kModInput: {
        static const char* const kCh[] = {"L", "R", "L+R"};
        int mode = a.p.input.channelMode;
        if (Segmented("ch", &mode, kCh, 3, w)) {
            a.p.input.channelMode = mode;
            return true;
        }
        Tip("Which device channel carries your mic.");
        return false;
    }
    case kModDenoise:
        ImGui::BeginDisabled(a.learning());
        if (TextButton(a.learning() ? "Listening..." : a.p.denoise.learned ? "Learn again" : "Learn noise", Icon::Learn,
                       "Measures 4 seconds of your room's background noise. Stay quiet while it runs.", w, !a.p.denoise.learned))
            a.startLearn();
        ImGui::EndDisabled();
        return false;
    case kModGate:
        return Toggle("SC high-pass", &a.p.gate.sidechainHpEnabled, "The gate ignores rumble and desk thumps below the cutoff when deciding to open.", w);
    case kModEq: {
        // band chips: click = on/off
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float cw = std::floor(w / (float)kEqBands);
        const float h = r.GetHeight();
        bool ch = false;
        ImGui::PushFont(fontSmallBold());
        for (int i = 0; i < kEqBands; ++i) {
            EqBand& b = a.p.eq.bands[i];
            ImGui::PushID(i);
            const ImVec2 p0(r.Min.x + (float)i * cw, r.Min.y);
            ImGui::SetCursorScreenPos(p0);
            if (ImGui::InvisibleButton("##band", ImVec2(cw - 2.0f * s, h))) {
                b.enabled = !b.enabled;
                a.eqBand = i;
                ch = true;
            }
            const bool hov = ImGui::IsItemHovered();
            const ImVec2 p1(p0.x + cw - 2.0f * s, p0.y + h);
            dl->AddRectFilled(p0, p1, b.enabled ? bandColor(i) : spec().light ? IM_COL32(255, 255, 255, hov ? 150 : 90) : IM_COL32(0, 0, 0, hov ? 120 : 80), 3.0f * s);
            dl->AddRect(p0, p1, b.enabled ? IM_COL32(0, 0, 0, 120) : bandColor(i, hov ? 255 : 150), 3.0f * s);
            char n[4];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            const ImVec2 ts = ImGui::CalcTextSize(n);
            dl->AddText(ImVec2(std::floor((p0.x + p1.x - ts.x) * 0.5f), std::floor((p0.y + p1.y - ts.y) * 0.5f)), b.enabled ? col::onAccent : col::textDim, n);
            if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Band %d  ·  %s  ·  %s\nClick: on / off. Open the pedal to shape it.", i + 1, toString((EqType)b.type), formatFreq(b.freq).c_str());
            ImGui::PopID();
        }
        ImGui::PopFont();
        return ch;
    }
    case kModComp:
        return Toggle("Leveler", &a.p.comp.upEnabled, "Lifts quiet speech towards a target level and pushes sounds below the floor down.", w);
    case kModOutput:
        return Toggle("Soft clip", &a.p.output.softClip, "Safety net: rounds off anything that would exceed 0 dBFS. Leave it on.", w);
    default: return false;
    }
}

bool hasPedalExtra(int m) { return m == kModInput || m == kModDenoise || m == kModGate || m == kModEq || m == kModComp || m == kModOutput; }

} // namespace

void Layouts::pedalLoad(const std::map<std::string, std::string>& kv) {
    if (auto it = kv.find("ui.pedal.size"); it != kv.end()) g.size = std::clamp(std::atoi(it->second.c_str()), 0, 2);
    if (auto it = kv.find("ui.pedal.small"); it != kv.end()) g.lastSmall = std::clamp(std::atoi(it->second.c_str()), 0, 1);
}

std::string Layouts::pedalSave() {
    char b[80];
    std::snprintf(b, sizeof(b), "ui.pedal.size = %d\nui.pedal.small = %d\n", g.size, g.lastSmall);
    return b;
}

void Layouts::pedalboard(App& a, const ImRect& area, float dt) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float gap = std::floor(8.0f * s);

    // Screenshots: --ui-open pedal-mini | pedal-compact | pedal-full | pedal-preview
    if (!g.debugApplied) {
        g.debugApplied = true;
        const std::string& d = a.opt_.debugOpen;
        if (d == "pedal-mini") g.size = kMini;
        else if (d == "pedal-compact") g.size = kCompact;
        else if (d == "pedal-full" || d == "pedal-preview" || d == "pedal-anim") g.size = kFull;
    }
    if (a.opt_.debugOpen == "pedal-anim" && a.frameNo_ == 113) g.size = kCompact;   // caught mid-way by --snapshot
    auto setSize = [&](int size) {
        if (size == g.size) return;
        g.size = size;
        if (size != kFull) g.lastSmall = size;
        a.markDirty();
    };
    if (g.size != kFull && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !io.WantTextInput &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        setSize(kFull);

    // ---- geometry
    const float capH = std::floor(30.0f * s);                       // caption row on the board
    const float miniH = capH + std::floor(104.0f * s);
    // COMPACT keeps the knobs on the pedals, but the bench comes first: in a window too
    // short for both, compact pedals are the mini ones.
    float compactH = capH + std::floor(226.0f * s);
    if (area.GetHeight() - compactH - gap < 470.0f * s) compactH = miniH;
    const float target = g.size == kFull ? area.GetHeight() : g.size == kCompact ? compactH : miniH;
    const float boardH = std::floor(g.boardH.value(std::min(target, area.GetHeight()), dt, kAnimS));
    const ImRect board(area.Min, ImVec2(area.Max.x, area.Min.y + boardH));
    const ImRect bench(ImVec2(area.Min.x, board.Max.y + gap), area.Max);
    const bool benchOpen = g.size != kFull;

    drawBoard(dl, board);

    // ---- caption row: what this is, board size
    {
        ImGui::PushFont(fontSmallBold());
        const float ty = std::floor(board.Min.y + (capH - ImGui::GetFontSize()) * 0.5f + 1.0f * s);
        const ImU32 tc = spec().light ? col::rgba(60, 44, 28, 220) : col::rgba(214, 196, 172, 200);
        static const char* const kSizes[] = {"MINI", "COMPACT", "FULL BOARD"};
        const float segW = 290.0f * s;
        const float segX = board.Max.x - 12.0f * s - segW;
        dl->PushClipRect(board.Min, ImVec2(segX - 70.0f * s, board.Max.y), true);
        dl->AddText(ImVec2(board.Min.x + 14.0f * s, ty), tc,
                    benchOpen ? "MIC IN  >  SIGNAL FLOWS LEFT TO RIGHT   ·   STOMP A FOOTSWITCH TO BYPASS   ·   CLICK A PEDAL TO PUT IT ON THE BENCH   ·   ESC: FULL BOARD"
                              : "MIC IN  >  SIGNAL FLOWS LEFT TO RIGHT   ·   STOMP A FOOTSWITCH TO BYPASS   ·   CLICK A PEDAL TO PUT IT ON THE BENCH   ·   REST ON ONE TO PREVIEW IT");
        dl->PopClipRect();
        dl->AddText(ImVec2(segX - ImGui::CalcTextSize("BOARD").x - 10.0f * s, ty), tc, "BOARD");
        ImGui::PopFont();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, 3.0f * s));
        ImGui::SetCursorScreenPos(ImVec2(segX, std::floor(board.Min.y + (capH - ImGui::GetFrameHeight()) * 0.5f + 1.0f * s)));
        int sz = g.size;
        setAccent(col::accent);
        if (Segmented("##boardsize", &sz, kSizes, 3, segW)) setSize(sz);
        Tip("How much room the pedals get.\nMINI: name and footswitch, the bench as large as it goes.\nCOMPACT: pedals keep their knobs.\n"
            "FULL BOARD: big pedals with their screens, no bench.");
        ImGui::PopStyleVar();
    }

    // ---- pedals
    const int n = kNumModules;
    const float padX = 16.0f * s, cableW = std::floor(20.0f * s);
    const float pw = std::floor(std::min((board.GetWidth() - 2 * padX - (float)(n - 1) * cableW) / (float)n, 236.0f * s));
    const float groupW = (float)n * pw + (float)(n - 1) * cableW;
    const float gx = std::floor(board.Min.x + (board.GetWidth() - groupW) * 0.5f);
    const float availH = board.Max.y - 10.0f * s - (board.Min.y + capH);
    const float ph = std::floor(std::min(availH, std::max(pw * 2.9f, availH * 0.8f)));
    const float py = std::floor(board.Min.y + capH + (availH - ph) * 0.5f);
    const float jackY = std::floor(py + std::min(ph * 0.5f, 150.0f * s));
    const ImVec2 mouse = io.MousePos;

    // cables first (under the pedals' shadows)
    drawCable(dl, ImVec2(board.Min.x + 2 * s, jackY), ImVec2(gx - 5 * s, jackY), 4.0f * s);
    drawCable(dl, ImVec2(gx + groupW + 5 * s, jackY), ImVec2(board.Max.x - 2 * s, jackY), 4.0f * s);
    for (int m = 0; m + 1 < n; ++m) {
        const float x0 = gx + (float)m * (pw + cableW) + pw;
        drawCable(dl, ImVec2(x0 + 5 * s, jackY), ImVec2(x0 + cableW - 5 * s, jackY), 9.0f * s);
    }

    int hovered = -1;
    int openRequest = -1;
    ImRect hovRect;
    ImGui::PushClipRect(board.Min, board.Max, true);   // also the draw list's clip rect
    for (int m = 0; m < n; ++m) {
        const ImRect r(ImVec2(gx + (float)m * (pw + cableW), py), ImVec2(gx + (float)m * (pw + cableW) + pw, py + ph));
        const ImU32 mc = moduleColor(m);
        int32_t* power = modulePower(a.p, m);
        const bool on = moduleOn(a, m);
        const bool sel = benchOpen && a.module == m;
        ImGui::PushID(m);
        setAccent(mc);

        ImGui::SetCursorScreenPos(r.Min);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##pedal", r.GetSize())) openRequest = m;
        const bool hov = ImGui::IsItemHovered();
        if (hov) hovered = m, hovRect = r;

        // enclosure
        const float rnd = uiRound(9.0f * s);
        const ImU32 base = spec().light ? col::rgba(250, 247, 240) : col::rgba(14, 15, 18);
        ImU32 top = mixCol(mc, base, spec().light ? 0.30f : 0.38f), bot = mixCol(mc, base, spec().light ? 0.46f : 0.60f);
        if (!on) top = mixCol(top, col::panel, 0.62f), bot = mixCol(bot, col::panel, 0.62f);
        drawJack(dl, ImVec2(r.Min.x, jackY), true);
        drawJack(dl, ImVec2(r.Max.x, jackY), false);
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 4 * s), ImVec2(r.Max.x, r.Max.y + 5 * s), IM_COL32(0, 0, 0, 110), rnd);
        GradRect(dl, r.Min, r.Max, top, bot, rnd);
        dl->AddRect(ImVec2(r.Min.x + 1, r.Min.y + 1), ImVec2(r.Max.x - 1, r.Max.y - 1), IM_COL32(255, 255, 255, spec().light ? 90 : 34), rnd);
        dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 170), rnd);
        if (sel) {
            dl->AddRect(ImVec2(r.Min.x - 2 * s, r.Min.y - 2 * s), ImVec2(r.Max.x + 2 * s, r.Max.y + 2 * s), col::accent, rnd + 2 * s, 0, 2.0f * s);
            if (spec().glow > 0.0f)
                dl->AddRect(ImVec2(r.Min.x - 4 * s, r.Min.y - 4 * s), ImVec2(r.Max.x + 4 * s, r.Max.y + 4 * s), withAlpha(col::accent, 60), rnd + 4 * s, 0, 2.0f * s);
        } else if (hov) {
            dl->AddRect(ImVec2(r.Min.x - 1 * s, r.Min.y - 1 * s), ImVec2(r.Max.x + 1 * s, r.Max.y + 1 * s), hl(130), rnd + 1 * s, 0, 1.5f * s);
        }
        if (ph > 150.0f * s) {
            const float o = 9.0f * s;
            drawScrew(dl, ImVec2(r.Min.x + o, r.Min.y + o), 3.0f * s);
            drawScrew(dl, ImVec2(r.Max.x - o, r.Min.y + o), 3.0f * s);
            drawScrew(dl, ImVec2(r.Min.x + o, r.Max.y - o), 3.0f * s);
            drawScrew(dl, ImVec2(r.Max.x - o, r.Max.y - o), 3.0f * s);
        }

        // ---- bottom block, anchored to the pedal's bottom: name, status, LED, footswitch
        const bool large = ph > 300.0f * s;
        const float d = std::floor(std::clamp(ph * 0.15f, 30.0f * s, 62.0f * s));
        const ImVec2 fc(std::floor(r.GetCenter().x), std::floor(r.Max.y - 9.0f * s - d * 0.5f));
        const float ledY = fc.y - d * 0.5f - 9.0f * s;
        ImGui::PushFont(fontTiny());
        const float statusH = ImGui::GetFontSize() + 4.0f * s;
        ImGui::PopFont();
        const float statusY = ledY - 8.0f * s - statusH;
        ImGui::PushFont(large ? fontTitle() : fontBold());
        const float nameH = ImGui::GetFontSize();
        const float nameY = std::floor(statusY - nameH - 3.0f * s);
        {
            const char* nm = moduleName(m);
            const float track = large ? 2.0f * s : 0.6f * s;   // spaced caps, like a silk-screened name
            float tw = 0;
            for (const char* c = nm; *c; ++c) tw += ImGui::CalcTextSize(c, c + 1).x + track;
            tw -= track;
            const float fit = std::min(1.0f, (pw - 10.0f * s) / std::max(tw, 1.0f));
            float x = std::floor(r.GetCenter().x - tw * fit * 0.5f);
            const ImU32 nc = on ? col::white : col::textDim;
            for (const char* c = nm; *c; ++c) {
                dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * fit, ImVec2(x, nameY), nc, c, c + 1);
                x += (ImGui::CalcTextSize(c, c + 1).x + track) * fit;
            }
        }
        ImGui::PopFont();
        {
            // status: a small LCD chip, so its colours read on any enclosure
            ImGui::PushFont(fontTiny());
            const ImRect chip(ImVec2(r.Min.x + 14.0f * s, statusY), ImVec2(r.Max.x - 14.0f * s, statusY + statusH));
            dl->AddRectFilled(chip.Min, chip.Max, col::plotBg, 3.0f * s);
            beginScreenInk();
            char info[64];
            ImU32 ic;
            moduleStatus(a, m, info, sizeof(info), &ic);
            for (char* c = info; *c; ++c) *c = (char)std::toupper((unsigned char)*c);
            const ImVec2 ts = ImGui::CalcTextSize(info);
            dl->PushClipRect(chip.Min, chip.Max, true);
            dl->AddText(ImVec2(std::floor(chip.GetCenter().x - ts.x * 0.5f), std::floor(chip.GetCenter().y - ts.y * 0.5f)), ic, info);
            dl->PopClipRect();
            endScreenInk();
            dl->AddRect(chip.Min, chip.Max, IM_COL32(0, 0, 0, 110), 3.0f * s);
            ImGui::PopFont();
        }
        {
            const ImVec2 lc(fc.x, ledY);
            const ImU32 lit = col::rgba(255, 72, 60);
            dl->AddCircleFilled(lc, 5.5f * s, IM_COL32(0, 0, 0, 150), 16);
            if (on) {
                if (spec().glow > 0.0f) dl->AddCircleFilled(lc, 9.0f * s, withAlpha(lit, 60), 20);
                dl->AddCircleFilled(lc, 4.2f * s, lit, 16);
                dl->AddCircleFilled(ImVec2(lc.x - 1.2f * s, lc.y - 1.2f * s), 1.5f * s, IM_COL32(255, 220, 210, 230), 8);
            } else {
                dl->AddCircleFilled(lc, 4.2f * s, col::rgba(70, 30, 28), 16);
            }
        }
        if (footswitch(fc, d, power != nullptr)) {
            if (power) {
                *power = !*power;
                a.commit();
            } else {
                openRequest = m;
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", power ? (*power ? "Footswitch: bypass this module" : "Footswitch: switch this module on")
                                          : "This stage is always part of the chain. Click to open it.");

        // ---- top area: knobs, then the screen, revealed as the pedal gets taller
        const ImRect topArea(ImVec2(r.Min.x + 8.0f * s, r.Min.y + 9.0f * s), ImVec2(r.Max.x - 8.0f * s, nameY - 6.0f * s));
        if (topArea.GetHeight() > 12.0f * s) {
            ImGui::PushClipRect(topArea.Min, topArea.Max, true);
            KeyKnob kn[3];
            int nk = m == kModEq ? 0 : keyKnobs(a, m, kn);   // the EQ pedal is all screen
            const float minCell = 50.0f * s;
            nk = std::min(nk, std::max(1, (int)(topArea.GetWidth() / minCell)));
            float y = topArea.Min.y;
            if (nk > 0) {
                KnobStyle ks;
                ks.diameter = 36.0f;
                const float cell = std::floor(std::min(topArea.GetWidth() / (float)nk, 74.0f * s));
                ks.width = cell / s;
                float x = std::floor(topArea.GetCenter().x - cell * (float)nk * 0.5f);
                bool ch = false;
                for (int k = 0; k < nk; ++k) {
                    ImGui::SetCursorScreenPos(ImVec2(x, y));
                    ks.tip = kn[k].tip;
                    ch |= Knob(kn[k].id, kn[k].label, kn[k].v, kn[k].vmin, kn[k].vmax, kn[k].def, kn[k].unit, kn[k].scale, ks);
                    x += cell;
                }
                if (ch) a.commit();
                y += KnobSize(ks).y + 6.0f * s;
            }
            ImRect scr(ImVec2(topArea.Min.x + 2.0f * s, y), ImVec2(topArea.Max.x - 2.0f * s, topArea.Max.y - 2.0f * s));
            const float extraH = ImGui::GetFrameHeight();
            if (hasPedalExtra(m) && scr.GetHeight() >= 110.0f * s + extraH) {   // tall pedals: one switch under the screen
                if (pedalExtra(a, m, ImRect(ImVec2(scr.Min.x, scr.Max.y - extraH), scr.Max))) a.commit();
                scr.Max.y -= extraH + 6.0f * s;
            }
            if (scr.GetHeight() >= 34.0f * s) moduleScreen(a, m, scr, false);
            ImGui::PopClipRect();
        }
        ImGui::PopID();
    }
    ImGui::PopClipRect();
    setAccent(col::accent);

    if (openRequest >= 0) {
        if (a.module != openRequest) {
            g.switchDir = openRequest > a.module ? 1.0f : -1.0f;
            a.module = openRequest;
            if (benchOpen) g.switchT = 0.0f;
        }
        if (g.size == kFull) setSize(g.lastSmall);
        a.markDirty();
    }

    // ---- bench: the open pedal's full view
    // It is laid out at its final size and slides in from under the window's edge like a drawer,
    // so the view never reflows through squeezed sizes while the board animates.
    const float smallH = g.lastSmall == kCompact ? compactH : miniH;
    const float benchH = std::max(area.GetHeight() - smallH - gap, area.Max.y - bench.Min.y);
    if (bench.Min.y < area.Max.y - 6.0f * s && benchH > 200.0f * s) {
        if (g.benchModule != a.module) {
            if (g.benchModule >= 0 && g.switchT >= 1.0f) g.switchT = 0.0f;   // changed elsewhere (undo, keyboard)
            g.benchModule = a.module;
        }
        g.switchT = std::min(1.0f, g.switchT + dt / kSwitchS);
        const float u = 1.0f - g.switchT, ease = 1.0f - u * u * u;
        ImRect br(bench.Min, ImVec2(bench.Max.x, bench.Min.y + benchH));
        br.Translate(ImVec2(std::floor(g.switchDir * 26.0f * s * (1.0f - ease)), 0.0f));
        ImGui::PushClipRect(ImVec2(area.Min.x, bench.Min.y - 8.0f * s), area.Max, true);
        a.modulePanel(br);
        ImGui::PopClipRect();
        // notch: the bench points at its pedal, and slides there
        const float nx = gx + (float)a.module * (pw + cableW) + pw * 0.5f;
        g.notchX = g.notchX < 0.0f ? nx : g.notchX + (nx - g.notchX) * std::min(1.0f, dt * 18.0f);
        const float ny = bench.Min.y;
        dl->AddTriangleFilled(ImVec2(g.notchX - 9.0f * s, ny + 1.0f), ImVec2(g.notchX + 9.0f * s, ny + 1.0f), ImVec2(g.notchX, ny - 7.0f * s), moduleColor(a.module));
        if (ease < 1.0f)   // the new view fades in from the panel colour
            ImGui::GetForegroundDrawList()->AddRectFilled(bench.Min, bench.Max, withAlpha(col::panel, (int)(230.0f * (1.0f - ease))), uiRound(8.0f * s));
    } else {
        g.benchModule = -1;
        g.notchX = -1.0f;
    }

    // ---- preview: rest on a pedal that isn't on the bench and its display comes up large
    const bool busy = ImGui::IsAnyMouseDown() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || g.boardH.t < 1.0f;
    if (hovered >= 0 && !busy && !(benchOpen && hovered == a.module)) {
        g.hoverT = hovered == g.hoverModule ? g.hoverT + dt : 0.0f;
        g.hoverModule = hovered;
    } else {
        g.hoverModule = -1;
        g.hoverT = 0.0f;
    }
    int preview = g.hoverT > kPreviewDelayS ? g.hoverModule : -1;
    if (a.opt_.debugOpen == "pedal-preview") {
        preview = kModComp;
        hovRect = ImRect(ImVec2(gx + (float)preview * (pw + cableW), py), ImVec2(gx + (float)preview * (pw + cableW) + pw, py + ph));
        g.hoverT = 10.0f;
    }
    if (preview >= 0) {
        const float grow = std::clamp((g.hoverT - kPreviewDelayS) / 0.14f, 0.0f, 1.0f);
        const float k = 0.90f + 0.10f * (1.0f - (1.0f - grow) * (1.0f - grow));
        const ImVec2 full(std::min(600.0f * s, area.GetWidth() * 0.5f), std::min(330.0f * s, area.GetHeight() * 0.5f));
        const ImVec2 size(std::floor(full.x * k), std::floor(full.y * k));
        ImVec2 pos;
        if (benchOpen) {   // under the board, centred on the pedal
            pos = ImVec2(hovRect.GetCenter().x - size.x * 0.5f, board.Max.y + 6.0f * s);
        } else {           // beside the pedal, towards the middle of the board
            const bool right = hovRect.GetCenter().x < area.GetCenter().x;
            pos = ImVec2(right ? hovRect.Max.x + 10.0f * s : hovRect.Min.x - 10.0f * s - size.x, hovRect.Min.y + 14.0f * s);
        }
        pos.x = std::floor(std::clamp(pos.x, area.Min.x + 4.0f * s, area.Max.x - size.x - 4.0f * s));
        pos.y = std::floor(std::clamp(pos.y, area.Min.y + 4.0f * s, area.Max.y - size.y - 4.0f * s));
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * s, 8.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, uiRound(8.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, toVec4(col::popup));
        ImGui::PushStyleColor(ImGuiCol_Border, toVec4(moduleColor(preview)));
        if (ImGui::Begin("##pedalpreview", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove)) {
            ImDrawList* pd = ImGui::GetWindowDrawList();
            const ImVec2 c0 = ImGui::GetCursorScreenPos();
            const ImVec2 av = ImGui::GetContentRegionAvail();
            ImGui::PushFont(fontBold());
            pd->AddText(c0, moduleColor(preview), moduleTitle(preview));
            const float tw = ImGui::CalcTextSize(moduleTitle(preview)).x;
            const float lineH = ImGui::GetFontSize();
            ImGui::PopFont();
            char info[64];
            ImU32 ic;
            moduleStatus(a, preview, info, sizeof(info), &ic);
            ImGui::PushFont(fontSmall());
            pd->AddText(ImVec2(c0.x + tw + 12.0f * s, c0.y + 2.0f * s), ic, info);
            const char* hint = "click the pedal to open it";
            pd->AddText(ImVec2(c0.x + av.x - ImGui::CalcTextSize(hint).x, c0.y + 2.0f * s), col::textFaint, hint);
            ImGui::PopFont();
            setAccent(moduleColor(preview));
            moduleScreen(a, preview, ImRect(ImVec2(c0.x, c0.y + lineH + 7.0f * s), ImVec2(c0.x + av.x, c0.y + av.y)), true);
            setAccent(col::accent);
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
    }
}

} // namespace gib::ui
