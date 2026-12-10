// gibAudio - experimental layouts: which one is active, the list in Settings, and the
// hooks App calls. The layouts themselves are in their own files (Pedalboard.cpp, ...).
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cstdio>

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }

struct LayoutInfo {
    const char* name;
    const char* description;
    bool built;
};
// Indexed by LayoutId. Listed in Settings in this order.
const LayoutInfo kLayouts[kNumLayouts] = {
    {"Classic", "Top bar, chain strip, one module at a time.", true},
    {"Rack", "Every module as a rack unit in one column.", true},
    {"Simple", "Four macro knobs and voice tiles.", true},
    {"Sidebar", "Chain and presets in a left rail.", true},
    {"Pedalboard", "Modules as stompboxes; the open one on the bench.", true},
    {"Mini", "A small always-on-top strip or tile.", true},
    {"Dashboard", "Mic and playback side by side.", true},
    {"Console", "The chain as channel strips.", true},
    {"Playback v2", "Reorganised playback page (classic mic page).", true},
};

} // namespace

bool Layouts::built(int l) { return l >= 0 && l < kNumLayouts && kLayouts[l].built; }
int Layouts::valid(int l) { return built(l) ? l : (int)kLayoutClassic; }
const char* Layouts::name(int l) { return kLayouts[l >= 0 && l < kNumLayouts ? l : 0].name; }
const char* Layouts::description(int l) { return kLayouts[l >= 0 && l < kNumLayouts ? l : 0].description; }

bool Layouts::frame(App& a, float dt) {
    switch (a.layout_) {
    case kLayoutSidebar: sidebar(a, dt); return true;
    case kLayoutMini: mini(a, dt); return true;
    default: return false;
    }
}

bool Layouts::middle(App& a, const ImRect& area, float dt) {
    if (a.layout_ == kLayoutDashboard) {   // a home page over both the mic and the playback page
        dashboard(a, area, dt);
        return true;
    }
    if (a.page != 0) {   // the playback page is the same in these layouts, except in concept 8
        if (a.layout_ != kLayoutPlayback2) return false;
        playback2(a, area);
        return true;
    }
    switch (a.layout_) {
    case kLayoutPedalboard: pedalboard(a, area, dt); return true;
    case kLayoutRack: rack(a, area, dt); return true;
    case kLayoutSimple: simple(a, area, dt); return true;
    case kLayoutConsole: console(a, area, dt); return true;
    default: return false;
    }
}

bool Layouts::wantSpectra(const App& a) { return (a.layout_ == kLayoutPedalboard || a.layout_ == kLayoutRack || a.layout_ == kLayoutDashboard || a.layout_ == kLayoutConsole) && a.page == 0; }

bool Layouts::settingsUi(App& a, float width, float height) {
    const float s = S();
    bool changed = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    dl->AddRect(p0, ImVec2(p0.x + width, p0.y + height), col::border, 6.0f * s);
    ImGui::PushFont(fontSmallBold());
    dl->AddText(ImVec2(p0.x + 10.0f * s, p0.y + 9.0f * s), accent(), "LAYOUT (PREVIEW)");
    ImGui::PopFont();
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 10.0f * s, p0.y + 30.0f * s));
    // One row (the settings window is already tall): a list of the layouts that are built.
    auto title = [](int i, char* buf, size_t size) {
        if (i == 0) std::snprintf(buf, size, "%s", kLayouts[i].name);
        else std::snprintf(buf, size, "%d  %s", i, kLayouts[i].name);
    };
    char cur[48];
    bool closeSettings = false;
    title(a.layout_, cur, sizeof(cur));
    if (ComboBegin("##layout", cur, std::min(width - 20.0f * s, 260.0f * s))) {
        for (int i = 0; i < kNumLayouts; ++i) {
            if (!kLayouts[i].built) continue;
            char t[48];
            title(i, t, sizeof(t));
            if (ImGui::Selectable(t, a.layout_ == i) && a.layout_ != i) {
                if (i == kLayoutMini) {   // the window shrinks: remember where to return, close Settings
                    miniEnter(a, a.layout_);
                    closeSettings = true;
                }
                a.layout_ = i;
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kLayouts[i].description);
        }
        ImGui::EndCombo();
    }
    if (closeSettings) ImGui::CloseCurrentPopup();
    Tip("Layout concepts to try. They all drive the same engine, presets and settings; switch back any time.");
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::EndGroup();
    return changed;
}

void Layouts::load(App&, const std::map<std::string, std::string>& kv) {
    pedalLoad(kv);
    miniLoad(kv);
    rackLoad(kv);
}

std::string Layouts::save(const App&) { return pedalSave() + miniSave() + rackSave(); }

} // namespace gib::ui
