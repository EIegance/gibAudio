// GibAudio - the logo mark: an abstract waveform drawn as vertical scanlines, crossed
// by a faint horizontal scanline. One definition, used by the top bar (Logo.cpp), the
// window / tray icon (main.cpp) and docs/logo/final (scripts/make_logo.py mirrors it).
#pragma once
#include <imgui.h>

namespace gib::ui {

// Line heights (fraction of the mark's height), left to right: a speech-like burst.
constexpr int kLogoLines = 11;
constexpr float kLogoHeights[kLogoLines] = {0.16f, 0.34f, 0.56f, 0.82f, 1.00f, 0.70f, 0.90f, 0.62f, 0.40f, 0.24f, 0.12f};
// For tiny sizes (< 28 px): five of them, so each line still gets whole pixels.
constexpr int kLogoLinesSmall = 5;
constexpr int kLogoSmallPick[kLogoLinesSmall] = {1, 3, 4, 6, 8};

// Line i of n: center x and half height, in units of the mark's box (0..1).
inline float logoLineX(int i, int n) { return 0.10f + 0.80f * ((float)i + 0.5f) / (float)n; }
inline float logoLineHalfH(int i, bool tiny) {
    return 0.5f * 0.92f * kLogoHeights[tiny ? kLogoSmallPick[i] : i];
}
inline float logoLineHalfW(bool tiny) { return tiny ? 0.055f : 0.024f; }

// Draws the mark in the square box at `a` of side `size`: lines fade from `top` to
// `bottom` color, the scanline in `scan`.
void DrawLogoMark(ImDrawList* dl, ImVec2 a, float size, ImU32 top, ImU32 bottom, ImU32 scan);

} // namespace gib::ui
