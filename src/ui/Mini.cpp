// gibAudio - layout concept 5: mini mode.
//
// The whole window becomes a small borderless always-on-top strip (840 x 52) or tile
// (300 x 196): IN/OUT meters with peak hold, gate lamp, gain reduction, preset step, MUTE
// and BYPASS. Every knob and graph is dropped. The window shell (main.cpp) asks
// App::miniShape() each frame and resizes/restores the real window.
//
// MUTE is session-only and lives in the UI: the engine gets the same parameters with the
// output gain at -200 dB (App::engineParams), so presets and saved settings never see it.
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

struct MiniState {
    int shape = 1;          // 1 strip, 2 tile
    int pin = 1;            // always on top while mini
    int back = kLayoutClassic;   // layout the expand button returns to
    bool drag = false;      // the shell should start a window move
} g;

enum class Glyph { Pin, Shape, Expand };

bool glyphButton(const char* id, Glyph glyph, ImVec2 pos, float size, bool lit, const char* tip) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pos);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hov = ImGui::IsItemHovered();
    const ImU32 c = lit ? col::warm : hov ? col::white : col::textDim;
    const ImVec2 m(std::floor(pos.x + size * 0.5f) + 0.5f, std::floor(pos.y + size * 0.5f) + 0.5f);
    const float r = size * 0.26f, t = 1.5f * s;
    if (hov) dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), hl(16), 4.0f * s);
    switch (glyph) {
    case Glyph::Pin:
        dl->AddCircleFilled(ImVec2(m.x + r * 0.45f, m.y - r * 0.45f), r * 0.75f, c, 12);
        dl->AddLine(ImVec2(m.x + r * 0.2f, m.y - r * 0.2f), ImVec2(m.x - r * 1.1f, m.y + r * 1.1f), c, t);
        break;
    case Glyph::Shape:   // strip <-> tile
        if (g.shape == 1) dl->AddRect(ImVec2(m.x - r * 0.8f, m.y - r), ImVec2(m.x + r * 0.8f, m.y + r), c, 1.5f * s, 0, t);
        else dl->AddRect(ImVec2(m.x - r * 1.3f, m.y - r * 0.45f), ImVec2(m.x + r * 1.3f, m.y + r * 0.45f), c, 1.5f * s, 0, t);
        break;
    case Glyph::Expand:
        for (int k = -1; k <= 1; k += 2) {
            const ImVec2 tip2(m.x + k * r, m.y - k * r);
            dl->AddLine(ImVec2(m.x + k * r * 0.2f, m.y - k * r * 0.2f), tip2, c, t);
            dl->AddLine(tip2, ImVec2(tip2.x - k * r * 0.8f, tip2.y), c, t);
            dl->AddLine(tip2, ImVec2(tip2.x, tip2.y + k * r * 0.8f), c, t);
        }
        break;
    }
    if (tip) Tip(tip, false);
    return clicked;
}

// A latching button: neutral when off, coloured when on.
bool latchButton(const char* id, const ImRect& r, const char* label, bool on, ImU32 hi, ImU32 lo, ImU32 rim, ImU32 text, const char* tip) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(r.Min);
    const bool clicked = ImGui::InvisibleButton(id, r.GetSize());
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.5f), shade(90), 4.0f * s);
    if (on) GradRect(dl, r.Min, r.Max, hi, lo, 4.0f * s);
    else GradRect(dl, r.Min, r.Max, held ? col::btnHeld : hov ? col::btnHover : col::btnHi, col::btnLo, 4.0f * s);
    dl->AddRect(r.Min, r.Max, on ? rim : hl(24), 4.0f * s);
    ImGui::PushFont(fontSmallBold());
    const ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(std::floor(r.GetCenter().x - ts.x * 0.5f), std::floor(r.GetCenter().y - ts.y * 0.5f)), on ? text : col::text, label);
    ImGui::PopFont();
    if (tip) Tip(tip, false);
    return clicked;
}

void dbText(ImDrawList* dl, ImVec2 rightTop, float db, bool hot) {
    char t[16];
    if (db < -99.0f) std::snprintf(t, sizeof(t), "-inf");
    else std::snprintf(t, sizeof(t), "%.1f", db);
    dl->AddText(ImVec2(rightTop.x - ImGui::CalcTextSize(t).x, rightTop.y), hot ? col::closed : col::text, t);
}
} // namespace

int App::miniShape() const { return layout_ == kLayoutMini ? g.shape : 0; }
bool App::miniPinned() const { return g.pin != 0; }
bool App::takeMiniDrag() {
    const bool d = g.drag;
    g.drag = false;
    return d;
}

void Layouts::miniEnter(App& a, int from) {
    (void)a;
    if (from != kLayoutMini) g.back = valid(from);
}

void Layouts::miniLoad(const std::map<std::string, std::string>& kv) {
    auto num = [&](const char* k, int def) {
        const auto it = kv.find(k);
        return it == kv.end() ? def : std::atoi(it->second.c_str());
    };
    g.shape = std::clamp(num("ui.mini.shape", 1), 1, 2);
    g.pin = num("ui.mini.pin", 1) != 0;
    g.back = valid(num("ui.mini.back", 0));
    if (g.back == kLayoutMini) g.back = kLayoutClassic;
}

std::string Layouts::miniSave() {
    char b[96];
    std::snprintf(b, sizeof(b), "ui.mini.shape = %d\nui.mini.pin = %d\nui.mini.back = %d\n", g.shape, g.pin, g.back);
    return b;
}

void Layouts::mini(App& a, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImRect win(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y));
    if (a.opt_.debugOpen == "mini-tile" && a.frameNo_ == 1) g.shape = 2;
    if (a.opt_.debugOpen == "mini-strip" && a.frameNo_ == 1) g.shape = 1;
    if (a.opt_.debugOpen == "mini-muted" && a.frameNo_ == 2) a.setMuted(true);
    if (a.opt_.debugOpen == "mini-tile-muted" && a.frameNo_ == 1) g.shape = 2;
    if (a.opt_.debugOpen == "mini-tile-muted" && a.frameNo_ == 2) a.setMuted(true);
    if (a.opt_.debugOpen == "mini-bypassed" && a.frameNo_ == 2) {
        a.p.bypassAll = 1;
        a.commit();
    }
    const bool tile = g.shape == 2;
    const bool muted = a.muted(), bypassed = a.p.bypassAll != 0;

    // ---- plate; the edge tells the state from across the room
    dl->PushClipRectFullScreen();
    GradRect(dl, win.Min, win.Max, col::panelHi, col::panelLo, 0.0f);
    const ImU32 edge = muted ? col::closed : bypassed ? col::warm : col::border;
    dl->AddRect(win.Min, win.Max, edge, 0.0f, 0, (muted || bypassed) ? 2.0f * s : 1.0f);
    if (muted || bypassed) dl->AddRect(ImVec2(win.Min.x + 2.0f * s, win.Min.y + 2.0f * s), ImVec2(win.Max.x - 2.0f * s, win.Max.y - 2.0f * s), withAlpha(edge, 70));
    dl->PopClipRect();

    // ---- the whole plate drags the window; double-click returns to the full window
    auto expand = [&] {
        a.layout_ = valid(g.back) == kLayoutMini ? (int)kLayoutClassic : valid(g.back);
        a.markDirty();
    };
    ImGui::SetCursorScreenPos(win.Min);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##drag", win.GetSize());
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) expand();
    else if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * s)) g.drag = true;

    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    const bool gateOn = a.p.gate.enabled != 0 && !bypassed;
    const bool open = (last.flags & 1) != 0;
    const char* state = muted ? "MUTED" : bypassed ? "BYPASSED" : !gateOn ? "GATE OFF" : open ? "GATE OPEN" : "GATE CLOSED";
    const ImU32 stateCol = muted || bypassed || !gateOn ? col::textFaint : open ? col::open : col::closed;
    const float gr = bypassed ? 0.0f : last.compGrDb;

    auto meters = [&](float x, float y, float w, float rowH, float barH) {   // IN and OUT rows
        ImGui::PushFont(fontTiny());
        const float lw = 26.0f * s, vw = 34.0f * s;
        for (int i = 0; i < 2; ++i) {
            const float cy = y + rowH * i + rowH * 0.5f;
            const float db = i ? a.outDb : a.inDb, hold = i ? a.outHold : a.inHold;
            dl->AddText(ImVec2(x, std::floor(cy - ImGui::GetFontSize() * 0.5f)), col::textDim, i ? "OUT" : "IN");
            ImGui::SetCursorScreenPos(ImVec2(x + lw, std::floor(cy - barH * 0.5f)));
            HMeter(db, hold, ImVec2(w - lw - vw, barH));
            ImGui::PushFont(fontSmall());
            dbText(dl, ImVec2(x + w, std::floor(cy - ImGui::GetFontSize() * 0.5f)), i == 1 && muted ? -120.0f : hold, i == 1 && hold > -0.5f);
            ImGui::PopFont();
        }
        ImGui::PopFont();
    };
    auto gateAndGr = [&](float x, float y, float w, float h, bool oneRow) {
        ImGui::PushFont(fontTiny());
        const float fh = ImGui::GetFontSize();
        const float ly = oneRow ? y + h * 0.5f : y + h * 0.27f;
        dl->AddCircleFilled(ImVec2(x + 5.0f * s, ly), 5.5f * s, withAlpha(stateCol, 50), 14);
        dl->AddCircleFilled(ImVec2(x + 5.0f * s, ly), 3.2f * s, stateCol, 12);
        dl->AddText(ImVec2(x + 15.0f * s, std::floor(ly - fh * 0.5f)), stateCol == col::textFaint ? col::textDim : stateCol, state);
        // gain reduction, filling from the right
        const float gy = oneRow ? ly : y + h * 0.75f;
        const float gx0 = oneRow ? x + w * 0.52f : x;
        const float vw = oneRow ? 30.0f * s : 0.0f;
        dl->AddText(ImVec2(gx0, std::floor(gy - fh * 0.5f)), col::textDim, "GR");
        const ImRect bar(ImVec2(gx0 + 18.0f * s, std::floor(gy - 3.5f * s)), ImVec2(x + w - vw, std::floor(gy + 3.5f * s)));
        PlotFrame(dl, bar, PlotKind::Well);
        const float f = std::clamp(-gr / 18.0f, 0.0f, 1.0f) * (bar.GetWidth() - 4.0f * s);
        if (f > 0.5f) dl->AddRectFilled(ImVec2(bar.Max.x - 2.0f * s - f, bar.Min.y + 2.0f * s), ImVec2(bar.Max.x - 2.0f * s, bar.Max.y - 2.0f * s), col::warm);
        PlotFrameBorder(dl, bar, PlotKind::Well);
        if (oneRow) {
            char t[16];
            std::snprintf(t, sizeof(t), "%.1f", gr);
            ImGui::PushFont(fontSmall());
            dl->AddText(ImVec2(x + w - ImGui::CalcTextSize(t).x, std::floor(gy - ImGui::GetFontSize() * 0.5f)), gr < -0.05f ? col::warm : col::textDim, t);
            ImGui::PopFont();
        }
        ImGui::PopFont();
    };
    auto preset = [&](float x, float y, float w, float h) {   // [<] name [>]
        const bool any = !a.presets_.list(kCatChain).empty();
        IconButtonStyle st;
        st.size = h;
        st.enabled = any;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        if (IconButton("##prev", Icon::Prev, "Previous chain preset", st)) a.stepPreset(kCatChain, -1);
        ImGui::SetCursorScreenPos(ImVec2(x + w - h, y));
        if (IconButton("##next", Icon::Next, "Next chain preset", st)) a.stepPreset(kCatChain, +1);
        const ImRect nr(ImVec2(x + h + 4.0f * s, y), ImVec2(x + w - h - 4.0f * s, y + h));
        PlotFrame(dl, nr);
        PlotFrameBorder(dl, nr);
        const char* name = a.sel_.name[kCatChain];
        ImGui::PushFont(fontSmall());
        dl->PushClipRect(ImVec2(nr.Min.x + 4.0f * s, nr.Min.y), ImVec2(nr.Max.x - 4.0f * s, nr.Max.y), true);
        const float ty = std::floor(nr.GetCenter().y - ImGui::GetFontSize() * 0.5f);
        float tx = nr.Min.x + 8.0f * s;
        dl->AddText(ImVec2(tx, ty), name[0] ? col::white : col::textDim, name[0] ? name : "No preset");
        if (name[0] && a.presetModified_[kCatChain]) dl->AddText(ImVec2(tx + ImGui::CalcTextSize(name).x + 5.0f * s, ty), col::textDim, "(edited)");
        dl->PopClipRect();
        ImGui::PopFont();
    };
    auto muteAndBypass = [&](const ImRect& mr, const ImRect& br) {
        if (latchButton("##mute", mr, muted ? "MUTED" : "MUTE", muted, col::dangerHi, col::dangerLo, col::dangerRim, col::onDanger,
                        muted ? "Muted: nothing leaves gibAudio. Click to unmute." : "Mute your mic at gibAudio's output (until you unmute or quit; not saved)."))
            a.setMuted(!muted);
        if (latchButton("##byp", br, "BYPASS", bypassed, mixCol(col::warm, col::white, 0.2f), col::warm, mixCol(col::warm, col::white, 0.4f), col::onAccent,
                        bypassed ? "Bypassed: your raw mic passes through. Click to process again." : "Bypass the whole chain to compare with your raw mic.")) {
            a.p.bypassAll = !a.p.bypassAll;
            a.commit();
        }
    };
    auto corner = [&](float xRight, float y, float size) {   // pin, shape, expand
        float x = xRight - size;
        if (glyphButton("##expand", Glyph::Expand, ImVec2(x, y), size, false, "Back to the full window (or double-click the plate).")) expand();
        x -= size + 2.0f * s;
        if (glyphButton("##shape", Glyph::Shape, ImVec2(x, y), size, false, tile ? "Switch to the strip (840 x 52)." : "Switch to the tile (300 x 196).")) {
            g.shape = tile ? 1 : 2;
            a.markDirty();
        }
        x -= size + 2.0f * s;
        if (glyphButton("##pin", Glyph::Pin, ImVec2(x, y), size, g.pin != 0, g.pin ? "Always on top: on." : "Always on top: off.")) {
            g.pin = !g.pin;
            a.markDirty();
        }
        return x;
    };

    if (!tile) {
        // ---------------------------------------------------------------- strip
        const float h = win.GetHeight(), cy = win.GetCenter().y;
        float x = win.Min.x + 8.0f * s;
        for (int i = 0; i < 3; ++i)   // grip
            for (int k = 0; k < 2; ++k) dl->AddCircleFilled(ImVec2(x + 2.0f * s + k * 5.0f * s, cy + (i - 1) * 5.0f * s), 1.2f * s, col::iconDim, 6);
        x += 14.0f * s;
        const float logoH = 30.0f * s;
        x += a.logo(ImVec2(x, std::floor(cy - logoH * 0.5f)), logoH) + 12.0f * s;
        const float right = corner(win.Max.x - 8.0f * s, std::floor(cy - 11.0f * s), 22.0f * s) - 8.0f * s;
        const float btnW = 74.0f * s, btnH = 28.0f * s;
        const ImRect br(ImVec2(right - btnW, std::floor(cy - btnH * 0.5f)), ImVec2(right, std::floor(cy + btnH * 0.5f)));
        const ImRect mr(ImVec2(br.Min.x - 6.0f * s - btnW, br.Min.y), ImVec2(br.Min.x - 6.0f * s, br.Max.y));
        muteAndBypass(mr, br);
        const float presetW = 190.0f * s, gateW = 96.0f * s;
        const float px = mr.Min.x - 12.0f * s - presetW;
        preset(px, std::floor(cy - 13.0f * s), presetW, 26.0f * s);
        const float gx = px - 12.0f * s - gateW;
        gateAndGr(gx, win.Min.y + 6.0f * s, gateW, h - 12.0f * s, false);
        meters(x, win.Min.y + 7.0f * s, gx - 12.0f * s - x, (h - 14.0f * s) * 0.5f, 8.0f * s);
    } else {
        // ---------------------------------------------------------------- tile
        const float pad = 12.0f * s;
        const float x = win.Min.x + pad, w = win.GetWidth() - 2 * pad;
        float y = win.Min.y + 4.0f * s;
        const float headH = 32.0f * s;
        a.logo(ImVec2(x, y + 1.0f * s), headH - 2.0f * s);
        corner(win.Max.x - 8.0f * s, y + 5.0f * s, 22.0f * s);
        y += headH;
        dl->AddLine(ImVec2(win.Min.x + 1, y), ImVec2(win.Max.x - 1, y), col::borderDark);
        y += 6.0f * s;
        meters(x, y, w, 19.0f * s, 10.0f * s);
        y += 38.0f * s + 2.0f * s;
        gateAndGr(x, y, w, 20.0f * s, true);
        y += 20.0f * s + 4.0f * s;
        preset(x, y, w, 26.0f * s);
        y += 26.0f * s + 8.0f * s;
        const float bw = std::floor((w - 6.0f * s) * 0.5f);
        const float bh = std::max(26.0f * s, win.Max.y - 10.0f * s - y);
        muteAndBypass(ImRect(ImVec2(x, y), ImVec2(x + bw, y + bh)), ImRect(ImVec2(x + bw + 6.0f * s, y), ImVec2(x + w, y + bh)));
    }
}

} // namespace gib::ui
