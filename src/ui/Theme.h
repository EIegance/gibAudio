// gibAudio - theme: runtime palette, per-style shape choices, per-module accents, fonts.
#pragma once
#include <imgui.h>

namespace gib::ui {

// The palette. These are plain variables: setUiStyle() reassigns all of them, so
// never cache one in a static or a constant. Theme.cpp fills them in (style 0) before main().
namespace col {
constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
// ---- surfaces
inline ImU32 bg, panel;
inline ImU32 panelHi, panelLo;                // top / bottom of panel gradients
inline ImU32 panel2, panel3;                  // raised controls (buttons), hovered controls
inline ImU32 plotBg, plotBorder;              // recessed displays ("screens") and their outline
inline ImU32 well, wellBorder;                // small inset boxes that hold body-colored text (readouts, lists)
inline ImU32 select, onSelect;                // selected segment / engaged toggle fill and its text, in styles with spec().selectFill
inline ImU32 border;
inline ImU32 borderDark;                      // hairline under header strips
inline ImU32 grid, gridStrong;
// ---- text. `white` is the strongest foreground: near-white in dark styles, near-black in light ones.
inline ImU32 text, textDim, textFaint, white;
inline ImU32 onAccent;                        // text / marks on top of a full-strength accent or band color
// ---- semantic
inline ImU32 accent;                          // brand accent
inline ImU32 warm;                            // gain reduction
inline ImU32 boost;                           // leveler boost
inline ImU32 open, closed;                    // gate state; also "good" / "error"
inline ImU32 closedSoft;                      // "floor" lines and labels inside plots
inline ImU32 warmHi, warmLo;                  // reduction bars (gradient)
inline ImU32 boostHi, boostLo;                // boost bars (gradient)
inline ImU32 dangerHi, dangerLo, dangerRim;   // engaged BYPASS button
inline ImU32 onDanger;                        // its icon and label
// ---- plot inks
inline ImU32 level, levelLo;                  // live level fills (use with alpha) and their faded end
inline ImU32 mic;                             // detector level in the gate plot
inline ImU32 grip;                            // neutral drag handles
// ---- input fields, popups
inline ImU32 field, fieldHover, fieldActive;
inline ImU32 popup, modal;
inline ImU32 scrollHover, scrollActive;
// ---- sub-panels (Panel())
inline ImU32 headHi, headLo, panelBorder, panelTitle;
// ---- app chrome (App.cpp): module frame, top bar, status bar, chain cards
inline ImU32 frameHi, frameLo, frameHeadHi, frameHeadLo, frameBorder;
inline ImU32 barHi, barLo, barBorder;
inline ImU32 statusHi, statusLo;
inline ImU32 cardBorder;                      // status bar, side meter panels
inline ImU32 cardHi, cardHover, cardLo, cardSelHi, cardSelLo;
inline ImU32 iconDim;                         // arrows between chain cards
// ---- raised button faces: top (btnHi/Hover/Held) and bottom (btnLo...) of the gradient
inline ImU32 btnHi, btnHover, btnHeld, btnLo, btnLoHover, btnLoHeld, btnActive;
} // namespace col

// How each family of widgets is drawn. A style picks one of each: that, not the palette, is its visual language.
enum class KnobKind {
    Classic,   // graded cap with a lit rim, tick scale, value arc in a groove
    Cap,       // flat matte cap with a thin pointer line and a hairline arc
    Ring,      // no cap: a thick value ring with a notch
    Dots,      // ring of LED dots around a small cap
    Soft,      // light dome with a soft shadow and an indicator dot
    Pointer,   // outlined disc with a chicken-head pointer
    Metal,     // knurled metal knob with a skirt, drop shadow and a printed scale
};
enum class PanelKind {
    Bar,       // gradient body, header strip, accent tick
    Flat,      // flat body, flat header strip
    Outline,   // body-colored, hairline outline, inline caption
    Glass,     // translucent, lit top edge, accent rule under a spaced caption
    Card,      // borderless card on a soft shadow, inline caption
    Plate,     // embossed faceplate with screws
};
enum class MeterKind { Led, Smooth, Line, Blocks };   // fine LED segments, continuous, thin bar, chunky blocks
enum class ToggleKind { Led, Fill, Switch, Box, Lever };   // LED button, filled pill, slide switch, check box, bat switch
enum class LabelCase { Upper, Lower, Title };

// Shape and feel of the current style, read by the widgets.
struct StyleSpec {
    bool light = false;
    bool lightScreens = false;   // displays are light too (false in light styles that keep dark screens)
    KnobKind knob = KnobKind::Classic;
    PanelKind panel = PanelKind::Bar;
    MeterKind meter = MeterKind::Led;
    ToggleKind toggle = ToggleKind::Led;
    LabelCase labelCase = LabelCase::Upper;   // panel titles and knob captions (the strings are written in upper case)
    bool labelBold = true;       // captions in semibold
    bool labelAbove = false;     // knob caption above the knob instead of under it
    float tracking = 0.0f;       // extra letter spacing of panel titles (px, unscaled)
    bool valueAccent = false;    // knob readouts in the knob's color
    bool scanlines = false;      // CRT scanlines over large displays
    bool bezel = false;          // heavy frame around large displays
    float rounding = 1.0f;       // multiplier on corner radii
    float screenRound = 1.0f;    // extra multiplier for large displays
    float border = 1.0f;         // outline thickness (px, unscaled)
    float line = 1.0f;           // multiplier on plot trace / threshold line thickness
    float shadow = 1.0f;         // drop shadow strength (0 = none)
    float hi = 1.0f;             // strength of hairline highlights (rims, ticks, separators)
    float glow = 1.0f;           // strength of glows around curves, arcs and LEDs
    float inset = 1.0f;          // inner shadow of recessed displays (0 = flat)
    bool headerLine = false;     // accent-colored line under panel headers
    bool pill = false;           // pill-shaped buttons and selectors
    bool hairline = false;       // controls are outlined with col::border instead of a faint rim
    bool valueBox = true;        // knob readouts sit in a box (false: plain text)
    bool selectFill = false;     // selected / engaged controls are filled with col::select instead of tinted with the accent
    bool knobTicks = true;       // tick scale around knobs
    float knobPointerW = 2.2f;   // pointer line width (px, unscaled)
    // knobs
    float knobArc = 3.6f;        // value arc thickness (px, unscaled)
    bool knobArcGlow = false;    // always-on halo behind the value arc
    ImU32 knobRimHi = col::rgba(110, 119, 138), knobRimLo = col::rgba(20, 23, 29);
    ImU32 knobFaceHi = col::rgba(60, 66, 81), knobFaceHover = col::rgba(68, 75, 91), knobFaceActive = col::rgba(76, 84, 101);
    ImU32 knobFaceLo = col::rgba(30, 34, 42);
    ImU32 knobPointer = col::rgba(242, 245, 250);
    ImU32 knobGroove = col::rgba(44, 49, 60), knobGrooveEdge = col::rgba(5, 6, 8);
    // round power buttons
    ImU32 pwrHi = col::rgba(50, 56, 69), pwrHover = col::rgba(66, 73, 89), pwrLo = col::rgba(26, 29, 36);
    // level meters: green / yellow / red zones
    ImU32 meterG = col::rgba(74, 214, 142), meterGLo = col::rgba(40, 150, 110);
    ImU32 meterY = col::rgba(242, 204, 82), meterR = col::rgba(244, 84, 84);
    ImU32 hmeter[3][2] = {{col::rgba(88, 226, 156), col::rgba(44, 160, 116)},
                          {col::rgba(250, 214, 96), col::rgba(200, 160, 60)},
                          {col::rgba(250, 96, 96), col::rgba(200, 60, 60)}};   // horizontal meter: top, bottom per zone
};
const StyleSpec& spec();

ImU32 withAlpha(ImU32 c, int alpha);
ImU32 mixCol(ImU32 a, ImU32 b, float t);        // t = 0 -> a, 1 -> b
ImU32 hl(int alpha);                            // hairline highlight: white (dark styles) or ink (light styles) at this alpha
ImU32 shade(int alpha);                         // drop shadow: black at this alpha, scaled by the style
float uiRound(float px);                        // corner radius scaled by the style
// Some styles put dark screens on a light body. Between these two calls the text, grid and semantic
// colors (and hl(), bandColor(), moduleColor()) are the screen's. PlotFrame / PlotFrameBorder call them.
void beginScreenInk();
void endScreenInk();
ImU32 bandColor(int i, int alpha = 255);        // EQ / Color band palette
ImU32 moduleColor(int module, int alpha = 255); // accent per chain module (ModuleId)
ImVec4 toVec4(ImU32 c);

// The accent used by widgets that aren't given an explicit color. The app sets it
// to the selected module's color while that module's view is being built.
void setAccent(ImU32 c);
ImU32 accent(int alpha = 255);

void applyTheme(float dpiScale);

// UI styles (look & feel). Style 0 is the default. setUiStyle switches the palette
// and re-applies the ImGui style at the last dpi scale; call between frames.
int uiStyleCount();
const char* uiStyleName(int i);
const char* uiStyleDescription(int i);   // one short sentence for the settings list
int uiStyle();
bool uiStyleIsLight();                    // current style wants a light window title bar
constexpr int kDefaultUiStyle = 6;        // Vintage Rack
void setUiStyle(int i);                   // out-of-range -> 0
bool loadFonts(float dpiScale);   // Segoe UI from the system; falls back to the default font

ImFont* fontTiny();       // 11 px: knob scale ends, badges
ImFont* fontSmall();      // 12.5 px
ImFont* fontSmallBold();  // 12.5 px semibold: captions, knob labels
ImFont* fontBold();       // 15 px semibold
ImFont* fontTitle();      // 20 px semibold
ImFont* fontBig();        // 26 px semibold: large readouts
} // namespace gib::ui
