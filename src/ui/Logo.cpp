#include "ui/Logo.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cmath>

namespace gib::ui {

void DrawLogoMark(ImDrawList* dl, ImVec2 a, float size, ImU32 top, ImU32 bottom, ImU32 scan) {
    const bool tiny = size < 28.0f;
    const int n = tiny ? kLogoLinesSmall : kLogoLines;
    const float cy = a.y + size * 0.5f;
    // the scanline: a hairline through the middle, broken where the waveform is
    const float th = std::max(1.0f, size * 0.03f);
    dl->AddRectFilled(ImVec2(a.x, cy - th * 0.5f), ImVec2(a.x + size * 0.07f, cy + th * 0.5f), scan);
    dl->AddRectFilled(ImVec2(a.x + size * 0.93f, cy - th * 0.5f), ImVec2(a.x + size, cy + th * 0.5f), scan);
    const float hw = std::max(0.75f, logoLineHalfW(tiny) * size);
    for (int i = 0; i < n; ++i) {
        const float x = a.x + logoLineX(i, n) * size, hh = logoLineHalfH(i, tiny) * size;
        const float y0 = cy - hh, y1 = cy + hh;
        // vertical gradient: top color at the peak, bottom color at the foot
        const float t0 = (y0 - (cy - size * 0.46f)) / (size * 0.92f), t1 = (y1 - (cy - size * 0.46f)) / (size * 0.92f);
        const ImU32 c0 = mixCol(top, bottom, std::clamp(t0, 0.0f, 1.0f)), c1 = mixCol(top, bottom, std::clamp(t1, 0.0f, 1.0f));
        dl->AddRectFilledMultiColor(ImVec2(x - hw, y0 + hw), ImVec2(x + hw, y1 - hw), c0, c0, c1, c1);
        dl->AddCircleFilled(ImVec2(x, y0 + hw), hw, c0, 12);   // round caps
        dl->AddCircleFilled(ImVec2(x, y1 - hw), hw, c1, 12);
    }
}

} // namespace gib::ui
