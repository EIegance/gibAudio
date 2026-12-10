// gibAudio - layout concept 7: console.
//
// The whole chain on one screen as vertical channel strips, left to right: a live display on
// top, the module preset, then the module's knobs in groups. Between the strips sits a thin
// level meter: the level after that stage, where the engine has a tap for it. The expand
// button on a strip opens today's full-size view; BACK TO CONSOLE returns.
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

struct ConsoleState {
    int expanded = -1;   // module shown full size, -1 = the console
} g;

float stripWeight(int m) {
    switch (m) {
    case kModGate: return 1.15f;
    case kModEq: return 1.25f;
    case kModComp: return 1.5f;
    case kModColor: return 1.15f;
    default: return 0.8f;
    }
}

int presetCat(int m) {
    switch (m) {
    case kModGate: return kCatGate;
    case kModEq: return kCatEq;
    case kModComp: return kCatComp;
    case kModColor: return kCatColor;
    case kModOutput: return kCatOutput;
    default: return -1;
    }
}

// Level after module m in dBFS, or NaN where the engine has no tap.
float levelAfter(App& a, int m, const HistoryEntry& last) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    if (m <= kModInput) return a.inDb;
    bool restOff = true;   // nothing switched on between m and the Output stage
    for (int k = m + 1; k < kModOutput; ++k) restOff &= !Layouts::moduleOn(a, k);
    if (restOff) return a.outDb - a.p.output.gainDb;
    if (m == kModGate) return Layouts::moduleOn(a, m) ? last.inDb + last.gateGainDb : a.inDb;
    if (m + 1 == kModComp) return last.compInDb;
    if (!Layouts::moduleOn(a, m)) return levelAfter(a, m - 1, last);
    return nan;
}

void stageMeter(ImDrawList* dl, const ImRect& r, float db) {
    const float s = S();
    PlotFrame(dl, r, PlotKind::Well);
    if (std::isnan(db)) {
        for (float y = r.Min.y + 6.0f * s; y < r.Max.y - 4.0f * s; y += 8.0f * s) dl->AddLine(ImVec2(r.GetCenter().x, y), ImVec2(r.GetCenter().x, y + 3.0f * s), col::textFaint);
    } else {
        const float t = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
        const float y = r.Max.y - 2.0f * s - (r.GetHeight() - 4.0f * s) * t;
        if (t > 0.0f) dl->AddRectFilled(ImVec2(r.Min.x + 2.0f * s, y), ImVec2(r.Max.x - 2.0f * s, r.Max.y - 2.0f * s), db > -3.0f ? col::closed : db > -9.0f ? col::warm : col::open);
    }
    PlotFrameBorder(dl, r, PlotKind::Well);
    if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsWindowHovered()) {
        if (std::isnan(db)) ImGui::SetTooltip("Level after this stage: the engine has no meter tap here yet.");
        else ImGui::SetTooltip("Level after this stage: %.1f dB", db);
    }
}

void caption(ImDrawList* dl, float x0, float x1, float& y, const char* text) {
    const float s = S();
    ImGui::PushFont(fontTiny());
    dl->AddText(ImVec2(x0, y), col::textDim, text);
    y += ImGui::GetFontSize() + 3.0f * s;
    ImGui::PopFont();
    dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), col::borderDark);
    y += 6.0f * s;
}
} // namespace

void Layouts::console(App& a, const ImRect& area, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const float fh = ImGui::GetFrameHeight();
    if (a.opt_.debugOpen == "console-expand" && a.frameNo_ == 2) g.expanded = a.module;

    if (g.expanded >= 0 && g.expanded < kNumModules) {
        // ---- one module at full size
        ImGui::PushID("consolefull");
        ImGui::SetCursorScreenPos(area.Min);
        if (TextButton("BACK TO CONSOLE", Icon::Prev, "Back to all the channel strips (Esc).", 190.0f * s) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g.expanded = -1;
        float x = area.Min.x + 190.0f * s + gap;
        for (int m = 0; m < kNumModules; ++m) {   // jump between modules without going back
            ImGui::PushID(m);
            ImGui::PushFont(fontSmallBold());
            const float w = ImGui::CalcTextSize(moduleName(m)).x + 20.0f * s;
            ImGui::PopFont();
            const ImRect r(ImVec2(x, area.Min.y), ImVec2(x + w, area.Min.y + fh));
            ImGui::SetCursorScreenPos(r.Min);
            if (ImGui::InvisibleButton("##tab", r.GetSize())) g.expanded = m;
            const bool sel = m == g.expanded, hov = ImGui::IsItemHovered();
            const ImU32 mc = moduleColor(m);
            dl->AddRectFilled(r.Min, r.Max, sel ? withAlpha(mc, 60) : hov ? col::fieldHover : col::field, uiRound(4.0f * s));
            dl->AddRect(r.Min, r.Max, sel ? mc : col::border, uiRound(4.0f * s));
            ImGui::PushFont(fontSmallBold());
            dl->AddText(ImVec2(r.Min.x + 10.0f * s, std::floor(r.GetCenter().y - ImGui::GetFontSize() * 0.5f)), sel || moduleOn(a, m) ? mc : col::textDim, moduleName(m));
            ImGui::PopFont();
            ImGui::PopID();
            x += w + 4.0f * s;
        }
        if (g.expanded >= 0) {
            a.module = g.expanded;
            const float meterW = std::floor(112.0f * s);
            a.modulePanel(ImRect(ImVec2(area.Min.x, area.Min.y + fh + gap), ImVec2(area.Max.x - meterW - gap, area.Max.y)));
            meterPair(a, ImRect(ImVec2(area.Max.x - meterW, area.Min.y + fh + gap), area.Max));
        }
        ImGui::PopID();
        return;
    }

    static const VoiceParams d = defaultVoiceParams();
    VoiceParams& p = a.p;
    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    const float meterW = std::floor(10.0f * s), meterGap = std::floor(5.0f * s);
    float weights = 0.0f;
    for (int m = 0; m < kNumModules; ++m) weights += stripWeight(m);
    const float between = meterW + 2 * meterGap;
    const float minW = 1340.0f * s;   // below this the console scrolls sideways

    ImGui::SetCursorScreenPos(area.Min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##console", area.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const float totalW = std::max(area.GetWidth(), minW);
    const float usable = totalW - between * (kNumModules - 1);
    const float h = area.GetHeight() - (totalW > area.GetWidth() ? ImGui::GetStyle().ScrollbarSize + 2.0f * s : 0.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    float x = o.x;
    bool changed = false;

    for (int m = 0; m < kNumModules; ++m) {
        const float w = std::floor(usable * stripWeight(m) / weights);
        const ImRect r(ImVec2(x, o.y), ImVec2(x + w, o.y + h));
        const ImU32 mc = moduleColor(m);
        const bool on = moduleOn(a, m);
        ImGui::PushID(m);
        setAccent(mc);
        cdl->PushClipRect(r.Min, r.Max, true);
        GradRect(cdl, r.Min, r.Max, col::panelHi, col::panelLo, uiRound(5.0f * s));
        cdl->AddRect(r.Min, r.Max, col::border, uiRound(5.0f * s));
        cdl->AddRectFilled(ImVec2(r.Min.x + 1.0f, r.Min.y + 1.0f), ImVec2(r.Max.x - 1.0f, r.Min.y + 4.0f * s), withAlpha(mc, on ? 255 : 80), uiRound(5.0f * s), ImDrawFlags_RoundCornersTop);
        const float pad = std::floor(9.0f * s);
        const float x0 = r.Min.x + pad, x1 = r.Max.x - pad, iw = x1 - x0;
        float y = r.Min.y + 10.0f * s;

        // ---- head: power, name, status, expand
        const float ps = std::floor(24.0f * s);
        float tx = x0;
        if (int32_t* power = modulePower(p, m)) {
            ImGui::SetCursorScreenPos(ImVec2(x0, y));
            changed |= PowerButton("pwr", power, ps, mc);
            tx += ps + 7.0f * s;
        }
        ImGui::PushFont(fontBold());
        cdl->AddText(ImVec2(tx, y - 1.0f * s), on ? mc : col::textDim, moduleName(m));
        ImGui::PopFont();
        char info[64];
        ImU32 ic;
        moduleStatus(a, m, info, sizeof(info), &ic);
        ImGui::PushFont(fontTiny());
        cdl->AddText(ImVec2(tx, y + 15.0f * s), ic, info);
        ImGui::PopFont();
        {
            IconButtonStyle st;
            st.framed = false;
            st.size = std::floor(22.0f * s);
            ImGui::SetCursorScreenPos(ImVec2(x1 - st.size, y));
            char tip[96];
            std::snprintf(tip, sizeof(tip), "Open %s at full size.", moduleTitle(m));
            if (IconButton("##expand", Icon::Plus, tip, st)) {
                g.expanded = m;
                a.module = m;
                a.markDirty();
            }
        }
        y += std::floor(34.0f * s);

        // ---- display
        const float scrH = std::floor(std::clamp(h * 0.2f, 96.0f * s, 140.0f * s));
        moduleScreen(a, m, ImRect(ImVec2(x0, y), ImVec2(x1, y + scrH)), false);
        y += scrH + 8.0f * s;

        // ---- module preset
        if (const int cat = presetCat(m); cat >= 0) {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f * s, 4.0f * s));
            const float bh = ImGui::GetFrameHeight();
            IconButtonStyle st;
            st.size = bh;
            st.enabled = !a.presets_.list(cat).empty();
            ImGui::SetCursorScreenPos(ImVec2(x0, y));
            ImGui::PushFont(fontSmall());
            presetNameBox(a, cat, iw - 2 * (bh + 3.0f * s));
            ImGui::PopFont();
            ImGui::SetCursorScreenPos(ImVec2(x1 - 2 * bh - 3.0f * s, y));
            if (IconButton("##pprev", Icon::Prev, "Previous preset of this module", st)) a.stepPreset(cat, -1);
            ImGui::SetCursorScreenPos(ImVec2(x1 - bh, y));
            if (IconButton("##pnext", Icon::Next, "Next preset of this module", st)) a.stepPreset(cat, +1);
            y += bh + 10.0f * s;
            ImGui::PopStyleVar();
        }

        // ---- knobs
        KnobStyle ks;
        ks.diameter = 32.0f;
        ks.color = mc;
        const int cols = std::max(1, (int)(iw / (58.0f * s)));
        const float cell = std::floor(iw / (float)cols);
        ks.width = cell / s - 2.0f;
        const ImVec2 kz = KnobSize(ks);
        int ki = 0;
        auto knob = [&](const char* id, const char* label, float* v, float lo, float hi, float def, Unit unit, Scale scale, const char* tip) {
            ks.tip = tip;
            ImGui::SetCursorScreenPos(ImVec2(x0 + (ki % cols) * cell, y + (ki / cols) * (kz.y + 4.0f * s)));
            changed |= Knob(id, label, v, lo, hi, def, unit, scale, ks);
            ++ki;
        };
        auto endKnobs = [&] {
            if (ki) y += ((ki + cols - 1) / cols) * (kz.y + 4.0f * s) + 4.0f * s;
            ki = 0;
        };
        auto toggle = [&](const char* label, int32_t* v, const char* tip) {
            ImGui::SetCursorScreenPos(ImVec2(x0, y));
            changed |= Toggle(label, v, tip, iw);
            y += fh + 5.0f * s;
        };

        switch (m) {
        case kModInput: {
            caption(cdl, x0, x1, y, "CHANNEL");
            static const char* const kCh[] = {"L", "R", "L+R"};
            int mode = p.input.channelMode;
            ImGui::SetCursorScreenPos(ImVec2(x0, y));
            if (Segmented("ch", &mode, kCh, 3, iw)) {
                p.input.channelMode = mode;
                changed = true;
            }
            Tip("Which device channel carries your mic.");
            y += fh + 10.0f * s;
            caption(cdl, x0, x1, y, "TRIM");
            knob("gain", "GAIN", &p.input.gainDb, -24, 24, d.input.gainDb, Unit::DbSigned, Scale::Linear, "Level into the chain. Aim for loud speech peaking around -12 dB.");
            endKnobs();
            toggle("Invert", &p.input.invertPolarity, "Flip the polarity of the mic signal.");
            break;
        }
        case kModGate:
            caption(cdl, x0, x1, y, "THRESHOLD");
            knob("thr", "OPEN", &p.gate.thresholdDb, -90, 0, d.gate.thresholdDb, Unit::Db, Scale::Linear, "The gate opens when your voice is louder than this.");
            knob("hyst", "HYST", &p.gate.hysteresisDb, 0, 24, d.gate.hysteresisDb, Unit::Db, Scale::Linear, "How far below OPEN the level must fall before the gate closes.");
            knob("range", "RANGE", &p.gate.rangeDb, -90, 0, d.gate.rangeDb, Unit::Db, Scale::Linear, "How much the mic is turned down while the gate is closed.");
            endKnobs();
            caption(cdl, x0, x1, y, "TIMING");
            knob("att", "ATTACK", &p.gate.attackMs, 0.1f, 50, d.gate.attackMs, Unit::Ms, Scale::Log, "How fast the gate opens.");
            knob("hold", "HOLD", &p.gate.holdMs, 0, 500, d.gate.holdMs, Unit::Ms, Scale::Linear, "How long the gate stays open after you stop.");
            knob("rel", "RELEASE", &p.gate.releaseMs, 5, 2000, d.gate.releaseMs, Unit::Ms, Scale::Log, "How slowly the gate fades out when it closes.");
            endKnobs();
            caption(cdl, x0, x1, y, "SIDECHAIN FILTER");
            toggle("High-pass", &p.gate.sidechainHpEnabled, "The gate ignores rumble and desk thumps below the cutoff when deciding to open.");
            knob("hp", "CUTOFF", &p.gate.sidechainHpHz, 20, 1000, d.gate.sidechainHpHz, Unit::Hz, Scale::Log, "Lows below this don't open the gate.");
            endKnobs();
            break;
        case kModEq: {
            caption(cdl, x0, x1, y, "BANDS");
            const float cw = std::floor(iw / (float)kEqBands);
            a.eqBand = std::clamp(a.eqBand, 0, kEqBands - 1);
            for (int i = 0; i < kEqBands; ++i) {
                const ImRect c(ImVec2(x0 + i * cw, y), ImVec2(x0 + i * cw + cw - 3.0f * s, y + 22.0f * s));
                ImGui::PushID(i);
                ImGui::SetCursorScreenPos(c.Min);
                if (ImGui::InvisibleButton("##b", c.GetSize())) a.eqBand = i;
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    p.eq.bands[i].enabled = !p.eq.bands[i].enabled;
                    changed = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Band %d: click to select, double-click to switch on/off.", i + 1);
                ImGui::PopID();
                const bool bon = p.eq.bands[i].enabled != 0, sel = i == a.eqBand;
                const ImU32 bc = bandColor(i);
                cdl->AddRectFilled(c.Min, c.Max, bon ? withAlpha(bc, sel ? 255 : 150) : col::field, uiRound(3.0f * s));
                cdl->AddRect(c.Min, c.Max, sel ? col::white : withAlpha(bc, bon ? 255 : 90), uiRound(3.0f * s));
                char n[4];
                std::snprintf(n, sizeof(n), "%d", i + 1);
                ImGui::PushFont(fontTiny());
                cdl->AddText(ImVec2(std::floor(c.GetCenter().x - ImGui::CalcTextSize(n).x * 0.5f), std::floor(c.GetCenter().y - ImGui::GetFontSize() * 0.5f)), bon ? col::onAccent : col::textDim, n);
                ImGui::PopFont();
            }
            y += 30.0f * s;
            EqBand& b = p.eq.bands[a.eqBand];
            const ImU32 bc = bandColor(a.eqBand);
            static const char* const kTypes[] = {"Bell", "Low shelf", "High shelf", "Low cut", "High cut", "Notch"};
            const int type = std::clamp((int)b.type, 0, (int)EqType::Count - 1);
            ImGui::SetCursorScreenPos(ImVec2(x0, y));
            changed |= PowerButton("##bon", &b.enabled, fh, bc);
            ImGui::SetCursorScreenPos(ImVec2(x0 + fh + 6.0f * s, y));
            if (ComboBegin("##type", kTypes[type], iw - fh - 6.0f * s)) {
                for (int t = 0; t < (int)EqType::Count; ++t)
                    if (ImGui::Selectable(kTypes[t], t == type)) {
                        b.type = t;
                        changed = true;
                    }
                ImGui::EndCombo();
            }
            y += fh + 8.0f * s;
            ks.color = bc;
            const bool cut = type == (int)EqType::LowCut || type == (int)EqType::HighCut;
            knob("f", "FREQ", &b.freq, 20, 20000, 1000, Unit::Hz, Scale::Log, "Where this band works.");
            ImGui::BeginDisabled(cut || type == (int)EqType::Notch);
            knob("g", "GAIN", &b.gainDb, -24, 24, 0, Unit::DbSigned, Scale::Linear, "Boost (+) or cut (-).");
            ImGui::EndDisabled();
            ImGui::BeginDisabled(cut);
            knob("q", "Q", &b.q, 0.1f, 18, 0.707f, Unit::Q, Scale::Log, "Width: low Q = broad, high Q = narrow.");
            ImGui::EndDisabled();
            endKnobs();
            ks.color = mc;
            caption(cdl, x0, x1, y, "OUTPUT");
            knob("eqout", "EQ GAIN", &p.eq.outputDb, -24, 24, d.eq.outputDb, Unit::DbSigned, Scale::Linear, "Level after the EQ.");
            endKnobs();
            break;
        }
        case kModComp:
            caption(cdl, x0, x1, y, "COMPRESSOR  ·  TURNS LOUD PARTS DOWN");
            knob("thr", "THRESH", &p.comp.thresholdDb, -60, 0, d.comp.thresholdDb, Unit::Db, Scale::Linear, "Levels above this get turned down.");
            knob("ratio", "RATIO", &p.comp.ratio, 1, 20, d.comp.ratio, Unit::Ratio, Scale::Log, "How strongly levels above the threshold are reduced.");
            knob("knee", "KNEE", &p.comp.kneeDb, 0, 24, d.comp.kneeDb, Unit::Db, Scale::Linear, "How gradually compression sets in around the threshold.");
            knob("att", "ATTACK", &p.comp.attackMs, 0.1f, 100, d.comp.attackMs, Unit::Ms, Scale::Log, "How fast the gain comes down.");
            knob("rel", "RELEASE", &p.comp.releaseMs, 10, 1000, d.comp.releaseMs, Unit::Ms, Scale::Log, "How fast the gain recovers.");
            knob("det", "DETECTOR", &p.comp.detectorMs, 1, 200, d.comp.detectorMs, Unit::Ms, Scale::Log, "Level detector smoothing: larger = smoother, slower.");
            ImGui::BeginDisabled(p.comp.autoMakeup != 0);
            knob("mk", "MAKEUP", &p.comp.makeupDb, -12, 24, d.comp.makeupDb, Unit::DbSigned, Scale::Linear, "Extra gain after compression.");
            ImGui::EndDisabled();
            knob("mix", "MIX", &p.comp.mix, 0, 1, d.comp.mix, Unit::Percent, Scale::Linear, "Blend of compressed and uncompressed signal.");
            endKnobs();
            toggle("Auto makeup", &p.comp.autoMakeup, "Makes up the level the compressor takes away, automatically.");
            caption(cdl, x0, x1, y, "LEVELER  ·  LIFTS QUIET SPEECH");
            toggle("Leveler", &p.comp.upEnabled, "Lifts quiet speech toward TARGET, and turns down what is below FLOOR.");
            ImGui::BeginDisabled(p.comp.upEnabled == 0);
            knob("ut", "TARGET", &p.comp.upThresholdDb, -60, -6, d.comp.upThresholdDb, Unit::Db, Scale::Linear, "Speech below this is lifted toward it.");
            knob("ur", "RATIO", &p.comp.upRatio, 1, 8, d.comp.upRatio, Unit::Ratio, Scale::Log, "2:1 halves the distance to TARGET.");
            knob("ub", "MAX BOOST", &p.comp.maxBoostDb, 0, 24, d.comp.maxBoostDb, Unit::Db, Scale::Linear, "The most the leveler may add.");
            knob("uf", "FLOOR", &p.comp.floorDb, -80, -20, d.comp.floorDb, Unit::Db, Scale::Linear, "Below this nothing is boosted (background noise stays where it is).");
            knob("br", "BELOW", &p.comp.belowRatio, 1, 8, d.comp.belowRatio, Unit::Ratio, Scale::Log, "How strongly sounds below FLOOR are turned down (1:1 = off).");
            knob("bc", "CUT", &p.comp.belowRangeDb, 0, 40, d.comp.belowRangeDb, Unit::Db, Scale::Linear, "The most that sounds below FLOOR are turned down.");
            ImGui::EndDisabled();
            endKnobs();
            break;
        case kModColor: {
            a.satBand = std::clamp(a.satBand, 0, std::max(0, p.sat.numBands - 1));
            SatBand& b = p.sat.bands[a.satBand];
            char t[32];
            std::snprintf(t, sizeof(t), "BAND %d OF %d", a.satBand + 1, (int)p.sat.numBands);
            caption(cdl, x0, x1, y, t);
            if (p.sat.numBands > 1) {
                IconButtonStyle st;
                st.size = fh;
                ImGui::SetCursorScreenPos(ImVec2(x0, y));
                if (IconButton("##bprev", Icon::Prev, "Previous band", st)) a.satBand = (a.satBand + p.sat.numBands - 1) % p.sat.numBands;
                ImGui::SetCursorScreenPos(ImVec2(x0 + fh + 4.0f * s, y));
                if (IconButton("##bnext", Icon::Next, "Next band", st)) a.satBand = (a.satBand + 1) % p.sat.numBands;
                ImGui::SetCursorScreenPos(ImVec2(x0 + 2 * fh + 10.0f * s, y));
                changed |= Toggle("Band on", &b.enabled, "A band that is off passes clean.", iw - 2 * fh - 10.0f * s);
                y += fh + 8.0f * s;
            }
            knob("drive", "DRIVE", &b.driveDb, 0, 36, d.sat.bands[0].driveDb, Unit::Db, Scale::Linear, "Pushes this band into its saturation style.");
            knob("bias", "BIAS", &b.bias, -1, 1, 0, Unit::Bipolar, Scale::Linear, "Asymmetry: adds even harmonics.");
            knob("tone", "TONE", &b.tone, -1, 1, 0, Unit::Bipolar, Scale::Linear, "Tilt after the shaper: dark to bright.");
            knob("bmix", "BAND MIX", &b.mix, 0, 1, 1, Unit::Percent, Scale::Linear, "Blend of this band's driven and clean signal.");
            knob("blev", "LEVEL", &b.outputDb, -24, 24, 0, Unit::DbSigned, Scale::Linear, "This band's level after the shaper.");
            endKnobs();
            caption(cdl, x0, x1, y, "ALL BANDS");
            knob("mix", "MIX", &p.sat.mix, 0, 1, d.sat.mix, Unit::Percent, Scale::Linear, "Blend of the driven and the clean signal.");
            ImGui::BeginDisabled(p.sat.autoGain != 0);
            knob("out", "OUTPUT", &p.sat.outputDb, -24, 24, d.sat.outputDb, Unit::DbSigned, Scale::Linear, "Level after the module.");
            ImGui::EndDisabled();
            endKnobs();
            toggle("Auto gain", &p.sat.autoGain, "Keeps the loudness the same as you add drive.");
            ImGui::PushFont(fontTiny());
            ImGui::PushStyleColor(ImGuiCol_Text, toVec4(col::textDim));
            ImGui::SetCursorScreenPos(ImVec2(x0, y + 2.0f * s));
            ImGui::PushTextWrapPos(x1);
            ImGui::TextUnformatted("Style, bands, crossovers and modulation: open the full view.");
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::PopFont();
            break;
        }
        case kModOutput:
            caption(cdl, x0, x1, y, "MASTER");
            knob("gain", "GAIN", &p.output.gainDb, -24, 12, d.output.gainDb, Unit::DbSigned, Scale::Linear, "Final level. Aim for peaks around -6 dB.");
            endKnobs();
            toggle("Soft clip", &p.output.softClip, "Rounds off peaks just under 0 dB instead of clipping hard.");
            break;
        default: {   // modules without a strip layout of their own: their key controls
            KeyKnob kn[3];
            const int nk = keyKnobs(a, m, kn);
            if (nk) caption(cdl, x0, x1, y, "AMOUNT");
            for (int k = 0; k < nk; ++k) knob(kn[k].id, kn[k].label, kn[k].v, kn[k].vmin, kn[k].vmax, kn[k].def, kn[k].unit, kn[k].scale, kn[k].tip);
            endKnobs();
            break;
        }
        }
        cdl->PopClipRect();
        ImGui::PopID();
        x += w;
        if (m + 1 < kNumModules) {
            stageMeter(cdl, ImRect(ImVec2(x + meterGap, o.y + 6.0f * s), ImVec2(x + meterGap + meterW, o.y + h - 6.0f * s)), levelAfter(a, m, last));
            x += between;
        }
    }
    setAccent(col::accent);
    ImGui::SetCursorScreenPos(ImVec2(o.x + totalW - 1.0f, o.y));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
    if (changed) a.commit();
    (void)dl;
}

} // namespace gib::ui
