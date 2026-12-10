// gibAudio - experimental layouts (Settings > LAYOUT (PREVIEW), --layout N).
//
// The classic layout stays the default. Each layout here is a different arrangement of
// the same engine, parameters, presets and module views, built to be tried hands-on.
// The numbers are the concept numbers of docs/design/layouts/round1.
//
// `Layouts` is a friend of App: its functions are the layouts' code, kept out of App.cpp.
#pragma once
#include "ui/App.h"
#include "ui/Widgets.h"
#include <imgui_internal.h>
#include <map>
#include <string>

namespace gib::ui {

enum LayoutId : int {
    kLayoutClassic = 0,
    kLayoutRack = 1,
    kLayoutSimple = 2,
    kLayoutSidebar = 3,
    kLayoutPedalboard = 4,
    kLayoutMini = 5,
    kLayoutDashboard = 6,
    kLayoutConsole = 7,
    kLayoutPlayback2 = 8,
    kNumLayouts
};

struct Layouts {
    // ---- hooks called by App (App.cpp)
    static int valid(int layout);                                    // a layout that is built, else classic
    static bool built(int layout);
    static const char* name(int layout);
    static const char* description(int layout);
    static bool frame(App& a, float dt);                             // true: the layout drew the whole window
    static bool middle(App& a, const ImRect& area, float dt);        // true: the layout drew the area between top bar and status bar
    static bool wantSpectra(const App& a);                           // the layout shows the EQ spectra whatever module is selected
    static bool settingsUi(App& a, float width, float height);       // the card in Settings; true when changed
    static void load(App& a, const std::map<std::string, std::string>& kv);
    static std::string save(const App& a);

    // ---- the layouts
    static void pedalboard(App& a, const ImRect& area, float dt);    // Pedalboard.cpp
    static void sidebar(App& a, float dt);                           // Sidebar.cpp (whole window)
    static void mini(App& a, float dt);                              // Mini.cpp (whole window)
    static void rack(App& a, const ImRect& area, float dt);          // Rack.cpp
    static void simple(App& a, const ImRect& area, float dt);        // Simple.cpp (the macro mapping is documented there)
    static void classicMic(App& a, const ImRect& area);              // Simple.cpp: chain strip, module view, meters
    static void console(App& a, const ImRect& area, float dt);       // Console.cpp
    static void dashboard(App& a, const ImRect& area, float dt);     // Dashboard.cpp (both pages)
    static void rackLoad(const std::map<std::string, std::string>& kv);
    static std::string rackSave();
    static void playback2(App& a, const ImRect& area);               // PlaybackView.cpp (playback page v2)
    static ImRect pbResponsePlot(App& a, ImDrawList* dl, const ImRect& panel, const char* title);   // PlaybackView.cpp
    static void pbPresetButtons(App& a, const ImRect& r);            // PlaybackView.cpp
    static void miniEnter(App& a, int fromLayout);
    static void miniLoad(const std::map<std::string, std::string>& kv);
    static std::string miniSave();
    // small pieces (Sidebar.cpp)
    static void presetNameBox(App& a, int cat, float width);         // preset name that opens the browser popup
    static void openSavePreset(App& a, int cat);
    static void bypassButton(App& a, const ImRect& r);
    static void meterPair(App& a, const ImRect& r);                  // IN + OUT on one plate
    static void pedalLoad(const std::map<std::string, std::string>& kv);
    static std::string pedalSave();

    // ---- shared parts (LayoutParts.cpp)
    // Short live status of a module ("OPEN", "-3.2 dB", "bypassed"), as the chain strip shows it.
    static void moduleStatus(App& a, int module, char* buf, size_t size, ImU32* color);
    static bool moduleOn(App& a, int module);                        // switched on and the chain not bypassed
    // A module's live display in any rect: gate activity, EQ curve, compressor history... Drawing only
    // (no items), so it also works in a tooltip. `detail`: grid labels and legends (large rects).
    static void moduleScreen(App& a, int module, const ImRect& r, bool detail);
    // The 1-3 controls that matter most, for compact surfaces.
    struct KeyKnob {
        const char* id;
        const char* label;
        float* v;
        float vmin, vmax, def;
        Unit unit;
        Scale scale;
        const char* tip;
    };
    static int keyKnobs(App& a, int module, KeyKnob out[3]);
    // Rack.cpp: a value box that edits like a knob; IN | GATE | GR | OUT in one row.
    static bool valueField(const KeyKnob& k, float width, ImU32 color = 0);
    static void meterBridge(App& a, const ImRect& r);
};

} // namespace gib::ui
