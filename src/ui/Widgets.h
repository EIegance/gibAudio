// gibAudio - custom widgets: knobs, icon buttons, toggles, meters, panels, plot helpers.
#pragma once
#include <imgui.h>
#include <imgui_internal.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace gib::ui {

enum class Scale { Linear, Log };

// What a value means: decides how it's shown ("-22.0 dB", "1.20 kHz", "50 %") and
// how typed text is understood ("1.2k", "1200 hz", "-3 db", "50%", "0.5 s", "4:1").
enum class Unit {
    Db,         // "-22.0 dB"
    DbSigned,   // "+3.0 dB" (gains)
    Ms,         // "5.0 ms" / "1.20 s"
    Hz,         // "120 Hz" / "1.20 kHz"
    Percent,    // stored 0..1, shown 0..100 %
    Ratio,      // "3.0:1"
    Q,          // "0.71"
    Bipolar,    // "+0.25" (unitless -1..1)
    Degrees,    // "30 deg"
};
void formatValue(char* buf, size_t size, float v, Unit unit);
// Parses user text; returns false if there's no number in it. Result is not clamped.
bool parseValue(const char* text, Unit unit, float* out);

struct KnobStyle {
    float diameter = 44.0f;      // unscaled px
    ImU32 color = 0;             // 0 = current accent
    const char* tip = nullptr;   // what the parameter does (tooltip)
    float width = 0.0f;          // unscaled cell width, 0 = auto
};
// Rotary knob with a tick scale, a caption and a value box under it.
//   drag up/down (Shift = fine) · mouse wheel · double-click = default
//   click the value (or right-click > Type value) to type one · right-click > Reset
// Returns true when the value changed this frame.
bool Knob(const char* id, const char* label, float* v, float vmin, float vmax, float def, Unit unit,
          Scale scale = Scale::Linear, const KnobStyle& style = {});
ImVec2 KnobSize(const KnobStyle& style = {});   // scaled px
// Screenshot aid (--ui-open knobedit): the next knob drawn with this caption opens its value box for typing.
void DebugEditKnob(const char* label);

// ---- icons (drawn with ImDrawList; no icon font needed)
enum class Icon { None, Power, Undo, Redo, Reset, Save, Prev, Next, Help, Learn, ChevronDown, Plus, Minus, Warning, Check, Bolt, Gear };
void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 color);
struct IconButtonStyle {
    float size = 0.0f;       // scaled px, 0 = frame height
    bool enabled = true;
    bool framed = true;      // raised button background
    bool lit = false;        // "on" state: icon + rim in `color`
    ImU32 color = 0;         // 0 = current accent
};
bool IconButton(const char* id, Icon icon, const char* tooltip, const IconButtonStyle& style = {});

// Round power button (module / band on-off). Returns true when toggled.
bool PowerButton(const char* id, int32_t* on, float size = 0.0f, ImU32 color = 0);
// Button with an LED that shows an on/off option. Returns true when toggled.
bool Toggle(const char* label, int32_t* on, const char* tip = nullptr, float width = 0.0f);
// Raised text button with an optional icon.
bool TextButton(const char* label, Icon icon = Icon::None, const char* tip = nullptr, float width = 0.0f, bool primary = false);
// Themed combo box (chevron instead of ImGui's arrow button). Pair with ImGui::EndCombo() when it returns true.
bool ComboBegin(const char* id, const char* preview, float width);
// Segmented selector (one joined control). Returns true when changed.
bool Segmented(const char* id, int* value, const char* const* labels, int count, float width = 0.0f);

// Vertical level meter (dB) with scale and peak readout. markerDb < -200 hides the marker.
void VMeter(const char* label, float db, float peakHoldDb, ImVec2 size, float markerDb = -999.0f, ImU32 markerColor = 0);
// Horizontal level meter with a dB scale under it.
void HMeter(float db, float peakHoldDb, ImVec2 size, bool scale = false);

// Small dim caps.
void Caption(const char* text);
// Wrapped tooltip for the last item (after the normal hover delay).
void Tip(const char* text, bool delay = true);

// ---- surfaces
void GradRect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom, float rounding = 0.0f, ImDrawFlags flags = 0);
// Titled sub-panel (header strip + body). Returns the content rect inside it.
ImRect Panel(ImDrawList* dl, const ImRect& r, const char* title, ImU32 accentColor = 0);
// Legend entries in a panel's header strip, right-aligned. Call once per entry, right to left;
// `x` starts at the panel's right edge and is moved left.
void PanelLegend(ImDrawList* dl, const ImRect& panel, float& x, ImU32 color, const char* text);
float PanelHeaderH();
// Recessed display background for plots and meters.
// Large frames are "screens" (displays, meters); small ones are "wells" that hold body-colored text.
// In styles with dark screens on a light body, text and plot colors drawn between the two calls on
// a screen use the screen's inks, so always pair them and draw a screen's text in between.
enum class PlotKind { Auto, Screen, Well };   // Auto: a screen from 60 px in both directions
void PlotFrame(ImDrawList* dl, const ImRect& r, PlotKind kind = PlotKind::Auto);
void PlotFrameBorder(ImDrawList* dl, const ImRect& r, PlotKind kind = PlotKind::Auto);   // call after the plot content

// App-level surfaces, drawn in the current style's panel language (gradient, hairline, glass, card, faceplate...).
enum class Chrome { TopBar, StatusBar, SidePanel, ModuleFrame, ChainCard };
struct ChromeState {
    ImU32 accent = 0;        // module color (ModuleFrame, ChainCard); 0 = current accent
    bool selected = false;   // ChainCard
    bool hovered = false;    // ChainCard
    bool on = true;          // ChainCard: module not bypassed
    float headerH = 0.0f;    // ModuleFrame: height of the header strip (scaled px)
};
void DrawChrome(ImDrawList* dl, const ImRect& r, Chrome kind, const ChromeState& st = {});
void DashedHLine(ImDrawList* dl, float x0, float x1, float y, ImU32 c, float th);
void DashedVLine(ImDrawList* dl, float x, float y0, float y1, ImU32 c, float th);

std::string formatFreq(float hz);
bool isDisabled();

// Log-frequency mapping for plots.
struct FreqAxis {
    float x0, x1, fmin = 20.0f, fmax = 20000.0f;
    float toX(float f) const;
    float toFreq(float x) const;
};
struct DbAxis {
    float y0, y1, dbMin, dbMax;   // y0 = top (dbMax)
    float toY(float db) const;
    float toDb(float y) const;
};
void drawFreqGrid(ImDrawList* dl, const FreqAxis& fx, float yTop, float yBottom, bool labels);

} // namespace gib::ui
