// GibAudio - images embedded in the exe (RCDATA PNGs) as ImGui textures.
#pragma once
#include <imgui.h>

namespace gib::ui {

// Resource ids (src/ui/res/app.rc): style previews are kResLookPreview + style index.
constexpr int kResLookPreview = 300;

// The PNG with this RCDATA id as a texture, or 0 if missing. Decoded once and cached
// until exit; `size` gets its pixel size.
ImTextureID resourceImage(int id, ImVec2* size = nullptr);

} // namespace gib::ui
