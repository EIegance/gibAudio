// gibAudio - layout concept 1: rack.
//
// Every module is a rack unit in one scrolling column, in chain order. Collapsed, a unit is
// 1U: power, name, status, its key values as fields and a live thumbnail. Open, the unit holds
// the module's complete view (every knob, the full-size graph), so several modules can be open
// at once and the column scrolls. A 1U meter bridge (IN, gate, GR, OUT) is pinned on top.
//
// Also here: the value field and the meter bridge, which other layouts reuse.
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

struct RackState {
    unsigned open = 0;       // bit per module
    bool loaded = false;
    bool wheelTaken = false; // a field used the wheel this frame
    int scrollTo = -1;       // unit to bring into view (just opened)
} g;

void screw(ImDrawList* dl, ImVec2 c, float r) {
    dl->AddCircleFilled(ImVec2(c.x, c.y + 0.7f), r + 0.8f, IM_COL32(0, 0, 0, 120), 12);
    dl->AddCircleFilled(c, r, IM_COL32(150, 154, 162, 255), 12);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.2f, c.y - r * 0.25f), r * 0.55f, IM_COL32(205, 208, 214, 255), 10);
    dl->AddLine(ImVec2(c.x - r * 0.6f, c.y + r * 0.35f), ImVec2(c.x + r * 0.6f, c.y - r * 0.35f), IM_COL32(60, 62, 68, 220), 1.0f);
}

// Faceplate with rack ears. Returns the rect between the ears.
ImRect faceplate(ImDrawList* dl, const ImRect& r, ImU32 edge) {
    const float s = S();
    const float ear = std::floor(22.0f * s);
    GradRect(dl, r.Min, r.Max, col::panelHi, col::panelLo, 3.0f * s);
    dl->AddRectFilled(r.Min, ImVec2(r.Min.x + ear, r.Max.y), shade(70), 3.0f * s, ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(r.Max.x - ear, r.Min.y), r.Max, shade(70), 3.0f * s, ImDrawFlags_RoundCornersRight);
    dl->AddRect(r.Min, r.Max, col::border, 3.0f * s);
    if (edge) dl->AddRectFilled(ImVec2(r.Min.x + ear, r.Min.y + 1.0f), ImVec2(r.Min.x + ear + 3.0f * s, r.Max.y - 1.0f), edge);
    const float inset = std::min(12.0f * s, r.GetHeight() * 0.5f);
    for (int k = 0; k < 4; ++k) {
        if (r.GetHeight() < 30.0f * s && k >= 2) break;   // 1U: one screw per ear
        const float x = (k & 1) ? r.Max.x - ear * 0.5f : r.Min.x + ear * 0.5f;
        const float y = r.GetHeight() < 30.0f * s ? r.GetCenter().y : k < 2 ? r.Min.y + inset : r.Max.y - inset;
        screw(dl, ImVec2(x, y), 3.6f * s);
    }
    return ImRect(ImVec2(r.Min.x + ear, r.Min.y), ImVec2(r.Max.x - ear, r.Max.y));
}
} // namespace

// A value box that edits like a knob: drag up/down (Shift = fine), wheel, double-click = default.
bool Layouts::valueField(const KeyKnob& k, float width, ImU32 color) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(k.id, ImVec2(width, h));
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const bool log = k.scale == Scale::Log && k.vmin > 0.0f;
    auto toT = [&](float v) { return log ? std::log(v / k.vmin) / std::log(k.vmax / k.vmin) : (v - k.vmin) / (k.vmax - k.vmin); };
    auto fromT = [&](float t) { return log ? k.vmin * std::pow(k.vmax / k.vmin, t) : k.vmin + (k.vmax - k.vmin) * t; };
    float t = std::clamp(toT(std::clamp(*k.v, k.vmin, k.vmax)), 0.0f, 1.0f);
    const float before = *k.v;
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) *k.v = k.def;
    else if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) && io.MouseDelta.y != 0.0f)
        *k.v = fromT(std::clamp(t - io.MouseDelta.y * (io.KeyShift ? 0.0006f : 0.004f), 0.0f, 1.0f));
    else if (hov && io.MouseWheel != 0.0f) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        g.wheelTaken = true;
        *k.v = fromT(std::clamp(t + io.MouseWheel * (io.KeyShift ? 0.002f : 0.02f), 0.0f, 1.0f));
    }
    if (act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    t = std::clamp(toT(std::clamp(*k.v, k.vmin, k.vmax)), 0.0f, 1.0f);
    const ImRect r(p0, ImVec2(p0.x + width, p0.y + h));
    PlotFrame(dl, r, PlotKind::Well);
    const ImU32 c = color ? color : accent();
    dl->AddRectFilled(ImVec2(r.Min.x + 2.0f * s, r.Max.y - 4.0f * s), ImVec2(r.Min.x + 2.0f * s + (width - 4.0f * s) * t, r.Max.y - 2.0f * s), withAlpha(c, act || hov ? 255 : 170));
    PlotFrameBorder(dl, r, PlotKind::Well);
    if (hov || act) dl->AddRect(r.Min, r.Max, withAlpha(c, 200), 3.0f * s);
    char buf[32];
    formatValue(buf, sizeof(buf), *k.v, k.unit);
    const ImVec2 ts = ImGui::CalcTextSize(buf);
    dl->AddText(ImVec2(std::floor(r.GetCenter().x - ts.x * 0.5f), std::floor(r.GetCenter().y - ts.y * 0.5f - 1.0f * s)), col::text, buf);
    if (hov && !act && k.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s\n%s\n\nDrag up/down or use the wheel (Shift = fine). Double-click: default.", k.label, k.tip);
    return *k.v != before;
}

// IN | GATE | GR | OUT in one row.
void Layouts::meterBridge(App& a, const ImRect& r) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    const bool bypassed = a.p.bypassAll != 0;
    const float cy = r.GetCenter().y;
    ImGui::PushFont(fontSmallBold());
    const float fh = ImGui::GetFontSize();
    const float midW = std::floor(std::min(300.0f * s, r.GetWidth() * 0.3f));
    const float barW = std::floor((r.GetWidth() - midW - 24.0f * s) * 0.5f);
    auto level = [&](float x, const char* label, float db, float hold) {
        dl->AddText(ImVec2(x, std::floor(cy - fh * 0.5f)), col::textDim, label);
        const float lw = 32.0f * s, vw = 50.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(x + lw, std::floor(cy - 6.0f * s)));
        HMeter(db, hold, ImVec2(barW - lw - vw - 6.0f * s, 12.0f * s));
        const ImRect vr(ImVec2(x + barW - vw, std::floor(cy - 10.0f * s)), ImVec2(x + barW, std::floor(cy + 10.0f * s)));
        PlotFrame(dl, vr, PlotKind::Well);
        PlotFrameBorder(dl, vr, PlotKind::Well);
        char t[16];
        if (hold < -99.0f) std::snprintf(t, sizeof(t), "-inf");
        else std::snprintf(t, sizeof(t), "%.1f", hold);
        dl->AddText(ImVec2(std::floor(vr.GetCenter().x - ImGui::CalcTextSize(t).x * 0.5f), std::floor(cy - fh * 0.5f)), hold > -0.5f ? col::closed : col::text, t);
    };
    level(r.Min.x, "IN", a.inDb, a.inHold);
    level(r.Max.x - barW, "OUT", a.outDb, a.outHold);
    // middle: gate lamp, gain reduction
    float x = r.Min.x + barW + 12.0f * s;
    const bool gateOn = a.p.gate.enabled != 0 && !bypassed;
    const bool open = (last.flags & 1) != 0;
    const char* gt = bypassed ? "BYPASS" : !gateOn ? "OFF" : open ? "OPEN" : "CLOSED";
    const ImU32 gc = bypassed ? col::warm : !gateOn ? col::textFaint : open ? col::open : col::closed;
    dl->AddText(ImVec2(x, std::floor(cy - fh * 0.5f)), col::textDim, "GATE");
    x += ImGui::CalcTextSize("GATE").x + 8.0f * s;
    const float gw = ImGui::CalcTextSize("CLOSED").x + 14.0f * s;
    const ImRect gr(ImVec2(x, std::floor(cy - 10.0f * s)), ImVec2(x + gw, std::floor(cy + 10.0f * s)));
    dl->AddRectFilled(gr.Min, gr.Max, withAlpha(gc, 40), 3.0f * s);
    dl->AddRect(gr.Min, gr.Max, withAlpha(gc, 220), 3.0f * s);
    dl->AddText(ImVec2(std::floor(gr.GetCenter().x - ImGui::CalcTextSize(gt).x * 0.5f), std::floor(cy - fh * 0.5f)), gc == col::textFaint ? col::textDim : gc, gt);
    x += gw + 14.0f * s;
    dl->AddText(ImVec2(x, std::floor(cy - fh * 0.5f)), col::textDim, "GR");
    x += ImGui::CalcTextSize("GR").x + 8.0f * s;
    const float red = bypassed ? 0.0f : last.compGrDb;
    const float vw = 44.0f * s;
    const ImRect bar(ImVec2(x, std::floor(cy - 5.0f * s)), ImVec2(r.Min.x + barW + midW + 12.0f * s - vw - 6.0f * s, std::floor(cy + 5.0f * s)));
    if (bar.GetWidth() > 20.0f * s) {
        PlotFrame(dl, bar, PlotKind::Well);
        const float f = std::clamp(-red / 18.0f, 0.0f, 1.0f) * (bar.GetWidth() - 4.0f * s);
        if (f > 0.5f) dl->AddRectFilled(ImVec2(bar.Max.x - 2.0f * s - f, bar.Min.y + 2.0f * s), ImVec2(bar.Max.x - 2.0f * s, bar.Max.y - 2.0f * s), col::warm);
        PlotFrameBorder(dl, bar, PlotKind::Well);
        char t[16];
        std::snprintf(t, sizeof(t), "%.1f", red);
        dl->AddText(ImVec2(bar.Max.x + 6.0f * s, std::floor(cy - fh * 0.5f)), red < -0.05f ? col::warm : col::textDim, t);
    }
    ImGui::PopFont();
}

void Layouts::rackLoad(const std::map<std::string, std::string>& kv) {
    if (auto it = kv.find("ui.rack.open"); it != kv.end()) {
        g.open = (unsigned)std::strtoul(it->second.c_str(), nullptr, 10);
        g.loaded = true;
    }
}

std::string Layouts::rackSave() {
    char b[48];
    std::snprintf(b, sizeof(b), "ui.rack.open = %u\n", g.open);
    return g.loaded ? b : "";
}

void Layouts::rack(App& a, const ImRect& area, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(6.0f * s);
    if (!g.loaded) {   // first time: the selected module open, the rest 1U
        g.open = 1u << std::clamp(a.module, 0, kNumModules - 1);
        g.loaded = true;
    }
    if (a.opt_.debugOpen == "rack-closed" && a.frameNo_ == 1) g.open = 0;
    if (a.opt_.debugOpen == "rack-two" && a.frameNo_ == 1) g.open = (1u << kModGate) | (1u << kModComp);
    g.wheelTaken = false;

    // ---- meter bridge (pinned)
    const float bridgeH = std::floor(40.0f * s);
    const ImRect bridge(area.Min, ImVec2(area.Max.x, area.Min.y + bridgeH));
    {
        ImGui::PushID("bridge");
        const ImRect in = faceplate(dl, bridge, 0);
        const float btnW = std::floor(112.0f * s);
        meterBridge(a, ImRect(ImVec2(in.Min.x + 14.0f * s, in.Min.y), ImVec2(in.Max.x - btnW - 22.0f * s, in.Max.y)));
        ImGui::SetCursorScreenPos(ImVec2(in.Max.x - btnW - 8.0f * s, std::floor(bridge.GetCenter().y - ImGui::GetFrameHeight() * 0.5f)));
        const bool anyOpen = g.open != 0;
        if (TextButton(anyOpen ? "Collapse all" : "Open all", Icon::ChevronDown, anyOpen ? "Fold every unit to 1U." : "Open every unit.", btnW)) {
            g.open = anyOpen ? 0u : (1u << kNumModules) - 1u;
            a.markDirty();
        }
        ImGui::PopID();
    }

    // ---- the units
    const ImRect col(ImVec2(area.Min.x, bridge.Max.y + gap), area.Max);
    const float unitH = std::floor(54.0f * s);
    const float viewH = std::floor(std::clamp(col.GetHeight() - unitH - gap, 470.0f * s, 580.0f * s));
    ImGui::SetCursorScreenPos(col.Min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##rack", col.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const float w = ImGui::GetContentRegionAvail().x - (ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize + 3.0f * s : 0.0f);
    const float x0 = ImGui::GetCursorScreenPos().x;
    float y = ImGui::GetCursorScreenPos().y;
    bool overView = false;
    const int keepModule = a.module;
    for (int m = 0; m < kNumModules; ++m) {
        const bool open = (g.open >> m) & 1u;
        const ImU32 mc = moduleColor(m);
        const bool on = moduleOn(a, m);
        ImGui::PushID(m);
        if (g.scrollTo == m && open) {   // opened last frame: its top to the top of the column
            ImGui::SetScrollY(std::max(0.0f, y - ImGui::GetWindowPos().y + ImGui::GetScrollY()));
            g.scrollTo = -1;
        }
        if (!open) {
            // ------------------------------------------------------------ 1U
            const ImRect r(ImVec2(x0, y), ImVec2(x0 + w, y + unitH));
            const ImRect in = faceplate(cdl, r, on ? mc : withAlpha(mc, 70));
            ImGui::SetCursorScreenPos(in.Min);
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##unit", in.GetSize())) {
                g.open |= 1u << m;
                g.scrollTo = m;
                a.module = m;
                a.markDirty();
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) cdl->AddRectFilled(in.Min, in.Max, hl(8));
            if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s\nClick to open this unit.", moduleSummary(m));
            float x = in.Min.x + 14.0f * s;
            const float cy = std::floor(r.GetCenter().y);
            DrawIcon(cdl, Icon::Next, ImVec2(x + 4.0f * s, cy + 0.5f), 11.0f * s, hov ? col::white : col::textDim);
            x += 18.0f * s;
            const float ps = std::floor(24.0f * s);
            if (int32_t* power = modulePower(a.p, m)) {
                ImGui::SetCursorScreenPos(ImVec2(x, cy - ps * 0.5f));
                if (PowerButton("pwr", power, ps, mc)) a.commit();
            } else {
                cdl->AddCircleFilled(ImVec2(x + ps * 0.5f, (float)cy), 8.0f * s, withAlpha(mc, 40), 20);
                cdl->AddCircleFilled(ImVec2(x + ps * 0.5f, (float)cy), 4.0f * s, mc, 16);
            }
            x += ps + 10.0f * s;
            ImGui::PushFont(fontBold());
            cdl->AddText(ImVec2(x, cy - ImGui::GetFontSize() - 1.0f * s), on ? mc : col::textDim, moduleName(m));
            ImGui::PopFont();
            char info[64];
            ImU32 ic;
            moduleStatus(a, m, info, sizeof(info), &ic);
            ImGui::PushFont(fontSmall());
            cdl->AddText(ImVec2(x, cy + 2.0f * s), ic, info);
            ImGui::PopFont();
            x = in.Min.x + std::floor(190.0f * s);
            // key values
            const float thumbW = std::floor(std::min(240.0f * s, in.GetWidth() * 0.22f));
            KeyKnob kn[3];
            const int nk = keyKnobs(a, m, kn);
            bool ch = false;
            setAccent(mc);
            for (int k = 0; k < nk; ++k) {
                ImGui::PushFont(fontTiny());
                const float lw = ImGui::CalcTextSize(kn[k].label).x;
                const float fw = std::floor(84.0f * s);
                if (x + lw + 8.0f * s + fw > in.Max.x - thumbW - 24.0f * s) {
                    ImGui::PopFont();
                    break;
                }
                cdl->AddText(ImVec2(x, cy - ImGui::GetFontSize() * 0.5f), col::textDim, kn[k].label);
                ImGui::PopFont();
                x += lw + 8.0f * s;
                ImGui::SetCursorScreenPos(ImVec2(x, cy - ImGui::GetFrameHeight() * 0.5f));
                ch |= valueField(kn[k], fw, mc);
                x += fw + 18.0f * s;
            }
            if (ch) a.commit();
            setAccent(col::accent);
            // live thumbnail
            const ImRect th(ImVec2(in.Max.x - thumbW - 12.0f * s, r.Min.y + 7.0f * s), ImVec2(in.Max.x - 12.0f * s, r.Max.y - 7.0f * s));
            moduleScreen(a, m, th, false);
            y += unitH + gap;
        } else {
            // ------------------------------------------------------------ open: the module's whole view
            const ImRect r(ImVec2(x0, y), ImVec2(x0 + w, y + viewH));
            const ImRect in = faceplate(cdl, r, on ? mc : withAlpha(mc, 70));
            const float tabW = std::floor(26.0f * s);
            const ImRect tab(ImVec2(in.Min.x + 3.0f * s, in.Min.y), ImVec2(in.Min.x + 3.0f * s + tabW, in.Max.y));
            ImGui::SetCursorScreenPos(tab.Min);
            if (ImGui::InvisibleButton("##fold", tab.GetSize())) {
                g.open &= ~(1u << m);
                a.markDirty();
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) cdl->AddRectFilled(tab.Min, tab.Max, hl(14));
            if (hov) ImGui::SetTooltip("Fold %s to 1U.", moduleTitle(m));
            DrawIcon(cdl, Icon::ChevronDown, ImVec2(std::floor(tab.GetCenter().x) + 0.5f, tab.Min.y + 22.0f * s), 12.0f * s, hov ? col::white : col::textDim);
            const ImRect view(ImVec2(tab.Max.x + 2.0f * s, r.Min.y + 4.0f * s), ImVec2(in.Max.x - 6.0f * s, r.Max.y - 4.0f * s));
            a.module = m;
            a.modulePanel(view);
            overView |= ImGui::IsMouseHoveringRect(view.Min, view.Max);
            y += viewH + gap;
        }
        ImGui::PopID();
    }
    a.module = keepModule;
    ImGui::SetCursorScreenPos(ImVec2(x0, y - gap));
    ImGui::Dummy(ImVec2(1, 1));
    // The wheel belongs to knobs and graphs inside an open view; anywhere else it scrolls the rack.
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.MouseWheel != 0.0f && !overView && !g.wheelTaken && !ImGui::IsAnyItemActive())
        ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() - io.MouseWheel * 70.0f * s, 0.0f, ImGui::GetScrollMaxY()));
    ImGui::EndChild();
    (void)dl;
}

} // namespace gib::ui
