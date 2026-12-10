// gibAudio - layout concept 6: dashboard.
//
// A home page with the two halves of the app side by side. YOUR MIC: IN/OUT meters, one
// card per module (live thumbnail, its most important value, power), what others hear
// before and after, and the route written out. YOUR EARS: the playback response (editable),
// the output knobs, quick presets, and its route. Tabs lead to the full MIC CHAIN and
// PLAYBACK EQ pages, which are the classic ones.
#include "dsp/Playback.h"
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

struct DashState {
    bool overview = true;
    int lastPage = -1;
} g;

void columnTitle(ImDrawList* dl, ImVec2 pos, const char* text) {
    const float s = S();
    ImGui::PushFont(fontBold());
    float x = pos.x;
    for (const char* c = text; *c; ++c) {
        dl->AddText(ImVec2(x, pos.y), col::text, c, c + 1);
        x += ImGui::CalcTextSize(c, c + 1).x + 2.0f * s;
    }
    ImGui::PopFont();
}

void smallCaps(ImDrawList* dl, ImVec2 pos, const char* text) {
    ImGui::PushFont(fontTiny());
    dl->AddText(pos, col::textDim, text);
    ImGui::PopFont();
}

// One box of a route row. Returns the inner rect.
ImRect routeBox(ImDrawList* dl, const ImRect& r, bool self) {
    const float s = S();
    dl->AddRectFilled(r.Min, r.Max, self ? withAlpha(col::accent, 22) : col::well, uiRound(5.0f * s));
    dl->AddRect(r.Min, r.Max, self ? withAlpha(col::accent, 150) : col::border, uiRound(5.0f * s));
    return ImRect(ImVec2(r.Min.x + 10.0f * s, r.Min.y + 6.0f * s), ImVec2(r.Max.x - 10.0f * s, r.Max.y - 6.0f * s));
}

void routeArrow(ImDrawList* dl, float x, float cy) {
    DrawIcon(dl, Icon::Next, ImVec2(std::floor(x) + 0.5f, std::floor(cy) + 0.5f), 10.0f * S(), col::iconDim);
}
} // namespace

void Layouts::dashboard(App& a, const ImRect& area, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const float fh = ImGui::GetFrameHeight();
    if (g.lastPage >= 0 && a.page != g.lastPage) g.overview = false;   // MIC / PLAYBACK in the top bar leave the overview
    if (a.opt_.debugOpen == "dash-chain" && a.frameNo_ == 2) g.overview = false;

    // ---- tabs
    ImGui::PushID("dash");
    static const char* const kTabs[] = {"OVERVIEW", "MIC CHAIN", "PLAYBACK EQ"};
    int tab = g.overview ? 0 : a.page == 0 ? 1 : 2;
    const float tabW = std::floor(390.0f * s);
    ImGui::SetCursorScreenPos(area.Min);
    if (Segmented("##tabs", &tab, kTabs, 3, tabW)) {
        g.overview = tab == 0;
        if (tab > 0) a.page = tab - 1;
        a.markDirty();
    }
    ImGui::PushFont(fontSmall());
    dl->AddText(ImVec2(area.Min.x + tabW + 14.0f * s, std::floor(area.Min.y + (fh - ImGui::GetFontSize()) * 0.5f)), col::textDim,
                g.overview ? "Both halves at a glance. Click a module card to open it in full." : "The full page. OVERVIEW brings the home page back.");
    ImGui::PopFont();
    g.lastPage = a.page;
    const ImRect body(ImVec2(area.Min.x, area.Min.y + fh + gap), area.Max);

    if (!g.overview) {
        // ---- the classic pages, under the tabs
        if (a.page == 1) {
            playbackPage(a, body);
        } else {
            const float meterW = std::floor(112.0f * s), chainH = std::floor(60.0f * s);
            const float cw = body.GetWidth() - meterW - gap;
            ImGui::SetCursorScreenPos(body.Min);
            ImGui::BeginChild("##chain", ImVec2(cw, chainH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            a.chainStrip(chainH);
            ImGui::EndChild();
            a.modulePanel(ImRect(ImVec2(body.Min.x, body.Min.y + chainH + gap), ImVec2(body.Min.x + cw, body.Max.y)));
            meterPair(a, ImRect(ImVec2(body.Max.x - meterW, body.Min.y), body.Max));
        }
        ImGui::PopID();
        return;
    }

    const float half = std::floor((body.GetWidth() - gap) * 0.5f);
    const ImRect left(body.Min, ImVec2(body.Min.x + half, body.Max.y));
    const ImRect right(ImVec2(left.Max.x + gap, body.Min.y), body.Max);
    const float pad = std::floor(12.0f * s);
    const float routeH = std::floor(48.0f * s);
    const float headH = fh + 2 * std::floor(8.0f * s);
    auto openModule = [&](int m) {
        a.module = m;
        a.page = 0;
        g.lastPage = 0;
        g.overview = false;
        a.markDirty();
    };

    // ================================================================ YOUR MIC
    {
        ImGui::PushID("mic");
        DrawChrome(dl, left, Chrome::ModuleFrame);
        const ImRect in(ImVec2(left.Min.x + pad, left.Min.y + pad), ImVec2(left.Max.x - pad, left.Max.y - pad));
        // header: title, chain preset, mute
        columnTitle(dl, ImVec2(in.Min.x, std::floor(in.Min.y + (fh - ImGui::GetFontSize()) * 0.5f)), "YOUR MIC");
        {
            const float muteW = std::floor(92.0f * s);
            const float x0 = in.Min.x + std::floor(112.0f * s);
            const float nameW = in.Max.x - muteW - gap - 3 * (fh + 4.0f * s) - x0;
            IconButtonStyle st;
            const bool any = !a.presets_.list(kCatChain).empty();
            st.enabled = any;
            ImGui::SetCursorScreenPos(ImVec2(x0, in.Min.y));
            if (IconButton("##prev", Icon::Prev, "Previous chain preset", st)) a.stepPreset(kCatChain, -1);
            ImGui::SetCursorScreenPos(ImVec2(x0 + fh + 4.0f * s, in.Min.y));
            presetNameBox(a, kCatChain, nameW);
            ImGui::SetCursorScreenPos(ImVec2(x0 + fh + 8.0f * s + nameW, in.Min.y));
            if (IconButton("##next", Icon::Next, "Next chain preset", st)) a.stepPreset(kCatChain, +1);
            ImGui::SetCursorScreenPos(ImVec2(x0 + 2 * fh + 12.0f * s + nameW, in.Min.y));
            if (IconButton("##save", Icon::Save, "Save the whole chain as a preset...")) openSavePreset(a, kCatChain);
            ImGui::SetCursorScreenPos(ImVec2(in.Max.x - muteW, in.Min.y));
            if (TextButton(a.muted() ? "MUTED" : "MUTE", Icon::None, a.muted() ? "Muted: nothing leaves gibAudio. Click to unmute." : "Mute your mic at gibAudio's output (until you unmute or quit; not saved).",
                           muteW, a.muted()))
                a.setMuted(!a.muted());
        }
        // bottom up: route, what others hear
        const ImRect route(ImVec2(in.Min.x, in.Max.y - routeH), in.Max);
        const float hearH = std::floor(std::clamp(in.GetHeight() * 0.24f, 96.0f * s, 170.0f * s));
        ImGui::PushFont(fontTiny());
        const float capH = ImGui::GetFontSize() + 6.0f * s;
        ImGui::PopFont();
        const ImRect hear(ImVec2(in.Min.x, route.Min.y - capH - gap - hearH), ImVec2(in.Max.x, route.Min.y - capH - gap));
        const ImRect cards(ImVec2(in.Min.x, in.Min.y + headH), ImVec2(in.Max.x, hear.Min.y - capH - gap));

        // meters + module cards
        const float meterW = std::floor(104.0f * s);
        meterPair(a, ImRect(cards.Min, ImVec2(cards.Min.x + meterW, cards.Max.y)));
        const int cols = (kNumModules + 1) / 2, rows = 2;
        const float cw = std::floor((cards.GetWidth() - meterW - gap * (float)cols) / (float)cols);
        const float chH = std::floor((cards.GetHeight() - gap * (rows - 1)) / rows);
        for (int m = 0; m < kNumModules; ++m) {
            const int cx = m % cols, cy = m / cols;
            const ImRect r(ImVec2(cards.Min.x + meterW + gap + cx * (cw + gap), cards.Min.y + cy * (chH + gap)),
                           ImVec2(cards.Min.x + meterW + gap + cx * (cw + gap) + cw, cards.Min.y + cy * (chH + gap) + chH));
            const ImU32 mc = moduleColor(m);
            const bool on = moduleOn(a, m);
            ImGui::PushID(m);
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##card", r.GetSize())) openModule(m);
            const bool hov = ImGui::IsItemHovered();
            if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s\nClick to open the full module.", moduleSummary(m));
            dl->AddRectFilled(r.Min, r.Max, hov ? col::fieldHover : col::field, uiRound(6.0f * s));
            dl->AddRect(r.Min, r.Max, hov ? withAlpha(mc, 200) : col::border, uiRound(6.0f * s));
            dl->AddRectFilled(ImVec2(r.Min.x + 1.0f, r.Min.y + 1.0f), ImVec2(r.Max.x - 1.0f, r.Min.y + 3.0f * s), withAlpha(mc, on ? 255 : 70), uiRound(6.0f * s), ImDrawFlags_RoundCornersTop);
            const float ip = 8.0f * s;
            const float ps = std::floor(20.0f * s);
            float tx = r.Min.x + ip;
            const float hy = r.Min.y + ip + 2.0f * s;
            if (int32_t* power = modulePower(a.p, m)) {
                ImGui::SetCursorScreenPos(ImVec2(tx, hy));
                if (PowerButton("pwr", power, ps, mc)) a.commit();
            } else {
                dl->AddCircleFilled(ImVec2(tx + ps * 0.5f, hy + ps * 0.5f), 4.0f * s, mc, 14);
            }
            tx += ps + 6.0f * s;
            dl->PushClipRect(r.Min, ImVec2(r.Max.x - ip, r.Max.y), true);
            ImGui::PushFont(fontSmallBold());
            dl->AddText(ImVec2(tx, std::floor(hy + (ps - ImGui::GetFontSize()) * 0.5f)), on ? mc : col::textDim, moduleName(m));
            const float nameW = ImGui::CalcTextSize(moduleName(m)).x;
            ImGui::PopFont();
            char info[64];
            ImU32 ic;
            moduleStatus(a, m, info, sizeof(info), &ic);
            ImGui::PushFont(fontTiny());
            const float iw = ImGui::CalcTextSize(info).x;
            if (tx + nameW + 8.0f * s + iw <= r.Max.x - ip) dl->AddText(ImVec2(r.Max.x - ip - iw, std::floor(hy + (ps - ImGui::GetFontSize()) * 0.5f)), ic, info);
            ImGui::PopFont();
            dl->PopClipRect();
            // thumbnail, then the one value that matters most
            const float fieldY = r.Max.y - ip - fh;
            const ImRect th(ImVec2(r.Min.x + ip, hy + ps + 6.0f * s), ImVec2(r.Max.x - ip, fieldY - 6.0f * s));
            if (th.GetHeight() > 24.0f * s) moduleScreen(a, m, th, false);
            KeyKnob kn[3];
            if (keyKnobs(a, m, kn) > 0) {
                ImGui::PushFont(fontTiny());
                const float lw = ImGui::CalcTextSize(kn[0].label).x + 6.0f * s;
                dl->AddText(ImVec2(r.Min.x + ip, std::floor(fieldY + (fh - ImGui::GetFontSize()) * 0.5f)), col::textDim, kn[0].label);
                ImGui::PopFont();
                ImGui::SetCursorScreenPos(ImVec2(r.Min.x + ip + lw, fieldY));
                if (valueField(kn[0], std::max(40.0f * s, r.GetWidth() - 2 * ip - lw), mc)) a.commit();
            }
            ImGui::PopID();
        }

        // what others hear
        smallCaps(dl, ImVec2(hear.Min.x, hear.Min.y - capH), "WHAT OTHERS HEAR  ·  BEFORE AND AFTER");
        {
            const float hh = std::floor((hear.GetHeight() - 4.0f * s) * 0.5f);
            moduleScreen(a, kModInput, ImRect(hear.Min, ImVec2(hear.Max.x, hear.Min.y + hh)), false);
            moduleScreen(a, kModOutput, ImRect(ImVec2(hear.Min.x, hear.Max.y - hh), hear.Max), false);
        }

        // route
        smallCaps(dl, ImVec2(route.Min.x, route.Min.y - capH), "ROUTE");
        {
            const float arrow = std::floor(22.0f * s);
            const float midW = std::floor(170.0f * s);
            const float sideW = std::floor((route.GetWidth() - midW - 2 * arrow) * 0.5f);
            const ImRect b0(route.Min, ImVec2(route.Min.x + sideW, route.Max.y));
            const ImRect b1(ImVec2(b0.Max.x + arrow, route.Min.y), ImVec2(b0.Max.x + arrow + midW, route.Max.y));
            const ImRect b2(ImVec2(b1.Max.x + arrow, route.Min.y), route.Max);
            routeArrow(dl, b0.Max.x + arrow * 0.5f, route.GetCenter().y);
            routeArrow(dl, b1.Max.x + arrow * 0.5f, route.GetCenter().y);
            ImRect r = routeBox(dl, b0, false);
            smallCaps(dl, r.Min, "MICROPHONE");
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, r.Max.y - fh + 2.0f * s));
            a.deviceCombo("##in", true, r.GetWidth());
            r = routeBox(dl, b1, true);
            a.logo(ImVec2(r.Min.x, r.Min.y - 2.0f * s), 22.0f * s);
            int nOn = 0;
            for (int m = 0; m < kNumModules; ++m)
                if (modulePower(a.p, m) && moduleOn(a, m)) ++nOn;
            char t[64];
            if (a.p.bypassAll) std::snprintf(t, sizeof(t), "bypassed");
            else std::snprintf(t, sizeof(t), "%d module%s on%s", nOn, nOn == 1 ? "" : "s", a.muted() ? "  ·  MUTED" : "");
            ImGui::PushFont(fontSmall());
            dl->AddText(ImVec2(r.Min.x, r.Max.y - ImGui::GetFontSize()), a.muted() ? col::closed : col::textDim, t);
            ImGui::PopFont();
            r = routeBox(dl, b2, false);
            smallCaps(dl, r.Min, a.apoMode_ ? "EVERY APP THAT USES THIS MIC" : "SEND TO");
            if (a.apoMode_) {
                ImGui::PushFont(fontSmall());
                dl->AddText(ImVec2(r.Min.x, r.Max.y - ImGui::GetFontSize() - 2.0f * s), col::text, "Discord, OBS, games: no virtual cable needed");
                ImGui::PopFont();
            } else {
                ImGui::SetCursorScreenPos(ImVec2(r.Min.x, r.Max.y - fh + 2.0f * s));
                a.deviceCombo("##out", false, r.GetWidth());
            }
        }
        ImGui::PopID();
    }

    // ================================================================ YOUR EARS
    {
        ImGui::PushID("ears");
        PlaybackParams& pb = a.pb;
        DrawChrome(dl, right, Chrome::ModuleFrame);
        const ImRect in(ImVec2(right.Min.x + pad, right.Min.y + pad), ImVec2(right.Max.x - pad, right.Max.y - pad));
        columnTitle(dl, ImVec2(in.Min.x, std::floor(in.Min.y + (fh - ImGui::GetFontSize()) * 0.5f)), "YOUR EARS");
        {
            const float onW = std::floor(96.0f * s), editW = std::floor(132.0f * s);
            ImGui::SetCursorScreenPos(ImVec2(in.Max.x - onW, in.Min.y));
            if (TextButton(pb.enabled ? "EQ ON" : "EQ OFF", Icon::Power, "Turn the whole playback EQ on or off.", onW, pb.enabled != 0)) pb.enabled = !pb.enabled;
            ImGui::SetCursorScreenPos(ImVec2(in.Max.x - onW - gap - editW, in.Min.y));
            if (TextButton("Edit bands", Icon::Next, "Open the full playback EQ page.", editW)) {
                a.page = 1;
                g.lastPage = 1;
                g.overview = false;
                a.markDirty();
            }
            ImGui::PushFont(fontSmall());
            const char* name = a.pbPresetName_.empty() ? "your own EQ" : a.pbPresetName_.c_str();
            dl->PushClipRect(in.Min, ImVec2(in.Max.x - onW - editW - 2 * gap, in.Max.y), true);
            dl->AddText(ImVec2(in.Min.x + 116.0f * s, std::floor(in.Min.y + (fh - ImGui::GetFontSize()) * 0.5f)), col::textDim, name);
            dl->PopClipRect();
            ImGui::PopFont();
        }
        ImGui::PushFont(fontTiny());
        const float capH = ImGui::GetFontSize() + 6.0f * s;
        ImGui::PopFont();
        const ImRect route(ImVec2(in.Min.x, in.Max.y - routeH), in.Max);
        const float quickH = fh;
        const float outH = std::floor(PanelHeaderH() + KnobSize().y + 14.0f * s);
        const float quickY = route.Min.y - capH - gap - quickH;
        const float outY = quickY - capH - outH;
        const ImRect plot(ImVec2(in.Min.x, in.Min.y + headH), ImVec2(in.Max.x, outY - gap));
        pbResponsePlot(a, dl, plot, "FREQUENCY RESPONSE  ·  DRAG THE NODES");

        // output
        {
            ImGui::PushID("out");
            const ImRect r = Panel(dl, ImRect(ImVec2(in.Min.x, outY), ImVec2(in.Max.x, outY + outH)), "OUTPUT");
            const float togW = std::floor(120.0f * s);
            KnobStyle k;
            k.width = std::clamp((r.GetWidth() - 2 * togW - 16.0f * s) / 4.0f / s - 4.0f, 48.0f, 84.0f);
            const float kw = KnobSize(k).x;
            float kx = r.Min.x;
            auto knobAt = [&](auto&& fn) {
                ImGui::SetCursorScreenPos(ImVec2(kx, r.Min.y));
                fn();
                kx += kw + 4.0f * s;
            };
            k.tip = "Gain before the EQ. Lower it when bands boost, so loud parts don't clip.";
            knobAt([&] { Knob("##pre", "PREAMP", &pb.preampDb, -30.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            k.tip = "Left/right balance.";
            knobAt([&] { Knob("##bal", "BALANCE", &pb.balance, -1.0f, 1.0f, 0.0f, Unit::Bipolar, Scale::Linear, k); });
            k.tip = "Extra gain on the left channel only (matches a quieter earbud).";
            knobAt([&] { Knob("##lt", "L TRIM", &pb.channelGainDb[0], -12.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            k.tip = "Extra gain on the right channel only.";
            knobAt([&] { Knob("##rt", "R TRIM", &pb.channelGainDb[1], -12.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            // L / R level and the switches, in two columns
            const PlaybackShared* st = a.pbLink_.processing() ? a.pbLink_.state() : nullptr;
            const float cx = r.Max.x - 2 * togW - 6.0f * s;
            ImGui::PushFont(fontTiny());
            for (int c = 0; c < 2; ++c) {
                const float db = st ? st->peakOutDb[c].load() : -120.0f;
                const float y = r.Min.y + 6.0f * s + c * 16.0f * s;
                dl->AddText(ImVec2(cx, y - 2.0f * s), col::textDim, c ? "R" : "L");
                ImGui::SetCursorScreenPos(ImVec2(cx + 12.0f * s, y));
                HMeter(db, db, ImVec2(togW - 16.0f * s, 8.0f * s));
            }
            const float gd = st ? st->guardDb.load() : 0.0f;
            char t[40];
            std::snprintf(t, sizeof(t), gd < -0.05f ? "GUARD %.1f dB" : "GUARD  idle", gd);
            dl->AddText(ImVec2(cx, r.Min.y + 40.0f * s), gd < -0.05f ? col::warm : col::textFaint, t);
            ImGui::PopFont();
            const float tx = r.Max.x - togW;
            ImGui::SetCursorScreenPos(ImVec2(tx, r.Min.y));
            Toggle("Clip guard", &pb.clipGuard, "Turns the level down for a moment when the EQ would clip (no distortion, no added latency).", togW);
            ImGui::SetCursorScreenPos(ImVec2(tx, r.Min.y + fh + 5.0f * s));
            Toggle("Swap L/R", &pb.swapLR, "Swap the left and right channels.", togW);
            ImGui::SetCursorScreenPos(ImVec2(tx, r.Min.y + 2 * (fh + 5.0f * s)));
            Toggle("Mono", &pb.mono, "Both ears get (L+R)/2.", togW);
            ImGui::PopID();
        }

        // quick presets
        smallCaps(dl, ImVec2(in.Min.x, quickY - capH + 2.0f * s), "QUICK PRESETS");
        {
            float x = in.Min.x;
            for (int i = 0; i < (int)a.pbPresets_.size(); ++i) {
                const auto& pr = a.pbPresets_[(size_t)i];
                ImGui::PushFont(fontSmall());
                const float bw = ImGui::CalcTextSize(pr.name.c_str()).x + 26.0f * s;
                ImGui::PopFont();
                if (x + bw > in.Max.x - 80.0f * s) break;
                ImGui::PushID(i);
                ImGui::SetCursorScreenPos(ImVec2(x, quickY));
                const bool sel = pr.name == a.pbPresetName_ && pr.user == a.pbPresetUser_;
                if (TextButton(pr.name.c_str(), Icon::None, pr.description.empty() ? nullptr : pr.description.c_str(), bw, sel)) {
                    PlaybackParams q = defaultPlaybackParams();
                    std::string err;
                    if (deserializePlayback(pr.text, q, &err)) a.pbApply(q, pr.name, pr.user, ("Playback preset: " + pr.name).c_str());
                    else a.notify("Preset " + pr.name + ": " + err);
                }
                ImGui::PopID();
                x += bw + 6.0f * s;
            }
            ImGui::SetCursorScreenPos(ImVec2(x, quickY));
            if (TextButton("Flat", Icon::Reset, "Remove every band and gain (keeps the device).")) a.pbApply(defaultPlaybackParams(), "", false, "Playback: flat");
        }

        // route
        smallCaps(dl, ImVec2(route.Min.x, route.Min.y - capH), "ROUTE");
        {
            const float arrow = std::floor(22.0f * s);
            const float midW = std::floor(170.0f * s);
            const float sideW = std::floor((route.GetWidth() - midW - 2 * arrow) * 0.5f);
            const ImRect b0(route.Min, ImVec2(route.Min.x + sideW, route.Max.y));
            const ImRect b1(ImVec2(b0.Max.x + arrow, route.Min.y), ImVec2(b0.Max.x + arrow + midW, route.Max.y));
            const ImRect b2(ImVec2(b1.Max.x + arrow, route.Min.y), route.Max);
            routeArrow(dl, b0.Max.x + arrow * 0.5f, route.GetCenter().y);
            routeArrow(dl, b1.Max.x + arrow * 0.5f, route.GetCenter().y);
            ImRect r = routeBox(dl, b0, false);
            smallCaps(dl, r.Min, "EVERYTHING WINDOWS PLAYS");
            ImGui::PushFont(fontSmall());
            dl->PushClipRect(r.Min, r.Max, true);
            dl->AddText(ImVec2(r.Min.x, r.Max.y - ImGui::GetFontSize() - 2.0f * s), col::text, "games, Discord, music, browser");
            dl->PopClipRect();
            ImGui::PopFont();
            r = routeBox(dl, b1, true);
            a.logo(ImVec2(r.Min.x, r.Min.y - 2.0f * s), 22.0f * s);
            int nb = 0;
            for (int i = 0; i < pb.numBands; ++i) nb += pb.bands[i].on != 0;
            const PlaybackEndpoint* dev = nullptr;
            for (const auto& d : a.pbDevs_)
                if (d.guid == a.pbGuid_) dev = &d;
            const bool installed = dev && !dev->gibSlot.empty();
            char t[64];
            if (!pb.enabled) std::snprintf(t, sizeof(t), "EQ off");
            else std::snprintf(t, sizeof(t), "%d band%s%s", nb, nb == 1 ? "" : "s", dev && !installed ? "  ·  not installed" : "");
            ImGui::PushFont(fontSmall());
            dl->AddText(ImVec2(r.Min.x, r.Max.y - ImGui::GetFontSize()), dev && !installed ? col::warm : col::textDim, t);
            ImGui::PopFont();
            r = routeBox(dl, b2, false);
            smallCaps(dl, r.Min, "OUTPUT DEVICE");
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, r.Max.y - fh + 2.0f * s));
            const std::string preview = dev ? dev->name : a.pbGuid_.empty() ? std::string("Choose a device...") : std::string("(not connected)");
            if (ComboBegin("##pbdev", preview.c_str(), r.GetWidth())) {
                for (const auto& d : a.pbDevs_) {
                    std::string label = d.name;
                    if (!d.gibSlot.empty()) label += "   [gibAudio]";
                    else if (d.eapo) label += "   [Equalizer APO]";
                    if (ImGui::Selectable(label.c_str(), d.guid == a.pbGuid_)) a.pbSelectDevice(d.guid);
                }
                ImGui::EndCombo();
            }
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

} // namespace gib::ui
