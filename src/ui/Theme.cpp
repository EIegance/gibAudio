#include "ui/Theme.h"
#include "engine/SharedState.h"
#include <windows.h>
#include <algorithm>
#include <string>

namespace gib::ui {

namespace {
ImFont* g_tiny = nullptr;
ImFont* g_small = nullptr;
ImFont* g_smallBold = nullptr;
ImFont* g_bold = nullptr;
ImFont* g_title = nullptr;
ImFont* g_big = nullptr;
ImU32 g_accent = IM_COL32(56, 214, 196, 255);
} // namespace

ImFont* fontTiny() { return g_tiny; }
ImFont* fontSmall() { return g_small; }
ImFont* fontSmallBold() { return g_smallBold; }
ImFont* fontBold() { return g_bold; }
ImFont* fontTitle() { return g_title; }
ImFont* fontBig() { return g_big; }

ImU32 withAlpha(ImU32 c, int alpha) { return (c & 0x00FFFFFFu) | ((ImU32)std::clamp(alpha, 0, 255) << 24); }

ImU32 mixCol(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int shift) {
        const float x = (float)((a >> shift) & 0xFF), y = (float)((b >> shift) & 0xFF);
        return (ImU32)(x + (y - x) * t + 0.5f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

ImVec4 toVec4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

void setAccent(ImU32 c) {
    g_accent = c;
    // Keep stock ImGui widgets (combos, selectables, text selection) on the accent too.
    ImVec4* cl = ImGui::GetStyle().Colors;
    cl[ImGuiCol_Header] = toVec4(withAlpha(c, 50));
    cl[ImGuiCol_HeaderHovered] = toVec4(withAlpha(c, 80));
    cl[ImGuiCol_HeaderActive] = toVec4(withAlpha(c, 110));
    cl[ImGuiCol_CheckMark] = toVec4(c);
    cl[ImGuiCol_SliderGrab] = toVec4(withAlpha(c, 150));
    cl[ImGuiCol_SliderGrabActive] = toVec4(c);
    cl[ImGuiCol_TextSelectedBg] = toVec4(withAlpha(c, 90));
    cl[ImGuiCol_NavCursor] = toVec4(withAlpha(c, 160));
}
ImU32 accent(int alpha) { return withAlpha(g_accent, alpha); }

// ------------------------------------------------------------------ styles
namespace {
constexpr int kModuleColors = 7, kBandColors = 8;
int g_style = 0;
float g_lastScale = 1.0f;
StyleSpec g_spec;
ImU32 g_hiBase = IM_COL32(255, 255, 255, 255);
ImU32 g_module[kModuleColors];
ImU32 g_band[kBandColors];

// Inks that differ between the body and a display when a style puts dark screens on a light body.
struct Inks {
    ImU32 text, textDim, textFaint, white, onAccent, grid, gridStrong, accent, warm, boost, open, closed, closedSoft;
    ImU32 warmHi, warmLo, boostHi, boostLo, level, levelLo, mic, grip, hiBase;
    ImU32 module[kModuleColors], band[kBandColors];
    float hi;
};
Inks g_screenInks, g_bodyInks;
bool g_screenSwap = false;   // the style has separate screen inks
bool g_inScreen = false;

constexpr ImU32 rgb(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
constexpr ImU32 kWhite = rgb(255, 255, 255), kBlack = rgb(0, 0, 0);
// d > 0 lightens, d < 0 darkens.
ImU32 tone(ImU32 c, float d) { return d >= 0.0f ? mixCol(c, kWhite | (c & 0xFF000000u), d) : mixCol(c, kBlack | (c & 0xFF000000u), -d); }

// ---- style 0: every value is the original hand-tuned look.
void studioDark() {
    using namespace col;
    g_spec = StyleSpec{};
    g_hiBase = kWhite;
    g_screenSwap = g_inScreen = false;
    bg = rgb(13, 15, 19);
    panel = rgb(24, 27, 34);
    panelHi = rgb(31, 35, 44);
    panelLo = rgb(21, 24, 30);
    panel2 = rgb(36, 41, 51);
    panel3 = rgb(48, 54, 67);
    plotBg = rgb(9, 11, 14);
    border = rgb(52, 58, 71);
    borderDark = rgb(6, 7, 9);
    grid = rgb(255, 255, 255, 14);
    gridStrong = rgb(255, 255, 255, 34);
    text = rgb(224, 229, 238);
    textDim = rgb(138, 147, 163);
    textFaint = rgb(96, 104, 120);
    white = rgb(242, 245, 250);
    onAccent = rgb(10, 12, 16);
    col::accent = rgb(56, 214, 196);
    warm = rgb(255, 160, 64);
    boost = rgb(96, 190, 255);
    open = rgb(88, 222, 128);
    closed = rgb(238, 82, 92);
    closedSoft = rgb(244, 120, 128);
    warmHi = rgb(255, 176, 96), warmLo = rgb(230, 120, 50);
    boostHi = rgb(130, 210, 255), boostLo = rgb(70, 150, 230);
    dangerHi = rgb(214, 66, 78), dangerLo = rgb(150, 36, 48), dangerRim = rgb(255, 150, 156, 200);
    onDanger = white;
    level = rgb(170, 182, 204);
    levelLo = rgb(120, 132, 154);
    mic = rgb(150, 165, 188);
    grip = rgb(200, 206, 218);
    field = rgb(15, 17, 22);
    fieldHover = rgb(24, 27, 35);
    fieldActive = rgb(30, 34, 43);
    popup = rgb(27, 31, 39, 252);
    modal = rgb(30, 34, 43);
    headHi = rgb(47, 53, 65), headLo = rgb(36, 41, 51);
    panelBorder = rgb(62, 69, 84);
    panelTitle = rgb(196, 203, 216);
    frameHi = rgb(27, 30, 38), frameLo = rgb(19, 21, 27);
    frameHeadHi = rgb(44, 49, 61), frameHeadLo = rgb(30, 34, 43);
    frameBorder = rgb(60, 67, 82);
    barHi = rgb(44, 49, 61), barLo = rgb(27, 30, 38), barBorder = rgb(64, 71, 87);
    statusHi = rgb(30, 34, 42), statusLo = rgb(22, 25, 31);
    cardBorder = rgb(58, 64, 78);
    cardHi = rgb(36, 40, 50), cardHover = rgb(44, 49, 61), cardLo = rgb(24, 27, 34);
    cardSelHi = rgb(52, 58, 72), cardSelLo = rgb(32, 36, 45);
    iconDim = rgb(110, 120, 138);
    btnHi = rgb(50, 56, 69), btnHover = rgb(64, 71, 87), btnHeld = rgb(30, 34, 42);
    btnLo = rgb(33, 37, 46), btnLoHover = rgb(44, 50, 62), btnLoHeld = rgb(38, 43, 53);
    btnActive = rgb(58, 65, 80);
    plotBorder = kBlack;
    well = plotBg, wellBorder = plotBorder;
    select = col::accent, onSelect = onAccent;
    scrollHover = rgb(70, 78, 95), scrollActive = rgb(90, 99, 118);
    static const ImU32 mod[kModuleColors] = {
        rgb(110, 158, 255),   // Input: blue
        rgb(170, 140, 255),   // AI Denoise: violet
        rgb(56, 214, 196),    // Gate: teal
        rgb(242, 204, 82),    // EQ: gold
        rgb(255, 150, 66),    // Compressor: orange
        rgb(255, 98, 140),    // Color: pink-red
        rgb(126, 217, 120),   // Output: green
    };
    static const ImU32 band[kBandColors] = {
        rgb(255, 99, 99),   rgb(255, 168, 64), rgb(240, 220, 80),  rgb(120, 220, 110),
        rgb(56, 214, 196),  rgb(80, 160, 255), rgb(160, 120, 255), rgb(240, 110, 200),
    };
    std::copy(mod, mod + kModuleColors, g_module);
    std::copy(band, band + kBandColors, g_band);
}

// ---- the other styles: a handful of base tones; everything else is derived, then touched up.
struct Base {
    bool light;
    float grad;   // strength of top-to-bottom gradients (0 = flat fills)
    ImU32 bg, frame, panel, head, bar, card, cardSel, raised, raisedHover, plot, field, border;
    ImU32 text, textDim, textFaint, ink, onAccent;
    ImU32 accent, warm, boost, open, closed, level;
    ImU32 well, select, onSelect;   // 0 = derive
    ImU32 meterG, meterY, meterR;
    int gridA, gridStrongA;
    ImU32 module[kModuleColors];
    ImU32 band[kBandColors];
};

void build(const Base& b, const StyleSpec& shape) {
    using namespace col;
    const float up = b.grad * (b.light ? 4.0f : 0.6f), down = b.grad * (b.light ? 0.7f : 2.0f);
    g_hiBase = b.light ? b.ink : kWhite;
    g_screenSwap = g_inScreen = false;
    bg = b.bg;
    panel = b.panel;
    panelHi = tone(b.panel, up);
    panelLo = tone(b.panel, -down);
    panel2 = b.raised;
    panel3 = b.raisedHover;
    plotBg = b.plot;
    border = b.border;
    borderDark = b.light ? b.border : tone(b.bg, -0.45f);
    grid = withAlpha(g_hiBase, b.gridA);
    gridStrong = withAlpha(g_hiBase, b.gridStrongA);
    text = b.text;
    textDim = b.textDim;
    textFaint = b.textFaint;
    white = b.ink;
    onAccent = b.onAccent;
    col::accent = b.accent;
    warm = b.warm;
    boost = b.boost;
    open = b.open;
    closed = b.closed;
    closedSoft = b.light ? tone(b.closed, -0.08f) : tone(b.closed, 0.16f);
    warmHi = tone(b.warm, b.grad > 0 ? 0.12f : 0.0f), warmLo = tone(b.warm, b.grad > 0 ? -0.14f : 0.0f);
    boostHi = tone(b.boost, b.grad > 0 ? 0.14f : 0.0f), boostLo = tone(b.boost, b.grad > 0 ? -0.14f : 0.0f);
    dangerHi = tone(b.closed, b.light ? 0.0f : -0.08f), dangerLo = tone(b.closed, b.grad > 0 ? -0.34f : -0.08f);
    dangerRim = withAlpha(tone(b.closed, b.light ? -0.25f : 0.4f), 200);
    onDanger = b.light ? kWhite : b.ink;
    level = b.level;
    levelLo = mixCol(b.level, b.plot, 0.3f);
    mic = b.level;
    grip = mixCol(b.ink, b.plot, 0.22f);
    field = b.field;
    fieldHover = mixCol(b.field, b.ink, 0.05f);
    fieldActive = mixCol(b.field, b.ink, 0.09f);
    modal = b.light ? tone(b.panel, 0.5f) : mixCol(b.panel, b.raised, 0.5f);
    popup = withAlpha(modal, 252);
    headHi = tone(b.head, up), headLo = tone(b.head, -down);
    panelBorder = b.border;
    panelTitle = mixCol(b.text, b.textDim, 0.3f);
    frameHi = tone(b.frame, up), frameLo = tone(b.frame, -down);
    frameHeadHi = tone(b.bar, up), frameHeadLo = tone(b.bar, -down);
    frameBorder = b.border;
    barHi = tone(b.bar, up * 1.5f), barLo = tone(b.bar, -down * 1.5f), barBorder = b.border;
    statusHi = tone(b.bar, up * 0.5f), statusLo = tone(b.bar, -down);
    cardBorder = b.border;
    cardHi = tone(b.card, up), cardLo = tone(b.card, -down);
    cardHover = mixCol(cardHi, b.ink, b.light ? 0.05f : 0.07f);
    cardSelHi = tone(b.cardSel, up), cardSelLo = tone(b.cardSel, -down);
    iconDim = b.textFaint;
    btnHi = tone(b.raised, up * 1.5f), btnLo = tone(b.raised, -down * 1.5f);
    btnHover = tone(b.raisedHover, up * 1.5f), btnLoHover = tone(b.raisedHover, -down * 1.5f);
    btnHeld = mixCol(b.raised, b.light ? b.ink : b.bg, b.light ? 0.12f : 0.4f), btnLoHeld = mixCol(b.raised, b.light ? b.ink : b.bg, b.light ? 0.07f : 0.2f);
    btnActive = mixCol(b.raisedHover, b.ink, 0.1f);
    plotBorder = b.light ? mixCol(b.border, b.ink, 0.12f) : tone(b.plot, -0.6f);
    well = b.well ? b.well : b.plot, wellBorder = b.well ? b.border : plotBorder;
    select = b.select ? b.select : b.accent, onSelect = b.select ? b.onSelect : b.onAccent;
    scrollHover = mixCol(b.raisedHover, b.textDim, 0.3f), scrollActive = mixCol(b.raisedHover, b.textDim, 0.6f);
    std::copy(b.module, b.module + kModuleColors, g_module);
    std::copy(b.band, b.band + kBandColors, g_band);

    g_spec = shape;
    g_spec.light = b.light;
    g_spec.lightScreens = b.light;
    // knob: a graded body unless the style is flat
    const bool flat = b.grad <= 0.0f;
    g_spec.knobFaceHi = tone(b.raised, flat ? 0.0f : b.light ? 0.6f : 0.10f);
    g_spec.knobFaceHover = mixCol(g_spec.knobFaceHi, b.ink, b.light ? 0.04f : 0.06f);
    g_spec.knobFaceActive = mixCol(g_spec.knobFaceHi, b.ink, b.light ? 0.08f : 0.12f);
    g_spec.knobFaceLo = tone(b.raised, flat ? 0.0f : b.light ? -0.12f : -0.30f);
    g_spec.knobRimHi = flat ? mixCol(b.raised, b.ink, 0.25f) : b.light ? kWhite : mixCol(b.raisedHover, b.ink, 0.30f);
    g_spec.knobRimLo = flat ? g_spec.knobRimHi : b.light ? mixCol(b.border, b.ink, 0.25f) : tone(b.bg, -0.2f);
    g_spec.knobPointer = b.ink;
    g_spec.knobGroove = b.light ? mixCol(b.panel, b.ink, 0.14f) : mixCol(b.raised, b.plot, 0.25f);
    g_spec.knobGrooveEdge = b.light ? mixCol(b.panel, b.ink, 0.30f) : tone(b.plot, -0.35f);
    g_spec.pwrHi = btnHi, g_spec.pwrHover = btnHover, g_spec.pwrLo = flat ? btnLo : tone(btnLo, b.light ? -0.05f : -0.2f);
    g_spec.meterG = b.meterG, g_spec.meterY = b.meterY, g_spec.meterR = b.meterR;
    g_spec.meterGLo = flat ? b.meterG : tone(b.meterG, -0.28f);
    const ImU32 zones[3] = {b.meterG, b.meterY, b.meterR};
    for (int z = 0; z < 3; ++z) {
        g_spec.hmeter[z][0] = flat ? zones[z] : tone(zones[z], 0.10f);
        g_spec.hmeter[z][1] = flat ? zones[z] : tone(zones[z], -0.22f);
    }
}

void graphitePro() {
    Base b{};
    b.light = false;
    b.grad = 0.0f;
    b.bg = rgb(27, 29, 33), b.frame = rgb(34, 36, 41), b.panel = rgb(41, 44, 49), b.head = rgb(49, 52, 58);
    b.bar = rgb(44, 47, 53), b.card = rgb(41, 44, 49), b.cardSel = rgb(56, 60, 67);
    b.raised = rgb(58, 62, 69), b.raisedHover = rgb(72, 76, 85), b.plot = rgb(22, 24, 27), b.field = rgb(26, 28, 32);
    b.border = rgb(64, 68, 76);
    b.text = rgb(212, 216, 222), b.textDim = rgb(150, 156, 166), b.textFaint = rgb(112, 118, 128), b.ink = rgb(238, 240, 244);
    b.onAccent = rgb(18, 20, 24);
    b.accent = rgb(104, 172, 228);
    b.warm = rgb(232, 152, 84), b.boost = rgb(110, 178, 232), b.open = rgb(108, 196, 132), b.closed = rgb(222, 98, 104);
    b.level = rgb(156, 164, 178);
    b.meterG = rgb(96, 190, 140), b.meterY = rgb(220, 190, 96), b.meterR = rgb(224, 96, 96);
    b.gridA = 13, b.gridStrongA = 30;
    const ImU32 mod[] = {rgb(116, 160, 230), rgb(164, 146, 226), rgb(86, 190, 180), rgb(218, 188, 104),
                         rgb(228, 150, 96),  rgb(222, 116, 146), rgb(134, 196, 128)};
    const ImU32 band[] = {rgb(226, 110, 110), rgb(228, 160, 90),  rgb(214, 198, 104), rgb(130, 196, 120),
                          rgb(86, 190, 180),  rgb(104, 160, 228), rgb(160, 134, 226), rgb(216, 124, 186)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp;
    sp.knob = KnobKind::Ring;
    sp.panel = PanelKind::Flat;
    sp.meter = MeterKind::Line;
    sp.toggle = ToggleKind::Box;
    sp.labelBold = false;
    sp.labelAbove = true;
    sp.rounding = 0.35f;
    sp.shadow = 0.0f;
    sp.hi = 0.9f;
    sp.glow = 0.0f;
    sp.inset = 0.0f;
    sp.hairline = true;
    sp.knobPointerW = 2.0f;
    build(b, sp);
    g_spec.knobGroove = rgb(64, 68, 76);
    g_spec.knobPointer = b.ink;
}

// ---- matte hardware pair: one solid body colour, hairline outlines, black knobs, dark screens, a single peach highlight.
Inks captureInks() {
    using namespace col;
    Inks k{text, textDim, textFaint, white, onAccent, grid, gridStrong, col::accent, warm, boost, open, closed, closedSoft,
           warmHi, warmLo, boostHi, boostLo, level, levelLo, mic, grip, g_hiBase, {}, {}, g_spec.hi};
    std::copy(g_module, g_module + kModuleColors, k.module);
    std::copy(g_band, g_band + kBandColors, k.band);
    return k;
}
void applyInks(const Inks& k) {
    using namespace col;
    text = k.text, textDim = k.textDim, textFaint = k.textFaint, white = k.white, onAccent = k.onAccent;
    grid = k.grid, gridStrong = k.gridStrong, col::accent = k.accent, warm = k.warm, boost = k.boost, open = k.open, closed = k.closed;
    closedSoft = k.closedSoft, warmHi = k.warmHi, warmLo = k.warmLo, boostHi = k.boostHi, boostLo = k.boostLo;
    level = k.level, levelLo = k.levelLo, mic = k.mic, grip = k.grip;
    g_hiBase = k.hiBase;
    g_spec.hi = k.hi;
    std::copy(k.module, k.module + kModuleColors, g_module);
    std::copy(k.band, k.band + kBandColors, g_band);
}

const ImU32 kPeach = rgb(245, 198, 165);

StyleSpec matteShape() {
    StyleSpec sp;
    sp.rounding = 2.0f;
    sp.screenRound = 1.5f;
    sp.shadow = 0.0f;
    sp.hi = 1.0f;
    sp.glow = 0.0f;
    sp.inset = 0.0f;
    sp.knob = KnobKind::Cap;
    sp.panel = PanelKind::Outline;
    sp.meter = MeterKind::Smooth;
    sp.toggle = ToggleKind::Fill;
    sp.labelCase = LabelCase::Lower;
    sp.labelBold = false;
    sp.pill = true;
    sp.hairline = true;
    sp.valueBox = false;
    sp.selectFill = true;
    sp.knobTicks = false;
    sp.knobArc = 2.0f;
    sp.knobPointerW = 1.5f;
    return sp;
}

void matteFinish(ImU32 body) {
    // header strips are part of the body: no fill, no rule
    col::headHi = col::headLo = body;
    col::borderDark = 0;
    col::frameHeadHi = col::frameHeadLo = body;
    g_spec.knobFaceHi = g_spec.knobFaceLo = g_spec.knobRimHi = g_spec.knobRimLo = rgb(24, 23, 21);
    g_spec.knobFaceHover = rgb(38, 36, 33), g_spec.knobFaceActive = rgb(48, 46, 42);
    g_spec.knobPointer = rgb(250, 246, 238);
    g_spec.knobGrooveEdge = body;
    g_spec.pwrHi = g_spec.pwrLo = body;
}

void matteCharcoal() {
    Base b{};
    b.light = false;
    b.grad = 0.0f;
    const ImU32 body = rgb(50, 47, 41);
    b.bg = rgb(43, 40, 35), b.frame = body, b.panel = body, b.head = body, b.bar = body, b.card = body, b.cardSel = rgb(70, 65, 57);
    b.raised = body, b.raisedHover = rgb(68, 64, 56), b.plot = rgb(19, 18, 16), b.field = rgb(40, 38, 33);
    b.border = rgb(104, 98, 87);
    b.text = rgb(218, 212, 200), b.textDim = rgb(164, 158, 146), b.textFaint = rgb(124, 119, 108), b.ink = rgb(246, 242, 232);
    b.onAccent = rgb(30, 26, 22);
    b.accent = kPeach;
    b.warm = rgb(236, 150, 92), b.boost = rgb(140, 182, 218), b.open = rgb(160, 206, 150), b.closed = rgb(230, 114, 104);
    b.level = rgb(150, 145, 134);
    b.meterG = rgb(160, 204, 146), b.meterY = rgb(232, 204, 124), b.meterR = rgb(230, 110, 98);
    b.well = rgb(41, 38, 33), b.select = kPeach, b.onSelect = rgb(40, 33, 27);
    b.gridA = 14, b.gridStrongA = 34;
    const ImU32 mod[] = {rgb(152, 178, 208), rgb(186, 166, 208), rgb(146, 198, 182), rgb(224, 200, 140),
                         kPeach,             rgb(230, 162, 162), rgb(178, 206, 150)};
    const ImU32 band[] = {rgb(230, 140, 132), kPeach,             rgb(226, 206, 140), rgb(172, 206, 150),
                          rgb(146, 198, 182), rgb(152, 178, 214), rgb(186, 166, 214), rgb(222, 160, 196)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    build(b, matteShape());
    matteFinish(body);
    g_spec.knobGroove = rgb(72, 68, 60);
}

void matteCream() {
    matteCharcoal();   // its inks are what the dark screens use
    const Inks screen = captureInks();
    Base b{};
    b.light = true;
    b.grad = 0.0f;
    const ImU32 body = rgb(232, 227, 213);
    b.bg = rgb(223, 218, 203), b.frame = body, b.panel = body, b.head = body, b.bar = body, b.card = body, b.cardSel = kPeach;
    b.raised = body, b.raisedHover = rgb(219, 213, 197), b.plot = rgb(22, 21, 19), b.field = rgb(240, 236, 225);
    b.border = rgb(126, 120, 107);
    b.text = rgb(44, 41, 36), b.textDim = rgb(94, 89, 80), b.textFaint = rgb(120, 114, 102), b.ink = rgb(22, 20, 18);
    b.onAccent = rgb(252, 248, 240);
    b.accent = rgb(186, 98, 54);
    b.warm = rgb(190, 96, 34), b.boost = rgb(52, 106, 164), b.open = rgb(62, 128, 66), b.closed = rgb(182, 60, 50);
    b.level = rgb(120, 114, 102);
    b.meterG = rgb(160, 204, 146), b.meterY = rgb(232, 204, 124), b.meterR = rgb(230, 110, 98);   // meters sit on dark screens
    b.well = rgb(222, 216, 200), b.select = kPeach, b.onSelect = rgb(40, 33, 27);
    b.gridA = 24, b.gridStrongA = 60;
    // mid-tones: readable both on the cream body and on the dark screens
    const ImU32 mod[] = {rgb(82, 124, 180), rgb(146, 104, 172), rgb(38, 140, 126), rgb(178, 130, 30),
                         rgb(194, 106, 58), rgb(196, 88, 104),  rgb(102, 142, 58)};
    const ImU32 band[] = {rgb(196, 78, 66),  rgb(194, 106, 58), rgb(172, 134, 20),  rgb(102, 142, 58),
                          rgb(38, 140, 126), rgb(82, 124, 180), rgb(138, 104, 178), rgb(184, 88, 150)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp = matteShape();
    sp.hi = 2.4f;
    build(b, sp);
    matteFinish(body);
    col::plotBorder = rgb(22, 21, 19);
    g_spec.knobGroove = rgb(204, 198, 182);
    col::onDanger = kWhite;
    g_spec.lightScreens = false;
    g_screenInks = screen;
    std::copy(mod, mod + kModuleColors, g_screenInks.module);   // module accents are captured by the views before a screen opens
    g_screenSwap = true;
}

void neon() {
    Base b{};
    b.light = false;
    b.grad = 0.07f;
    b.bg = rgb(12, 8, 26), b.frame = rgb(19, 13, 40), b.panel = rgb(26, 18, 54), b.head = rgb(40, 27, 80);
    b.bar = rgb(34, 23, 70), b.card = rgb(29, 20, 60), b.cardSel = rgb(46, 30, 92);
    b.raised = rgb(48, 33, 96), b.raisedHover = rgb(66, 46, 126), b.plot = rgb(7, 4, 17), b.field = rgb(12, 8, 27);
    b.border = rgb(74, 52, 138);
    b.text = rgb(234, 226, 255), b.textDim = rgb(168, 150, 216), b.textFaint = rgb(120, 104, 172), b.ink = rgb(255, 250, 255);
    b.onAccent = rgb(14, 6, 30);
    b.accent = rgb(0, 234, 255);
    b.warm = rgb(255, 150, 40), b.boost = rgb(64, 176, 255), b.open = rgb(60, 255, 160), b.closed = rgb(255, 64, 112);
    b.level = rgb(170, 150, 230);
    b.meterG = rgb(40, 240, 170), b.meterY = rgb(255, 224, 60), b.meterR = rgb(255, 60, 110);
    b.gridA = 16, b.gridStrongA = 38;
    const ImU32 mod[] = {rgb(48, 214, 255), rgb(184, 116, 255), rgb(0, 248, 190), rgb(255, 228, 64),
                         rgb(255, 140, 44), rgb(255, 64, 168),  rgb(150, 255, 84)};
    const ImU32 band[] = {rgb(255, 70, 110), rgb(255, 150, 44), rgb(255, 232, 64),  rgb(140, 255, 90),
                          rgb(0, 244, 210),  rgb(60, 170, 255), rgb(176, 110, 255), rgb(255, 80, 210)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp;
    sp.knob = KnobKind::Dots;
    sp.panel = PanelKind::Glass;
    sp.meter = MeterKind::Led;
    sp.toggle = ToggleKind::Led;
    sp.tracking = 1.2f;
    sp.valueAccent = true;
    sp.scanlines = true;
    sp.rounding = 1.2f;
    sp.shadow = 1.0f;
    sp.hi = 1.0f;
    sp.glow = 1.8f;
    sp.inset = 1.0f;
    sp.knobPointerW = 1.8f;
    build(b, sp);
    g_spec.knobFaceHi = rgb(22, 14, 46), g_spec.knobFaceHover = rgb(34, 22, 66), g_spec.knobFaceActive = rgb(44, 28, 84);
    g_spec.knobGroove = rgb(70, 50, 126);
    g_hiBase = rgb(214, 190, 255);   // violet-tinted hairlines
    col::grid = withAlpha(g_hiBase, b.gridA), col::gridStrong = withAlpha(g_hiBase, b.gridStrongA);
}

void highContrast() {
    Base b{};
    b.light = false;
    b.grad = 0.0f;
    b.bg = rgb(0, 0, 0), b.frame = rgb(0, 0, 0), b.panel = rgb(0, 0, 0), b.head = rgb(34, 34, 34);
    b.bar = rgb(0, 0, 0), b.card = rgb(0, 0, 0), b.cardSel = rgb(44, 44, 44);
    b.raised = rgb(30, 30, 30), b.raisedHover = rgb(70, 70, 70), b.plot = rgb(0, 0, 0), b.field = rgb(0, 0, 0);
    b.border = rgb(190, 190, 190);
    b.text = rgb(255, 255, 255), b.textDim = rgb(222, 222, 222), b.textFaint = rgb(178, 178, 178), b.ink = rgb(255, 255, 255);
    b.onAccent = rgb(0, 0, 0);
    b.accent = rgb(255, 228, 0);
    b.warm = rgb(255, 150, 30), b.boost = rgb(90, 190, 255), b.open = rgb(60, 240, 110), b.closed = rgb(255, 86, 86);
    b.level = rgb(200, 200, 200);
    b.meterG = rgb(50, 235, 110), b.meterY = rgb(255, 228, 0), b.meterR = rgb(255, 70, 70);
    b.gridA = 44, b.gridStrongA = 110;
    const ImU32 mod[] = {rgb(100, 176, 255), rgb(204, 164, 255), rgb(0, 232, 212), rgb(255, 224, 0),
                         rgb(255, 152, 44),  rgb(255, 118, 168), rgb(110, 242, 100)};
    const ImU32 band[] = {rgb(255, 110, 110), rgb(255, 164, 50),  rgb(255, 232, 60),  rgb(120, 240, 100),
                          rgb(0, 232, 212),   rgb(100, 176, 255), rgb(190, 150, 255), rgb(255, 128, 214)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp;
    sp.knob = KnobKind::Pointer;
    sp.panel = PanelKind::Flat;
    sp.meter = MeterKind::Smooth;
    sp.toggle = ToggleKind::Box;
    sp.selectFill = true;
    sp.rounding = 0.0f;
    sp.border = 2.0f;
    sp.line = 1.5f;
    sp.shadow = 0.0f;
    sp.hi = 3.0f;
    sp.glow = 0.0f;
    sp.inset = 0.0f;
    sp.knobArc = 4.4f;
    build(b, sp);
    col::plotBorder = rgb(150, 150, 150);
    col::borderDark = b.border;
    col::panelTitle = b.ink;
    col::closedSoft = rgb(255, 130, 130);
    g_spec.knobFaceHi = g_spec.knobFaceLo = rgb(20, 20, 20);
    g_spec.knobFaceHover = rgb(48, 48, 48), g_spec.knobFaceActive = rgb(70, 70, 70);
    g_spec.knobRimHi = g_spec.knobRimLo = rgb(235, 235, 235);
    g_spec.knobGroove = rgb(84, 84, 84), g_spec.knobGrooveEdge = rgb(0, 0, 0);
}

void daylight() {
    Base b{};
    b.light = true;
    b.grad = 0.025f;
    b.bg = rgb(226, 230, 236), b.frame = rgb(237, 240, 244), b.panel = rgb(248, 249, 251), b.head = rgb(232, 236, 241);
    b.bar = rgb(246, 247, 250), b.card = rgb(243, 245, 248), b.cardSel = rgb(255, 255, 255);
    b.raised = rgb(253, 253, 254), b.raisedHover = rgb(236, 241, 248), b.plot = rgb(255, 255, 255), b.field = rgb(255, 255, 255);
    b.border = rgb(196, 203, 214);
    b.text = rgb(26, 32, 42), b.textDim = rgb(84, 94, 110), b.textFaint = rgb(116, 126, 142), b.ink = rgb(10, 14, 22);
    b.onAccent = rgb(255, 255, 255);
    b.accent = rgb(0, 134, 122);
    b.warm = rgb(214, 106, 6), b.boost = rgb(22, 116, 214), b.open = rgb(24, 150, 74), b.closed = rgb(212, 48, 62);
    b.level = rgb(104, 116, 136);
    b.meterG = rgb(40, 180, 110), b.meterY = rgb(236, 180, 30), b.meterR = rgb(226, 62, 62);
    b.gridA = 20, b.gridStrongA = 52;
    const ImU32 mod[] = {rgb(38, 108, 228), rgb(122, 82, 218), rgb(0, 138, 126), rgb(182, 132, 0),
                         rgb(222, 104, 14), rgb(216, 46, 98),  rgb(44, 146, 56)};
    const ImU32 band[] = {rgb(220, 58, 58),  rgb(224, 116, 16), rgb(186, 146, 0),   rgb(60, 156, 50),
                          rgb(0, 144, 132),  rgb(36, 112, 226), rgb(122, 86, 222), rgb(206, 62, 160)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp;
    sp.knob = KnobKind::Soft;
    sp.panel = PanelKind::Card;
    sp.meter = MeterKind::Smooth;
    sp.toggle = ToggleKind::Switch;
    sp.labelCase = LabelCase::Title;
    sp.valueBox = false;
    sp.pill = true;
    sp.rounding = 1.7f;
    sp.shadow = 0.32f;
    sp.hi = 2.2f;
    sp.glow = 0.0f;
    sp.inset = 0.0f;
    build(b, sp);
    col::borderDark = 0;
    col::panelBorder = rgb(226, 230, 236);
    col::headHi = col::headLo = b.panel;
    g_spec.knobFaceHi = rgb(255, 255, 255), g_spec.knobFaceHover = rgb(250, 252, 255), g_spec.knobFaceActive = rgb(244, 247, 252);
    g_spec.knobFaceLo = rgb(232, 236, 242);
    g_spec.knobRimLo = rgb(206, 212, 222);
    g_spec.knobGroove = rgb(222, 226, 233);
}

void vintageRack() {
    Base b{};
    b.light = false;
    b.grad = 0.09f;
    b.bg = rgb(16, 16, 17), b.frame = rgb(34, 34, 36), b.panel = rgb(46, 46, 49), b.head = rgb(46, 46, 49);
    b.bar = rgb(52, 52, 55), b.card = rgb(44, 44, 47), b.cardSel = rgb(62, 60, 58);
    b.raised = rgb(66, 66, 70), b.raisedHover = rgb(84, 84, 89), b.plot = rgb(12, 14, 11), b.field = rgb(18, 18, 19);
    b.border = rgb(12, 12, 13);
    b.text = rgb(228, 222, 204), b.textDim = rgb(168, 163, 148), b.textFaint = rgb(122, 118, 107), b.ink = rgb(248, 244, 230);
    b.onAccent = rgb(20, 16, 10);
    b.accent = rgb(255, 176, 64);
    b.warm = rgb(255, 140, 50), b.boost = rgb(110, 196, 240), b.open = rgb(120, 226, 110), b.closed = rgb(244, 78, 66);
    b.level = rgb(170, 176, 150);
    b.meterG = rgb(110, 226, 96), b.meterY = rgb(250, 204, 60), b.meterR = rgb(246, 70, 56);
    b.gridA = 16, b.gridStrongA = 40;
    const ImU32 mod[] = {rgb(120, 180, 240), rgb(190, 160, 240), rgb(90, 214, 190), rgb(246, 206, 80),
                         rgb(255, 150, 60),  rgb(246, 104, 120), rgb(140, 220, 110)};
    const ImU32 band[] = {rgb(246, 96, 84),   rgb(255, 160, 60),  rgb(246, 216, 80),  rgb(140, 220, 110),
                          rgb(90, 214, 190),  rgb(110, 176, 246), rgb(176, 140, 246), rgb(240, 120, 196)};
    std::copy(mod, mod + kModuleColors, b.module);
    std::copy(band, band + kBandColors, b.band);
    StyleSpec sp;
    sp.knob = KnobKind::Metal;
    sp.panel = PanelKind::Plate;
    sp.meter = MeterKind::Blocks;
    sp.toggle = ToggleKind::Lever;
    sp.tracking = 1.0f;
    sp.valueAccent = true;
    sp.bezel = true;
    sp.rounding = 0.5f;
    sp.shadow = 1.0f;
    sp.hi = 1.0f;
    sp.glow = 1.2f;
    sp.inset = 1.0f;
    sp.knobPointerW = 2.4f;
    build(b, sp);
    col::panelTitle = rgb(214, 208, 190);
    col::well = rgb(10, 12, 9), col::wellBorder = rgb(0, 0, 0);
    // brushed aluminium knobs, black pointer
    g_spec.knobFaceHi = rgb(214, 216, 220), g_spec.knobFaceHover = rgb(228, 230, 234), g_spec.knobFaceActive = rgb(240, 242, 246);
    g_spec.knobFaceLo = rgb(112, 114, 120);
    g_spec.knobRimHi = rgb(196, 198, 204), g_spec.knobRimLo = rgb(46, 47, 50);
    g_spec.knobPointer = rgb(16, 16, 18);
}

struct StyleEntry {
    const char* name;
    const char* description;
    void (*apply)();
};
const StyleEntry kStyles[] = {
    {"Studio Dark", "The original look: dark graphite panels with teal accents.", studioDark},
    {"Graphite Pro", "Flat, square and neutral: ring knobs, thin meters, check boxes; calm and low-contrast.", graphitePro},
    {"Matte Charcoal", "Boutique hardware: a flat warm-charcoal body, hairlines, matte black knobs, one peach highlight.", matteCharcoal},
    {"Matte Cream", "Matte hardware on a warm cream body, with dark screens for the graphs and meters.", matteCream},
    {"Neon", "Synthwave: glass panels, glowing LED-ring knobs and CRT scanlines on deep violet.", neon},
    {"Daylight", "Clean and airy light theme: soft cards, dome knobs and slide switches.", daylight},
    {"Vintage Rack", "The default: dark faceplates with screws, knurled metal knobs, bat switches and LED ladders.", vintageRack},
    {"High Contrast", "Pure black, bright text, square shapes and thick lines for maximum legibility.", highContrast},
};
constexpr int kStyleCount = (int)(sizeof(kStyles) / sizeof(kStyles[0]));

// The palette must be valid before anything draws, even if applyTheme hasn't run yet.
const struct PaletteInit {
    PaletteInit() {
        studioDark();
        g_accent = col::accent;
    }
} g_paletteInit;
} // namespace

const StyleSpec& spec() { return g_spec; }
ImU32 hl(int alpha) { return withAlpha(g_hiBase, (int)((float)alpha * g_spec.hi + 0.5f)); }
ImU32 shade(int alpha) { return IM_COL32(0, 0, 0, std::clamp((int)((float)alpha * g_spec.shadow + 0.5f), 0, 255)); }
float uiRound(float px) { return px * g_spec.rounding; }

void beginScreenInk() {
    if (!g_screenSwap || g_inScreen) return;
    g_bodyInks = captureInks();
    applyInks(g_screenInks);
    g_inScreen = true;
}
void endScreenInk() {
    if (!g_inScreen) return;
    applyInks(g_bodyInks);
    g_inScreen = false;
}

ImU32 bandColor(int i, int alpha) { return withAlpha(g_band[i & 7], alpha); }

ImU32 moduleColor(int module, int alpha) {
    // Styles define 7 module colors (input, noise removal, gate, eq, comp, drive, output);
    // slot 1 belonged to the old learned-profile Denoise and now colours AI Denoise.
    static constexpr int kSlot[kNumModules] = {0, 2, 1, 3, 4, 5, 6};
    if (module < 0 || module >= kNumModules) return withAlpha(col::accent, alpha);
    return withAlpha(g_module[kSlot[module]], alpha);
}

int uiStyleCount() { return kStyleCount; }
const char* uiStyleName(int i) { return kStyles[i >= 0 && i < kStyleCount ? i : 0].name; }
const char* uiStyleDescription(int i) { return kStyles[i >= 0 && i < kStyleCount ? i : 0].description; }
int uiStyle() { return g_style; }
bool uiStyleIsLight() { return g_spec.light; }
void setUiStyle(int i) {
    g_style = (i >= 0 && i < kStyleCount) ? i : 0;
    kStyles[g_style].apply();
    g_accent = col::accent;   // the app re-selects the module accent every frame
    if (ImGui::GetCurrentContext()) applyTheme(g_lastScale);
}

void applyTheme(float s) {
    g_lastScale = s;
    endScreenInk();
    const float r = std::min(g_spec.rounding, 1.4f);   // stock ImGui frames and popups stay moderately round
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = {10, 10};
    st.FramePadding = {8, 5};
    st.ItemSpacing = {8, 6};
    st.ItemInnerSpacing = {6, 4};
    st.WindowRounding = 0;
    st.ChildRounding = 7 * r;
    st.FrameRounding = g_spec.pill ? 13 : 5 * r;
    st.PopupRounding = 7 * r;
    st.GrabRounding = 4 * r;
    st.GrabMinSize = 8;
    st.TabRounding = 4 * r;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 1;
    st.PopupBorderSize = g_spec.border;
    st.ScrollbarSize = 10;
    st.ScrollbarRounding = 5 * r;
    st.HoverDelayNormal = 0.45f;
    st.HoverDelayShort = 0.15f;
    st.ScaleAllSizes(s);

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = toVec4(col::text);
    c[ImGuiCol_TextDisabled] = toVec4(col::textDim);
    c[ImGuiCol_WindowBg] = toVec4(col::bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = toVec4(col::popup);
    c[ImGuiCol_Border] = toVec4(col::border);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = toVec4(col::field);
    c[ImGuiCol_FrameBgHovered] = toVec4(col::fieldHover);
    c[ImGuiCol_FrameBgActive] = toVec4(col::fieldActive);
    c[ImGuiCol_Button] = toVec4(col::panel2);
    c[ImGuiCol_ButtonHovered] = toVec4(col::panel3);
    c[ImGuiCol_ButtonActive] = toVec4(col::btnActive);
    c[ImGuiCol_Separator] = toVec4(col::border);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = toVec4(col::panel3);
    c[ImGuiCol_ScrollbarGrabHovered] = toVec4(col::scrollHover);
    c[ImGuiCol_ScrollbarGrabActive] = toVec4(col::scrollActive);
    c[ImGuiCol_PlotLines] = toVec4(col::accent);
    c[ImGuiCol_TitleBg] = toVec4(col::bg);
    c[ImGuiCol_TitleBgActive] = toVec4(col::bg);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, g_spec.light ? 0.35f : 0.55f);
    c[ImGuiCol_TableBorderLight] = toVec4(col::border);
    c[ImGuiCol_TableBorderStrong] = toVec4(col::border);
    c[ImGuiCol_TableHeaderBg] = toVec4(col::panel2);
    setAccent(g_accent);
}

bool loadFonts(float s) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    wchar_t winDir[MAX_PATH];
    GetWindowsDirectoryW(winDir, MAX_PATH);
    char dir[MAX_PATH * 2];
    WideCharToMultiByte(CP_UTF8, 0, winDir, -1, dir, sizeof(dir), nullptr, nullptr);
    const std::string fonts = std::string(dir) + "\\Fonts\\";
    auto exists = [](const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; };

    const std::string regular = fonts + "segoeui.ttf", semibold = fonts + "seguisb.ttf";
    if (!exists(regular)) {
        io.Fonts->AddFontDefault();
        g_tiny = g_small = g_smallBold = g_bold = g_title = g_big = io.Fonts->Fonts[0];
        return false;
    }
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    io.Fonts->AddFontFromFileTTF(regular.c_str(), 15.0f * s, &cfg);
    g_small = io.Fonts->AddFontFromFileTTF(regular.c_str(), 12.5f * s, &cfg);
    g_tiny = io.Fonts->AddFontFromFileTTF(regular.c_str(), 11.0f * s, &cfg);
    const std::string& boldPath = exists(semibold) ? semibold : regular;
    g_bold = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 15.0f * s, &cfg);
    g_smallBold = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 12.5f * s, &cfg);
    g_title = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 20.0f * s, &cfg);
    // Large readouts only ever show digits, signs and units.
    static const ImWchar bigRanges[] = {0x20, 0x7E, 0};
    g_big = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 26.0f * s, &cfg, bigRanges);
    return true;
}

} // namespace gib::ui
