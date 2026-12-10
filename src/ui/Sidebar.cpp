// gibAudio - layout concept 3: sidebar navigation.
//
// The top bar and the chain strip fold into a left rail: logo, chain preset with undo/redo,
// the modules as a vertical signal chain, then PLAYBACK, then Settings/Help. IN and OUT
// meters pair up on the right; the device bar with BYPASS sits under the module view, which
// gets the height the top bar and chain strip used to take.
//
// Also here: small pieces other layouts reuse (compact preset box, bypass button, meter pair).
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

void sectionHeader(ImDrawList* dl, const ImRect& r, const char* title, ImU32 led, const char* state) {
    const float s = S();
    dl->AddRectFilled(r.Min, r.Max, withAlpha(col::panelLo, 150));
    dl->AddLine(ImVec2(r.Min.x, r.Max.y - 0.5f), ImVec2(r.Max.x, r.Max.y - 0.5f), col::borderDark);
    ImGui::PushFont(fontSmallBold());
    const float ty = std::floor(r.GetCenter().y - ImGui::GetFontSize() * 0.5f);
    float x = r.Min.x + 14.0f * s;
    for (const char* c = title; *c; ++c) {   // spaced caps
        dl->AddText(ImVec2(x, ty), col::textDim, c, c + 1);
        x += ImGui::CalcTextSize(c, c + 1).x + 2.0f * s;
    }
    ImGui::PopFont();
    ImGui::PushFont(fontSmall());
    const ImVec2 ts = ImGui::CalcTextSize(state);
    const float sx = r.Max.x - 12.0f * s - ts.x;
    dl->AddText(ImVec2(sx, std::floor(r.GetCenter().y - ts.y * 0.5f)), col::textDim, state);
    dl->AddCircleFilled(ImVec2(sx - 10.0f * s, r.GetCenter().y), 6.0f * s, withAlpha(led, 45), 16);
    dl->AddCircleFilled(ImVec2(sx - 10.0f * s, r.GetCenter().y), 3.5f * s, led, 12);
    ImGui::PopFont();
}
} // namespace

// [ name                v ]  : the preset name alone, opening the same browser popup as the top bar.
void Layouts::presetNameBox(App& a, int cat, float width) {
    const float s = S();
    const float h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& list = a.presets_.list(cat);
    ImGui::PushID(cat);
    const ImVec2 np = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##name", ImVec2(width, h));
    const bool hov = ImGui::IsItemHovered();
    const ImRect nr(np, ImVec2(np.x + width, np.y + h));
    PlotFrame(dl, nr);
    PlotFrameBorder(dl, nr);
    if (hov) dl->AddRect(nr.Min, nr.Max, accent(190), 4.0f * s);
    const int idx = a.presetIndex_[cat] < (int)list.size() ? a.presetIndex_[cat] : -1;
    const char* name = a.sel_.name[cat];
    const bool has = name[0] != '\0';
    float tx = nr.Min.x + 9.0f * s;
    const float ty = std::floor(nr.Min.y + (h - ImGui::GetFontSize()) * 0.5f);
    dl->PushClipRect(ImVec2(tx, nr.Min.y), ImVec2(nr.Max.x - 22.0f * s, nr.Max.y), true);
    if (has) {
        dl->AddText(ImVec2(tx, ty), col::white, name);
        tx += ImGui::CalcTextSize(name).x;
        if (a.presetModified_[cat] || idx < 0) dl->AddText(ImVec2(tx + 5.0f * s, ty), col::textDim, idx < 0 ? "(missing)" : "(edited)");
    } else {
        dl->AddText(ImVec2(tx, ty), col::textDim, list.empty() ? "No presets yet" : "Choose a preset...");
    }
    dl->PopClipRect();
    DrawIcon(dl, Icon::ChevronDown, ImVec2(nr.Max.x - 12.0f * s, std::floor(nr.GetCenter().y) + 0.5f), 13.0f * s, hov ? col::white : col::textDim);
    if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s%s%s", has ? name : "", has ? "\n" : "", cat == kCatChain ? "Click to browse presets for the whole chain." : "Click to browse this module's presets.");
    if (clicked) {
        a.presets_.rescan();
        a.refreshPresetState();
        a.presetFilter_[0] = '\0';
        ImGui::OpenPopup("##presets");
    }
    ImGui::SetNextWindowPos(ImVec2(nr.Min.x, nr.Max.y + 4.0f * s));
    a.presetPopup(cat, std::max(width, 400.0f * s));
    ImGui::PopID();
}

void Layouts::openSavePreset(App& a, int cat) {
    const char* name = a.sel_.name[cat];
    const bool isUser = name[0] && a.sel_.user[cat];
    a.saveCat_ = cat;
    a.openSave_ = true;
    std::snprintf(a.saveName_, sizeof(a.saveName_), "%s", isUser ? name : "");
    a.saveDesc_[0] = a.saveTags_[0] = '\0';
    a.saveError_.clear();
}

// The red-when-engaged BYPASS button of the top bar, anywhere.
void Layouts::bypassButton(App& a, const ImRect& br) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(br.Min);
    ImGui::InvisibleButton("##bypass", br.GetSize());
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const bool pbPage = a.page == 1;
    if (ImGui::IsItemClicked()) {
        if (pbPage) a.pb.enabled = !a.pb.enabled;
        else {
            a.p.bypassAll = !a.p.bypassAll;
            a.commit();
        }
    }
    const bool on = pbPage ? a.pb.enabled == 0 : a.p.bypassAll != 0;
    dl->AddRectFilled(ImVec2(br.Min.x, br.Min.y + 1.0f), ImVec2(br.Max.x, br.Max.y + 1.5f), shade(90), 5.0f * s);
    if (on) GradRect(dl, br.Min, br.Max, col::dangerHi, col::dangerLo, 5.0f * s);
    else GradRect(dl, br.Min, br.Max, held ? col::btnHeld : hov ? col::btnHover : col::btnHi, col::btnLo, 5.0f * s);
    dl->AddRect(br.Min, br.Max, on ? col::dangerRim : hl(24), 5.0f * s);
    ImGui::PushFont(fontBold());
    const float tw = ImGui::CalcTextSize("BYPASS").x + 24.0f * s;
    const float x0 = std::floor(br.GetCenter().x - tw * 0.5f);
    DrawIcon(dl, Icon::Power, ImVec2(x0 + 8.0f * s + 0.5f, std::floor(br.GetCenter().y) + 0.5f), 17.0f * s, on ? col::onDanger : col::textDim);
    dl->AddText(ImVec2(x0 + 24.0f * s, std::floor(br.GetCenter().y - ImGui::GetFontSize() * 0.5f)), on ? col::onDanger : col::text, "BYPASS");
    ImGui::PopFont();
    if (pbPage) Tip(on ? "Playback EQ is off: you hear the device unprocessed. Click to turn it back on." : "Turn the playback EQ off to compare.", false);
    else Tip(on ? "Bypassed: your raw mic passes through untouched. Click to process again." : "Bypass the whole chain to compare with your raw mic.", false);
}

// IN and OUT meters side by side on one plate.
void Layouts::meterPair(App& a, const ImRect& r) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawChrome(dl, r, Chrome::SidePanel);
    const float pad = 8.0f * s;
    const float mw = std::floor((r.GetWidth() - 3 * pad) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x + pad, r.Min.y + 8.0f * s));
    VMeter("IN", a.inDb, a.inHold, ImVec2(mw, r.GetHeight() - 16.0f * s), a.p.gate.enabled ? a.p.gate.thresholdDb : -999.0f, moduleColor(kModGate));
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x + 2 * pad + mw, r.Min.y + 8.0f * s));
    VMeter("OUT", a.outDb, a.outHold, ImVec2(mw, r.GetHeight() - 16.0f * s));
    if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsWindowHovered())
        ImGui::SetTooltip("IN: level after the Input stage (the marker is the gate's OPEN threshold).\nOUT: final output level. Keep peaks below 0; around -6 dB is a good target.");
}

void Layouts::sidebar(App& a, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 full = ImGui::GetContentRegionAvail();
    const float railW = std::floor(214.0f * s), meterW = std::floor(112.0f * s), barH = std::floor(40.0f * s);
    const ImRect rail(origin, ImVec2(origin.x + railW, origin.y + full.y));
    const ImRect meters(ImVec2(origin.x + full.x - meterW, origin.y), ImVec2(origin.x + full.x, origin.y + full.y));
    // The mic's IN/OUT meters say nothing about playback: that page gets their width.
    const bool showMeters = a.page == 0;
    const ImRect content(ImVec2(rail.Max.x + gap, origin.y), ImVec2(showMeters ? meters.Min.x - gap : meters.Max.x, origin.y + full.y - barH - gap));
    const ImRect bar(ImVec2(content.Min.x, content.Max.y + gap), ImVec2(content.Max.x, origin.y + full.y));
    setAccent(col::accent);

    // ================================================================ rail
    DrawChrome(dl, rail, Chrome::SidePanel);
    const float padX = 12.0f * s;
    float y = rail.Min.y;
    a.logo(ImVec2(rail.Min.x + 14.0f * s, y), 50.0f * s);
    y += std::floor(50.0f * s);

    // ---- MIC: state, chain preset, edit buttons
    const float secH = std::floor(26.0f * s);
    {
        const bool ok = a.status.running && a.status.error.empty();
        sectionHeader(dl, ImRect(ImVec2(rail.Min.x + 1, y), ImVec2(rail.Max.x - 1, y + secH)), "MIC", ok ? col::open : a.status.error.empty() ? col::textDim : col::closed,
                      a.p.bypassAll ? "bypassed" : ok ? "processing" : a.status.error.empty() ? "starting" : "audio error");
        y += secH + 8.0f * s;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, 5.0f * s));
        ImGui::SetCursorScreenPos(ImVec2(rail.Min.x + padX, y));
        presetNameBox(a, kCatChain, railW - 2 * padX);
        y += ImGui::GetFrameHeight() + 6.0f * s;
        const float bs = std::floor((railW - 2 * padX - 5 * 4.0f * s - 8.0f * s) / 6.0f);
        IconButtonStyle st;
        st.size = bs;
        float x = rail.Min.x + padX;
        auto button = [&](const char* id, Icon icon, const char* tip, bool enabled) {
            st.enabled = enabled;
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            x += bs + 4.0f * s;
            return IconButton(id, icon, tip, st);
        };
        const bool any = !a.presets_.list(kCatChain).empty();
        if (button("##prev", Icon::Prev, "Previous chain preset", any)) a.stepPreset(kCatChain, -1);
        if (button("##next", Icon::Next, "Next chain preset", any)) a.stepPreset(kCatChain, +1);
        if (button("##save", Icon::Save, "Save the whole chain as a preset...", true)) openSavePreset(a, kCatChain);
        x += 8.0f * s;
        char tip[160];
        if (a.history_.canUndo()) std::snprintf(tip, sizeof(tip), "Undo: %s  (Ctrl+Z)", a.history_.undoLabel());
        else std::snprintf(tip, sizeof(tip), "Undo  (Ctrl+Z)\nNothing to undo yet");
        if (button("##undo", Icon::Undo, tip, a.history_.canUndo())) a.undo();
        if (a.history_.canRedo()) std::snprintf(tip, sizeof(tip), "Redo: %s  (Ctrl+Y)", a.history_.redoLabel());
        else std::snprintf(tip, sizeof(tip), "Redo  (Ctrl+Y)\nNothing to redo");
        if (button("##redo", Icon::Redo, tip, a.history_.canRedo())) a.redo();
        if (button("##resetall", Icon::Reset, "Reset all modules to their defaults (asks first; can be undone).", true)) a.openResetAll_ = true;
        ImGui::PopStyleVar();
        y += bs + 10.0f * s;
    }

    // ---- the chain, top to bottom
    const float bottomH = std::floor(44.0f * s);                       // settings / help
    const float pbH = secH + std::floor(112.0f * s);                   // playback block
    const float rowH = std::floor(std::clamp((rail.Max.y - bottomH - pbH - y) / (float)kNumModules, 34.0f * s, 46.0f * s));
    dl->AddLine(ImVec2(rail.Min.x + 1, y), ImVec2(rail.Max.x - 1, y), col::borderDark);
    for (int m = 0; m < kNumModules; ++m) {
        const ImRect r(ImVec2(rail.Min.x + 1, y), ImVec2(rail.Max.x - 1, y + rowH));
        const ImU32 mc = moduleColor(m);
        int32_t* power = modulePower(a.p, m);
        const bool on = moduleOn(a, m);
        const bool sel = a.page == 0 && a.module == m;
        ImGui::PushID(m);
        ImGui::SetCursorScreenPos(r.Min);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##row", r.GetSize())) {
            a.module = m;
            a.page = 0;
            a.markDirty();
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", moduleSummary(m));
        if (sel) {
            dl->AddRectFilled(r.Min, r.Max, withAlpha(mc, 46));
            dl->AddRectFilled(r.Min, ImVec2(r.Min.x + 3.0f * s, r.Max.y), mc);
        } else if (hov) {
            dl->AddRectFilled(r.Min, r.Max, hl(12));
        }
        dl->AddLine(ImVec2(r.Min.x, r.Max.y - 0.5f), ImVec2(r.Max.x, r.Max.y - 0.5f), col::borderDark);
        // the signal path: a line through the power buttons
        const float ps = std::floor(22.0f * s);
        const ImVec2 pc(std::floor(r.Min.x + 13.0f * s + ps * 0.5f), std::floor(r.GetCenter().y));
        if (m) dl->AddLine(ImVec2(pc.x, r.Min.y), ImVec2(pc.x, pc.y - ps * 0.5f - 1.0f * s), col::iconDim, 1.5f * s);
        if (m + 1 < kNumModules) dl->AddLine(ImVec2(pc.x, pc.y + ps * 0.5f + 1.0f * s), ImVec2(pc.x, r.Max.y), col::iconDim, 1.5f * s);
        if (power) {
            ImGui::SetCursorScreenPos(ImVec2(pc.x - ps * 0.5f, pc.y - ps * 0.5f));
            if (PowerButton("pwr", power, ps, mc)) a.commit();
        } else {
            dl->AddCircleFilled(pc, 8.0f * s, withAlpha(mc, 40), 20);
            dl->AddCircleFilled(pc, 4.0f * s, mc, 16);
        }
        const float tx = pc.x + ps * 0.5f + 10.0f * s;
        ImGui::PushFont(fontBold());
        const float nameY = std::floor(r.GetCenter().y - ImGui::GetFontSize() - 0.0f * s);
        dl->AddText(ImVec2(tx, nameY), on ? mc : col::textDim, moduleName(m));
        ImGui::PopFont();
        char info[64];
        ImU32 ic;
        moduleStatus(a, m, info, sizeof(info), &ic);
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(tx, std::floor(r.GetCenter().y + 2.0f * s)), ic, info);
        ImGui::PopFont();
        // tiny live indicator on the right
        const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
        const ImRect ind(ImVec2(r.Max.x - 56.0f * s, r.GetCenter().y - 4.0f * s), ImVec2(r.Max.x - 10.0f * s, r.GetCenter().y + 4.0f * s));
        if (m == kModInput || m == kModOutput) {
            ImGui::SetCursorScreenPos(ind.Min);
            const float db = m == kModInput ? a.inDb : a.outDb;
            HMeter(db, m == kModInput ? a.inHold : a.outHold, ind.GetSize());
        } else if (m == kModGate && on) {
            const ImU32 lc = (last.flags & 1) ? col::open : col::closed;
            dl->AddCircleFilled(ImVec2(ind.Max.x - 6.0f * s, ind.GetCenter().y), 7.0f * s, withAlpha(lc, 45), 16);
            dl->AddCircleFilled(ImVec2(ind.Max.x - 6.0f * s, ind.GetCenter().y), 4.0f * s, lc, 12);
        } else if (m == kModComp && on) {
            PlotFrame(dl, ind, PlotKind::Well);
            const float g = last.compGrDb;
            const float f = std::clamp(std::fabs(g) / 18.0f, 0.0f, 1.0f) * (ind.GetWidth() - 4.0f * s);
            if (f > 0.5f)
                dl->AddRectFilled(ImVec2(ind.Max.x - 2.0f * s - f, ind.Min.y + 2.0f * s), ImVec2(ind.Max.x - 2.0f * s, ind.Max.y - 2.0f * s), g < 0 ? col::warm : col::boost);
            PlotFrameBorder(dl, ind, PlotKind::Well);
        } else if (m == kModAi && on) {   // how much the network removes right now
            PlotFrame(dl, ind, PlotKind::Well);
            const float rd = a.shared().tel.aiReductionDb.load(std::memory_order_relaxed);
            const float f = std::clamp(-rd / 30.0f, 0.0f, 1.0f) * (ind.GetWidth() - 4.0f * s);
            if (f > 0.5f) dl->AddRectFilled(ImVec2(ind.Max.x - 2.0f * s - f, ind.Min.y + 2.0f * s), ImVec2(ind.Max.x - 2.0f * s, ind.Max.y - 2.0f * s), mc);
            PlotFrameBorder(dl, ind, PlotKind::Well);
        }
        ImGui::PopID();
        y += rowH;
    }

    // ---- PLAYBACK
    {
        const PlaybackEndpoint* dev = nullptr;
        for (const auto& d : a.pbDevs_)
            if (d.guid == a.pbGuid_) dev = &d;
        sectionHeader(dl, ImRect(ImVec2(rail.Min.x + 1, y), ImVec2(rail.Max.x - 1, y + secH)), "PLAYBACK", a.pb.enabled ? col::open : col::textFaint,
                      a.pb.enabled ? "EQ on" : "EQ off");
        y += secH + 6.0f * s;
        ImGui::PushFont(fontTiny());
        dl->AddText(ImVec2(rail.Min.x + padX, y), col::textDim, "OUTPUT DEVICE");
        y += ImGui::GetFontSize() + 4.0f * s;
        ImGui::PopFont();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, 5.0f * s));
        ImGui::SetCursorScreenPos(ImVec2(rail.Min.x + padX, y));
        const std::string preview = dev ? dev->name : a.pbGuid_.empty() ? std::string("Choose a device...") : std::string("(not connected)");
        if (ComboBegin("##pbdev", preview.c_str(), railW - 2 * padX)) {
            for (const auto& d : a.pbDevs_) {
                std::string lbl = d.name;
                if (!d.gibSlot.empty()) lbl += "   [gibAudio]";
                else if (d.eapo) lbl += "   [Equalizer APO]";
                if (ImGui::Selectable(lbl.c_str(), d.guid == a.pbGuid_)) a.pbSelectDevice(d.guid);
            }
            ImGui::EndCombo();
        }
        Tip("The headphones or speakers the playback EQ runs on.");
        y += ImGui::GetFrameHeight() + 6.0f * s;
        ImGui::PopStyleVar();

        const ImRect r(ImVec2(rail.Min.x + 1, y), ImVec2(rail.Max.x - 1, y + rowH));
        const bool sel = a.page == 1;
        ImGui::SetCursorScreenPos(r.Min);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##pbrow", r.GetSize())) {
            a.page = 1;
            a.markDirty();
        }
        const bool hov = ImGui::IsItemHovered();
        dl->AddLine(ImVec2(r.Min.x, r.Min.y), ImVec2(r.Max.x, r.Min.y), col::borderDark);
        if (sel) {
            dl->AddRectFilled(r.Min, r.Max, withAlpha(col::accent, 46));
            dl->AddRectFilled(r.Min, ImVec2(r.Min.x + 3.0f * s, r.Max.y), col::accent);
        } else if (hov) {
            dl->AddRectFilled(r.Min, r.Max, hl(12));
        }
        const float ps = std::floor(22.0f * s);
        ImGui::SetCursorScreenPos(ImVec2(r.Min.x + 13.0f * s, std::floor(r.GetCenter().y - ps * 0.5f)));
        PowerButton("pbpwr", &a.pb.enabled, ps, col::accent);
        const float tx = r.Min.x + 13.0f * s + ps + 10.0f * s;
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(tx, std::floor(r.GetCenter().y - ImGui::GetFontSize())), a.pb.enabled ? col::accent : col::textDim, "PLAYBACK EQ");
        ImGui::PopFont();
        int nb = 0;
        for (int i = 0; i < a.pb.numBands; ++i) nb += a.pb.bands[i].on;
        char info[96];
        std::snprintf(info, sizeof(info), "%s%s%d band%s", a.pbPresetName_.c_str(), a.pbPresetName_.empty() ? "" : " · ", nb, nb == 1 ? "" : "s");
        ImGui::PushFont(fontSmall());
        dl->PushClipRect(r.Min, ImVec2(r.Max.x - 6.0f * s, r.Max.y), true);
        dl->AddText(ImVec2(tx, std::floor(r.GetCenter().y + 2.0f * s)), col::textDim, info);
        dl->PopClipRect();
        ImGui::PopFont();
        dl->AddLine(ImVec2(r.Min.x, r.Max.y), ImVec2(r.Max.x, r.Max.y), col::borderDark);
    }

    // ---- bottom of the rail: settings, help
    {
        const float by = rail.Max.y - bottomH + std::floor((bottomH - ImGui::GetFrameHeight()) * 0.5f);
        const float bw = std::floor((railW - 2 * padX - 6.0f * s) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(rail.Min.x + padX, by));
        if (TextButton("Settings", Icon::Gear, "Settings: look, layout, tray, start with Windows", bw)) a.openSettings_ = true;
        ImGui::SetCursorScreenPos(ImVec2(rail.Min.x + padX + bw + 6.0f * s, by));
        TextButton("Help", Icon::Help,
                   "The rail on the left is the signal chain, top to bottom. Click a module to edit it; its power button turns it on or off.\n\n"
                   "Knobs: drag up/down, or use the mouse wheel. Hold Shift for fine steps.\n"
                   "Click the value under a knob to type it (1.2k, -3 db, 50%).\n"
                   "Double-click a knob, or right-click > Reset, to restore its default.\n\n"
                   "Ctrl+Z undo  ·  Ctrl+Y or Ctrl+Shift+Z redo",
                   bw);
        if (a.opt_.debugOpen == "settings" && a.frameNo_ == 10) a.openSettings_ = true;
    }

    // ================================================================ content, device bar, meters
    if (a.page == 1) playbackPage(a, content);
    else a.modulePanel(content);

    {
        const float bypassW = std::floor(124.0f * s);
        ImGui::SetCursorScreenPos(bar.Min);
        ImGui::BeginChild("##devbar", ImVec2(bar.GetWidth() - bypassW - gap, barH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        a.statusBar(barH);
        ImGui::EndChild();
        setAccent(col::accent);
        bypassButton(a, ImRect(ImVec2(bar.Max.x - bypassW, bar.Min.y + 2.0f * s), ImVec2(bar.Max.x, bar.Max.y - 2.0f * s)));
    }
    if (showMeters) meterPair(a, meters);
}

} // namespace gib::ui
