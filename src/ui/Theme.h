// GibAudio - pro-audio dark theme: palette, per-module accents, fonts.
#pragma once
#include <imgui.h>

namespace gib::ui {

namespace col {
constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
inline constexpr ImU32 bg = rgba(13, 15, 19);
inline constexpr ImU32 panel = rgba(24, 27, 34);
inline constexpr ImU32 panelHi = rgba(31, 35, 44);      // top of panel gradients
inline constexpr ImU32 panelLo = rgba(21, 24, 30);      // bottom of panel gradients
inline constexpr ImU32 panel2 = rgba(36, 41, 51);       // raised controls (buttons)
inline constexpr ImU32 panel3 = rgba(48, 54, 67);       // hovered controls
inline constexpr ImU32 plotBg = rgba(9, 11, 14);        // recessed displays
inline constexpr ImU32 border = rgba(52, 58, 71);
inline constexpr ImU32 borderDark = rgba(6, 7, 9);
inline constexpr ImU32 grid = rgba(255, 255, 255, 14);
inline constexpr ImU32 gridStrong = rgba(255, 255, 255, 34);
inline constexpr ImU32 text = rgba(224, 229, 238);
inline constexpr ImU32 textDim = rgba(138, 147, 163);
inline constexpr ImU32 textFaint = rgba(96, 104, 120);
inline constexpr ImU32 accent = rgba(56, 214, 196);     // brand teal
inline constexpr ImU32 warm = rgba(255, 160, 64);       // gain reduction
inline constexpr ImU32 boost = rgba(96, 190, 255);      // leveler boost
inline constexpr ImU32 open = rgba(88, 222, 128);
inline constexpr ImU32 closed = rgba(238, 82, 92);
inline constexpr ImU32 white = rgba(242, 245, 250);
} // namespace col

ImU32 withAlpha(ImU32 c, int alpha);
ImU32 mixCol(ImU32 a, ImU32 b, float t);        // t = 0 -> a, 1 -> b
ImU32 bandColor(int i, int alpha = 255);        // EQ / Color band palette
ImU32 moduleColor(int module, int alpha = 255); // accent per chain module (ModuleId)
ImVec4 toVec4(ImU32 c);

// The accent used by widgets that aren't given an explicit color. The app sets it
// to the selected module's color while that module's view is being built.
void setAccent(ImU32 c);
ImU32 accent(int alpha = 255);

void applyTheme(float dpiScale);
bool loadFonts(float dpiScale);   // Segoe UI from the system; falls back to the default font

ImFont* fontTiny();       // 11 px: knob scale ends, badges
ImFont* fontSmall();      // 12.5 px
ImFont* fontSmallBold();  // 12.5 px semibold: captions, knob labels
ImFont* fontBold();       // 15 px semibold
ImFont* fontTitle();      // 20 px semibold
ImFont* fontBig();        // 26 px semibold: large readouts

} // namespace gib::ui
