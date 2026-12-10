// gibAudio - images embedded in the exe (RCDATA PNGs) as ImGui textures.
#pragma once
#include <imgui.h>

namespace gib::ui {

// Resource ids (src/ui/res/app.rc): style previews are kResLookPreview + style index.
constexpr int kResLookPreview = 300;
// Header wordmark masks: kResWordmark + 2*i = "gib", +1 = "Audio", at kWordmarkHeights[i] px.
constexpr int kResWordmark = 400;
// App icon concepts (Settings > APP ICON), N = 1..count: ICON 10 + N in the .rc, with a 48 px
// thumbnail at RCDATA kResIconConcept + N. Choice 0 = the default icon (ICON 1).
constexpr int kResIconConcept = 500;
struct IconConcept { const char* name; const char* desc; };
constexpr int kDefaultIconConcept = 5;   // what ICON 1 (gibaudio.ico) is: scripts/make_icon.py FINAL
constexpr IconConcept kIconConcepts[] = {
    {"Amber on graphite", "amber gib on a dark rounded tile"},
    {"Ink on amber", "near-black gib on a solid amber tile"},
    {"Amber, no tile", "amber gib on its own with a thin dark edge, no tile"},
    {"Cream, amber dot", "cream gib on a dark rounded tile, only the i-dot in amber"},
    {"Ink on cream", "near-black gib on a warm cream tile"},
    {"Silver on graphite", "brushed-silver gib (subtle metal sheen) on a dark rounded tile"},
};
constexpr int kWordmarkHeights[] = {26, 33, 39, 46, 52, 65, 78};

// The PNG with this RCDATA id as a texture, or 0 if missing. Decoded once and cached
// until exit; `size` gets its pixel size.
ImTextureID resourceImage(int id, ImVec2* size = nullptr);

} // namespace gib::ui
