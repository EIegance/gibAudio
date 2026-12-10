// gibAudio - layout concept 2: simple mode.
//
// A second face for the same engine: before/after waveform with plain-language status, four
// macro knobs plus VOLUME, the chain presets as "voices", and the chain strip "under the
// hood". SIMPLE / DETAILS switches to the classic view.
//
// THE MACROS ARE OFFSETS ON TOP OF THE LOADED VOICE. Each knob runs from -100 to +100 and
// rests at 0, where the sound is exactly what the voice (or the DETAILS view) set up:
//
//   CLEAN     gate OPEN threshold +8 dB and RANGE 20 dB deeper at +100 (the reverse at -100);
//             above 0 it also switches AI Denoise on and raises its STRENGTH toward 100 %.
//   PRESENCE  a high shelf at 4.5 kHz, +-6 dB, and a bell at 300 Hz, -+3 dB (mud).
//   PUNCH     compressor THRESHOLD 10 dB lower and RATIO doubled at +100 (halved at -100);
//             above 0 the compressor is switched on.
//   WARMTH    a low shelf at 160 Hz, +-5 dB; above 0 Drive is switched on and its first
//             band's DRIVE raised by up to 10 dB.
//   VOLUME    is not a macro: it is the Output GAIN itself.
//
// The EQ parts use bands the voice leaves free (PRESENCE shelf, WARMTH shelf, then the
// PRESENCE bell); with no free band that part is skipped and the card says so. Any change
// made elsewhere (loading a voice, undo, an edit in DETAILS, a module's power switch)
// becomes the new starting point and the four knobs return to 0; the sound does not jump.
// The knob positions are not saved: after a restart the sound is the same and they read 0.
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gib::ui {

namespace {
float S() { return ImGui::GetFontSize() / 15.0f; }

enum { kClean = 0, kPresence, kPunch, kWarmth, kMacros };

struct SimpleState {
    bool details = false;
    bool init = false;
    VoiceParams base;      // the voice the knobs are offsets from
    VoiceParams applied;   // what the knobs last wrote (to notice outside changes)
    float x[kMacros] = {0, 0, 0, 0};   // -1..1
    bool eqFull[kMacros] = {};
} g;

VoiceParams applyMacros(const VoiceParams& b, const float x[kMacros], bool eqFull[kMacros]) {
    VoiceParams q = b;
    for (int i = 0; i < kMacros; ++i) eqFull[i] = false;
    int freeBand[3], nFree = 0;
    for (int i = 0; i < kEqBands && nFree < 3; ++i)
        if (!b.eq.bands[i].enabled) freeBand[nFree++] = i;
    int used = 0;
    auto eqBand = [&](int macro, EqType type, float freq, float gain, float qv) {
        if (std::fabs(gain) < 0.05f) return;
        if (used >= nFree) {
            eqFull[macro] = true;
            return;
        }
        EqBand& e = q.eq.bands[freeBand[used++]];
        e.enabled = 1;
        e.type = (int32_t)type;
        e.freq = freq;
        e.gainDb = gain;
        e.q = qv;
        q.eq.enabled = 1;
    };
    // CLEAN
    {
        const float c = x[kClean];
        q.gate.thresholdDb = std::clamp(b.gate.thresholdDb + 8.0f * c, -90.0f, 0.0f);
        q.gate.rangeDb = std::clamp(b.gate.rangeDb - 20.0f * c, -90.0f, 0.0f);
        if (c > 0.02f) {
            const float s0 = b.ai.enabled ? b.ai.strength : 0.0f;
            q.ai.enabled = 1;
            q.ai.strength = std::clamp(s0 + c * (1.0f - s0), 0.0f, 1.0f);
        }
    }
    // PUNCH
    {
        const float c = x[kPunch];
        q.comp.thresholdDb = std::clamp(b.comp.thresholdDb - 10.0f * c, -60.0f, 0.0f);
        q.comp.ratio = std::clamp(b.comp.ratio * std::pow(2.0f, c), 1.0f, 20.0f);
        if (c > 0.02f) q.comp.enabled = 1;
    }
    // EQ parts, in the order they claim free bands
    eqBand(kPresence, EqType::HighShelf, 4500.0f, 6.0f * x[kPresence], 0.707f);
    eqBand(kWarmth, EqType::LowShelf, 160.0f, 5.0f * x[kWarmth], 0.707f);
    eqBand(kPresence, EqType::Bell, 300.0f, -3.0f * x[kPresence], 1.0f);
    // WARMTH: a little drive
    if (x[kWarmth] > 0.02f) {
        const float d0 = b.sat.enabled ? b.sat.bands[0].driveDb : 0.0f;
        q.sat.enabled = 1;
        q.sat.bands[0].driveDb = std::clamp(d0 + 10.0f * x[kWarmth], 0.0f, 36.0f);
    }
    return q;
}

void tag(ImDrawList* dl, float& x, float y, int module) {
    const float s = S();
    ImGui::PushFont(fontTiny());
    const char* name = moduleName(module);
    const float w = ImGui::CalcTextSize(name).x + 22.0f * s, h = ImGui::GetFontSize() + 6.0f * s;
    const ImU32 mc = moduleColor(module);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), withAlpha(mc, 150), h * 0.5f);
    dl->AddCircleFilled(ImVec2(x + 9.0f * s, y + h * 0.5f), 3.0f * s, mc, 10);
    dl->AddText(ImVec2(x + 16.0f * s, y + 3.0f * s), col::text, name);
    ImGui::PopFont();
    x += w + 5.0f * s;
}
} // namespace

// The classic mic page (chain strip, module view, meters) in any rect.
void Layouts::classicMic(App& a, const ImRect& body) {
    const float s = S();
    const float gap = std::floor(8.0f * s);
    const float meterW = std::floor(112.0f * s), chainH = std::floor(60.0f * s);
    const float cw = body.GetWidth() - meterW - gap;
    ImGui::SetCursorScreenPos(body.Min);
    ImGui::BeginChild("##chain", ImVec2(cw, chainH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    a.chainStrip(chainH);
    ImGui::EndChild();
    a.modulePanel(ImRect(ImVec2(body.Min.x, body.Min.y + chainH + gap), ImVec2(body.Min.x + cw, body.Max.y)));
    meterPair(a, ImRect(ImVec2(body.Max.x - meterW, body.Min.y), body.Max));
}

void Layouts::simple(App& a, const ImRect& area, float dt) {
    (void)dt;
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const float fh = ImGui::GetFrameHeight();
    VoiceParams& p = a.p;
    if (a.opt_.debugOpen == "simple-details" && a.frameNo_ == 2) g.details = true;
    if (a.opt_.debugOpen == "simple-knobs" && a.frameNo_ == 3) {
        g.x[kClean] = 0.6f, g.x[kPresence] = 0.45f, g.x[kPunch] = 0.7f, g.x[kWarmth] = 0.25f;
        p = g.applied = applyMacros(g.base, g.x, g.eqFull);
        a.commit();
    }

    // Anything changed elsewhere is the new starting point; the knobs go back to 0.
    if (!g.init || std::memcmp(&p, &g.applied, sizeof(p)) != 0) {
        g.base = g.applied = p;
        for (float& v : g.x) v = 0.0f;
        for (bool& f : g.eqFull) f = false;
        g.init = true;
    }

    ImGui::PushID("simple");
    // ---- SIMPLE | DETAILS
    static const char* const kModes[] = {"SIMPLE", "DETAILS"};
    int mode = g.details ? 1 : 0;
    const float segW = std::floor(220.0f * s);
    ImGui::SetCursorScreenPos(area.Min);
    if (Segmented("##mode", &mode, kModes, 2, segW)) g.details = mode == 1;
    ImGui::PushFont(fontSmall());
    dl->AddText(ImVec2(area.Min.x + segW + 14.0f * s, std::floor(area.Min.y + (fh - ImGui::GetFontSize()) * 0.5f)), col::textDim,
                g.details ? "Every module and every knob. What you change here becomes the new starting point of the SIMPLE knobs."
                          : "Pick a voice, then turn the knobs. They are offsets: at 0 you hear the voice as it was made.");
    ImGui::PopFont();
    const ImRect body(ImVec2(area.Min.x, area.Min.y + fh + gap), area.Max);
    if (g.details) {
        classicMic(a, body);
        ImGui::PopID();
        return;
    }

    const HistoryEntry last = a.histCount() ? a.histAt(a.histCount() - 1) : HistoryEntry{};
    const float meterW = std::floor(112.0f * s);
    meterPair(a, ImRect(ImVec2(body.Max.x - meterW, body.Min.y), body.Max));
    const ImRect main(body.Min, ImVec2(body.Max.x - meterW - gap, body.Max.y));
    const float hoodH = std::floor(60.0f * s);
    const float voicesH = std::floor(PanelHeaderH() + 74.0f * s + 14.0f * s);
    const float voiceH = std::floor(std::clamp(main.GetHeight() * 0.27f, 150.0f * s, 210.0f * s));
    const ImRect voice(main.Min, ImVec2(main.Max.x, main.Min.y + voiceH));
    const ImRect hood(ImVec2(main.Min.x, main.Max.y - hoodH), main.Max);
    const ImRect voices(ImVec2(main.Min.x, hood.Min.y - gap - voicesH), ImVec2(main.Max.x, hood.Min.y - gap));
    const ImRect shape(ImVec2(main.Min.x, voice.Max.y + gap), ImVec2(main.Max.x, voices.Min.y - gap));

    // ================================================================ YOUR VOICE
    {
        ImGui::PushID("voice");
        const ImRect r = Panel(dl, voice, "YOUR VOICE  ·  BEFORE AND AFTER");
        const float listW = std::floor(std::min(330.0f * s, r.GetWidth() * 0.3f));
        const ImRect scopes(r.Min, ImVec2(r.Max.x - listW - 14.0f * s, r.Max.y));
        const float hh = std::floor((scopes.GetHeight() - 5.0f * s) * 0.5f);
        moduleScreen(a, kModInput, ImRect(scopes.Min, ImVec2(scopes.Max.x, scopes.Min.y + hh)), false);
        moduleScreen(a, kModOutput, ImRect(ImVec2(scopes.Min.x, scopes.Max.y - hh), scopes.Max), false);
        // plain-language status
        const float lx = r.Max.x - listW;
        const float btnY = r.Max.y - fh;
        const float rowH = std::floor(std::min(30.0f * s, (btnY - 4.0f * s - r.Min.y) / 4.0f));
        float y = r.Min.y;
        auto row = [&](ImU32 dot, const char* text, const char* value, ImU32 vc) {
            const float cy = y + rowH * 0.5f;
            dl->AddCircleFilled(ImVec2(lx + 5.0f * s, cy), 4.0f * s, dot, 12);
            dl->AddText(ImVec2(lx + 18.0f * s, std::floor(cy - ImGui::GetFontSize() * 0.5f)), col::text, text);
            ImGui::PushFont(fontBold());
            dl->AddText(ImVec2(r.Max.x - ImGui::CalcTextSize(value).x, std::floor(cy - ImGui::GetFontSize() * 0.5f)), vc, value);
            ImGui::PopFont();
            dl->AddLine(ImVec2(lx, y + rowH - 0.5f), ImVec2(r.Max.x, y + rowH - 0.5f), col::borderDark);
            y += rowH;
        };
        char v[32];
        const bool bypassed = p.bypassAll != 0;
        std::snprintf(v, sizeof(v), "%s", moduleOn(a, kModAi) ? "ON" : "off");
        row(moduleColor(kModAi), "Changing noise removed (AI)", v, moduleOn(a, kModAi) ? moduleColor(kModAi) : col::textDim);
        const bool gateOn = moduleOn(a, kModGate), open = (last.flags & 1) != 0;
        row(moduleColor(kModGate), "Mic opens when you talk", !gateOn ? "off" : open ? "OPEN" : "CLOSED", !gateOn ? col::textDim : open ? col::open : col::closed);
        std::snprintf(v, sizeof(v), "%.1f dB", bypassed ? 0.0f : last.compGrDb);
        row(moduleColor(kModComp), "Loud moments tamed", moduleOn(a, kModComp) ? v : "off", moduleOn(a, kModComp) && last.compGrDb < -0.05f ? col::warm : col::textDim);
        if (a.outHold > -99.0f) std::snprintf(v, sizeof(v), "%.1f dB", -a.outHold);
        else std::snprintf(v, sizeof(v), "-");
        row(moduleColor(kModOutput), "Headroom before clipping", v, a.outHold > -1.0f ? col::closed : col::open);
        // hold to hear before, mute
        const float muteW = std::floor(96.0f * s);
        ImGui::SetCursorScreenPos(ImVec2(lx, btnY));
        TextButton("Hold to hear BEFORE", Icon::None, "While you hold this, the chain is bypassed for everyone: you and they hear the raw mic.", listW - muteW - 6.0f * s);
        a.setAudition(ImGui::IsItemActive());
        ImGui::SetCursorScreenPos(ImVec2(r.Max.x - muteW, btnY));
        if (TextButton(a.muted() ? "MUTED" : "MUTE", Icon::None, a.muted() ? "Muted: nothing leaves gibAudio. Click to unmute." : "Mute your mic at gibAudio's output (until you unmute or quit; not saved).", muteW,
                       a.muted()))
            a.setMuted(!a.muted());
        ImGui::PopID();
    }

    // ================================================================ SHAPE YOUR SOUND
    {
        ImGui::PushID("shape");
        const ImRect r = Panel(dl, shape, "SHAPE YOUR SOUND  ·  FOUR KNOBS DRIVE THE WHOLE CHAIN");
        struct Card {
            const char* name;
            const char* text;
            const char* hint;
            int modules[3];
            const char* tip;
        };
        static const Card kCards[kMacros + 1] = {
            {"CLEAN", "Removes fan, PC and keyboard noise between and under your words.", "more = quieter room", {kModGate, kModAi, -1},
             "Gate threshold and depth; above 0 it also switches AI Denoise on (adds about 30 ms of delay)."},
            {"PRESENCE", "Cuts mud and brings out consonants so every word is easy to understand.", "more = clearer, brighter", {kModEq, -1, -1},
             "A high shelf at 4.5 kHz and a small cut at 300 Hz, in EQ bands the voice leaves free."},
            {"PUNCH", "Evens out quiet and loud speech so you never drop out or blast anyone.", "more = steadier, louder", {kModComp, -1, -1},
             "Compressor threshold and ratio; above 0 the compressor is switched on."},
            {"WARMTH", "Adds body and a little drive, for thin mics and late-night voices.", "more = fuller, rounder", {kModEq, kModColor, -1},
             "A low shelf at 160 Hz; above 0 it also switches Drive on and adds drive."},
            {"VOLUME", "How loud you are for everyone else. The soft clip keeps peaks safe.", "", {kModOutput, -1, -1}, "The Output GAIN itself."},
        };
        static const ImU32 kNoColor = 0;
        (void)kNoColor;
        const int n = kMacros + 1;
        const float cw = std::floor((r.GetWidth() - gap * (n - 1)) / n);
        bool macroChanged = false;
        for (int i = 0; i < n; ++i) {
            const Card& c = kCards[i];
            const ImRect cr(ImVec2(r.Min.x + i * (cw + gap), r.Min.y), ImVec2(r.Min.x + i * (cw + gap) + cw, r.Max.y));
            const ImU32 mc = moduleColor(c.modules[i == kWarmth ? 1 : 0]);
            ImGui::PushID(i);
            dl->AddRectFilled(cr.Min, cr.Max, col::field, uiRound(6.0f * s));
            dl->AddRect(cr.Min, cr.Max, col::border, uiRound(6.0f * s));
            float y = cr.Min.y + 10.0f * s;
            ImGui::PushFont(fontBold());
            {
                float tw = 0.0f;
                for (const char* ch = c.name; *ch; ++ch) tw += ImGui::CalcTextSize(ch, ch + 1).x + 2.0f * s;
                float tx = std::floor(cr.GetCenter().x - tw * 0.5f);
                for (const char* ch = c.name; *ch; ++ch) {
                    dl->AddText(ImVec2(tx, y), mc, ch, ch + 1);
                    tx += ImGui::CalcTextSize(ch, ch + 1).x + 2.0f * s;
                }
            }
            y += ImGui::GetFontSize() + 5.0f * s;
            ImGui::PopFont();
            const bool roomy = cr.GetHeight() > 215.0f * s;
            if (roomy) {
                ImGui::PushFont(fontSmall());
                ImGui::PushStyleColor(ImGuiCol_Text, toVec4(col::textDim));
                ImGui::SetCursorScreenPos(ImVec2(cr.Min.x + 12.0f * s, y));
                ImGui::PushTextWrapPos(cr.Max.x - 12.0f * s);
                ImGui::TextUnformatted(c.text);
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                ImGui::PopFont();
                y += 2 * ImGui::GetFontSize() + 2.0f * s;
            }
            // the knob, as large as the card allows
            ImGui::PushFont(fontTiny());
            const float tagsH = ImGui::GetFontSize() + 6.0f * s + 10.0f * s;
            ImGui::PopFont();
            KnobStyle ks;
            ks.color = mc;
            ks.tip = c.tip;
            const float availH = cr.Max.y - tagsH - y;
            ks.diameter = std::clamp((availH - 46.0f * s) / s, 40.0f, 86.0f);
            ks.width = std::min(cw / s - 16.0f, ks.diameter + 60.0f);
            const ImVec2 kz = KnobSize(ks);
            setAccent(mc);
            ImGui::SetCursorScreenPos(ImVec2(std::floor(cr.GetCenter().x - kz.x * 0.5f), std::floor(y + std::max(0.0f, (availH - kz.y) * 0.5f))));
            if (i < kMacros) macroChanged |= Knob("##m", c.hint, &g.x[i], -1.0f, 1.0f, 0.0f, Unit::Bipolar, Scale::Linear, ks);
            else if (Knob("##vol", "OUTPUT GAIN", &p.output.gainDb, -24.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, ks)) {
                g.base.output.gainDb = g.applied.output.gainDb = p.output.gainDb;   // not a macro: the knobs stay where they are
                a.commit();
            }
            setAccent(col::accent);
            // which modules this knob drives
            {
                float tw = 0.0f;
                ImGui::PushFont(fontTiny());
                for (int k = 0; k < 3 && c.modules[k] >= 0; ++k) tw += ImGui::CalcTextSize(moduleName(c.modules[k])).x + 27.0f * s;
                ImGui::PopFont();
                float tx = std::floor(cr.GetCenter().x - (tw - 5.0f * s) * 0.5f);
                const float ty = cr.Max.y - tagsH;
                for (int k = 0; k < 3 && c.modules[k] >= 0; ++k) tag(dl, tx, ty, c.modules[k]);
                if (i < kMacros && g.eqFull[i]) {
                    ImGui::PushFont(fontTiny());
                    const char* t = "EQ is full: tone part skipped";
                    dl->AddText(ImVec2(std::floor(cr.GetCenter().x - ImGui::CalcTextSize(t).x * 0.5f), ty - ImGui::GetFontSize() - 3.0f * s), col::warm, t);
                    ImGui::PopFont();
                }
            }
            ImGui::PopID();
        }
        if (macroChanged) {
            p = g.applied = applyMacros(g.base, g.x, g.eqFull);
            a.commit();
        }
        ImGui::PopID();
    }

    // ================================================================ START FROM A VOICE
    {
        ImGui::PushID("voices");
        const ImRect r = Panel(dl, voices, "START FROM A VOICE  ·  PICK THE CLOSEST, THEN TURN THE KNOBS");
        const auto& list = a.presets_.list(kCatChain);
        const float allW = std::floor(170.0f * s);
        const float minTile = 150.0f * s;
        const int fit = std::max(1, (int)((r.GetWidth() - allW - gap) / (minTile + gap)));
        const int count = std::min(fit, (int)list.size());
        const float tw = count ? std::floor((r.GetWidth() - allW - gap * (float)count) / (float)count) : 0.0f;
        // the active voice is always among the tiles
        int first = 0;
        const int cur = a.presetIndex_[kCatChain] < (int)list.size() ? a.presetIndex_[kCatChain] : -1;
        if (cur >= count) first = cur - count + 1;
        for (int k = 0; k < count; ++k) {
            const int i = first + k;
            const Preset& pr = list[(size_t)i];
            const ImRect t(ImVec2(r.Min.x + k * (tw + gap), r.Min.y), ImVec2(r.Min.x + k * (tw + gap) + tw, r.Max.y));
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(t.Min);
            if (ImGui::InvisibleButton("##tile", t.GetSize())) a.loadPreset(kCatChain, i);
            const bool hov = ImGui::IsItemHovered();
            const bool sel = i == cur && a.sel_.name[kCatChain][0];
            dl->AddRectFilled(t.Min, t.Max, sel ? accent(46) : hov ? col::fieldHover : col::field, uiRound(5.0f * s));
            dl->AddRect(t.Min, t.Max, sel ? accent() : hov ? accent(150) : col::border, uiRound(5.0f * s), 0, sel ? 1.6f * s : 1.0f);
            dl->PushClipRect(t.Min, ImVec2(t.Max.x - 6.0f * s, t.Max.y), true);
            ImGui::PushFont(fontBold());
            dl->AddText(ImVec2(t.Min.x + 10.0f * s, t.Min.y + 8.0f * s), sel ? accent() : col::text, pr.name.c_str());
            const float ny = t.Min.y + 8.0f * s + ImGui::GetFontSize() + 4.0f * s;
            ImGui::PopFont();
            dl->PopClipRect();
            ImGui::PushFont(fontSmall());
            ImGui::PushClipRect(t.Min, ImVec2(t.Max.x - 4.0f * s, t.Max.y - 4.0f * s), true);
            ImGui::PushStyleColor(ImGuiCol_Text, toVec4(col::textDim));
            ImGui::SetCursorScreenPos(ImVec2(t.Min.x + 10.0f * s, ny));
            ImGui::PushTextWrapPos(t.Max.x - 8.0f * s);
            ImGui::TextUnformatted(pr.description.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::PopClipRect();
            ImGui::PopFont();
            if (sel && a.presetModified_[kCatChain]) {
                ImGui::PushFont(fontTiny());
                dl->AddText(ImVec2(t.Max.x - ImGui::CalcTextSize("EDITED").x - 8.0f * s, t.Max.y - ImGui::GetFontSize() - 5.0f * s), accent(), "EDITED");
                ImGui::PopFont();
            }
            ImGui::PopID();
        }
        // all voices: the normal preset browser, and save
        {
            const float x = r.Max.x - allW;
            ImGui::PushFont(fontTiny());
            char t[48];
            std::snprintf(t, sizeof(t), "ALL %d VOICES", (int)list.size());
            dl->AddText(ImVec2(x, r.Min.y), col::textDim, t);
            const float y = r.Min.y + ImGui::GetFontSize() + 5.0f * s;
            ImGui::PopFont();
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            presetNameBox(a, kCatChain, allW);
            ImGui::SetCursorScreenPos(ImVec2(x, y + fh + 6.0f * s));
            if (TextButton("Save as a voice...", Icon::Save, "Save the sound you have now (the knobs baked in) as one of your voices.", allW)) openSavePreset(a, kCatChain);
        }
        ImGui::PopID();
    }

    // ================================================================ UNDER THE HOOD
    {
        const float btnW = std::floor(150.0f * s);
        ImGui::SetCursorScreenPos(hood.Min);
        ImGui::BeginChild("##hood", ImVec2(hood.GetWidth() - btnW - gap, hoodH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        a.chainStrip(hoodH);
        ImGui::EndChild();
        ImGui::SetCursorScreenPos(ImVec2(hood.Max.x - btnW, std::floor(hood.GetCenter().y - fh * 0.5f)));
        if (TextButton("Show details", Icon::Next, "Under the hood: every module and every knob.", btnW, true)) g.details = true;
    }
    ImGui::PopID();
}

} // namespace gib::ui
