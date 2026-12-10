#include "ui/Widgets.h"
#include "ui/Theme.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gib::ui {

namespace {
constexpr float kPiF = 3.14159265f;

float toNorm(float v, float mn, float mx, Scale s) {
    if (s == Scale::Log) return std::log(std::max(v, mn) / mn) / std::log(mx / mn);
    return (v - mn) / (mx - mn);
}
float fromNorm(float t, float mn, float mx, Scale s) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (s == Scale::Log) return mn * std::pow(mx / mn, t);
    return mn + t * (mx - mn);
}
float dpi() { return ImGui::GetFontSize() / 15.0f; }
} // namespace

bool Knob(const char* id, const char* label, float* v, float vmin, float vmax, float def, const char* fmt,
          Scale scale, ImU32 color) {
    if (!color) color = col::accent;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float s = dpi();
    const float w = 68.0f * s;
    const float lineH = ImGui::GetTextLineHeight();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(w, w * 0.82f + lineH * 2.0f);

    ImGui::PushID(id);
    ImGui::InvisibleButton("##knob", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    bool changed = false;
    float t = toNorm(*v, vmin, vmax, scale);

    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const float speed = io.KeyShift ? 0.0008f : 0.004f;
        t = std::clamp(t - io.MouseDelta.y * speed, 0.0f, 1.0f);
        *v = fromNorm(t, vmin, vmax, scale);
        changed = io.MouseDelta.y != 0.0f;
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *v = def;
        changed = true;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        t = std::clamp(t + io.MouseWheel * (io.KeyShift ? 0.004f : 0.02f), 0.0f, 1.0f);
        *v = fromNorm(t, vmin, vmax, scale);
        changed = true;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("edit");
    if (ImGui::BeginPopup("edit")) {
        ImGui::TextDisabled("%s", label);
        ImGui::SetNextItemWidth(110 * s);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        float tmp = *v;
        if (ImGui::InputFloat("##val", &tmp, 0, 0, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
            *v = std::clamp(tmp, vmin, vmax);
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    t = toNorm(*v, vmin, vmax, scale);

    // ---- draw
    const ImVec2 c(pos.x + w * 0.5f, pos.y + w * 0.42f);
    const float r = w * 0.34f;
    const float a0 = 0.75f * kPiF, a1 = 2.25f * kPiF;
    const float thick = 4.0f * s;
    dl->PathArcTo(c, r, a0, a1, 40);
    dl->PathStroke(col::panel2, 0, thick);
    const bool bipolar = scale == Scale::Linear && vmin < 0.0f && vmax > 0.0f;
    const float tz = bipolar ? toNorm(0.0f, vmin, vmax, scale) : 0.0f;
    const float va = a0 + t * (a1 - a0), za = a0 + tz * (a1 - a0);
    if (std::fabs(va - za) > 0.01f) {
        dl->PathArcTo(c, r, std::min(va, za), std::max(va, za), 40);
        dl->PathStroke(color, 0, thick);
    }
    const ImU32 body = active ? IM_COL32(52, 58, 70, 255) : hovered ? IM_COL32(44, 50, 60, 255) : IM_COL32(36, 41, 50, 255);
    dl->AddCircleFilled(c, r - thick * 1.6f, body, 32);
    dl->AddCircle(c, r - thick * 1.6f, IM_COL32(255, 255, 255, 18), 32, 1.0f);
    const ImVec2 dir(std::cos(va), std::sin(va));
    dl->AddLine(ImVec2(c.x + dir.x * r * 0.25f, c.y + dir.y * r * 0.25f),
                ImVec2(c.x + dir.x * (r - thick * 2.2f), c.y + dir.y * (r - thick * 2.2f)), col::white, 2.0f * s);

    char buf[64];
    std::snprintf(buf, sizeof(buf), fmt, *v);
    const float valueY = pos.y + w * 0.82f;
    ImVec2 ts = ImGui::CalcTextSize(buf);
    dl->AddText(ImVec2(pos.x + (w - ts.x) * 0.5f, valueY), active || hovered ? col::white : col::text, buf);
    ImGui::PushFont(fontSmall());
    ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(pos.x + (w - ts.x) * 0.5f, valueY + lineH), col::textDim, label);
    ImGui::PopFont();
    ImGui::PopID();
    return changed;
}

bool PowerButton(const char* id, int32_t* on, float size) {
    const float s = dpi();
    if (size <= 0.0f) size = 20.0f * s;
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##pwr", ImVec2(size, size));
    if (clicked) *on = !*on;
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    const ImU32 fg = *on ? col::accent : (hov ? col::text : col::textDim);
    dl->AddCircleFilled(c, size * 0.5f, *on ? IM_COL32(56, 214, 196, 40) : col::panel2, 24);
    const float r = size * 0.27f;
    dl->PathArcTo(c, r, -kPiF * 0.5f + 0.75f, kPiF * 1.5f - 0.75f, 20);
    dl->PathStroke(fg, 0, 1.8f * s);
    dl->AddLine(ImVec2(c.x, c.y - r - 1.5f * s), ImVec2(c.x, c.y - r * 0.15f), fg, 1.8f * s);
    if (hov) ImGui::SetTooltip(*on ? "On (click to bypass)" : "Bypassed (click to enable)");
    ImGui::PopID();
    return clicked;
}

bool PillToggle(const char* label, int32_t* on) {
    ImGui::PushStyleColor(ImGuiCol_Button, *on ? toVec4(IM_COL32(56, 214, 196, 70)) : toVec4(col::panel2));
    ImGui::PushStyleColor(ImGuiCol_Text, *on ? toVec4(col::white) : toVec4(col::textDim));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 20.0f);
    const bool clicked = ImGui::Button(label);
    if (clicked) *on = !*on;
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    return clicked;
}

bool Segmented(const char* id, int* value, const char* const* labels, int count, float width) {
    ImGui::PushID(id);
    bool changed = false;
    const float s = dpi();
    const float bw = width > 0 ? width / count : 0.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * s, 0));
    for (int i = 0; i < count; ++i) {
        if (i) ImGui::SameLine();
        const bool sel = *value == i;
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? toVec4(IM_COL32(56, 214, 196, 80)) : toVec4(col::panel2));
        ImGui::PushStyleColor(ImGuiCol_Text, sel ? toVec4(col::white) : toVec4(col::textDim));
        if (ImGui::Button(labels[i], ImVec2(bw, 0)) && !sel) {
            *value = i;
            changed = true;
        }
        ImGui::PopStyleColor(2);
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

namespace {
ImU32 meterColor(float db) {
    if (db > -3.0f) return IM_COL32(240, 80, 80, 255);
    if (db > -12.0f) return IM_COL32(240, 200, 80, 255);
    return IM_COL32(70, 210, 140, 255);
}
} // namespace

void VMeter(const char* label, float db, float holdDb, ImVec2 size, float markerDb) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float s = dpi();
    const float lineH = ImGui::GetTextLineHeight();
    const float top = p.y, bot = p.y + size.y - lineH - 4 * s;
    const float x0 = p.x + 2 * s, x1 = p.x + size.x * 0.48f;
    const float dbMin = -60.0f, dbMax = 0.0f;
    auto y = [&](float d) { return bot - (std::clamp(d, dbMin, dbMax) - dbMin) / (dbMax - dbMin) * (bot - top); };
    dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bot), col::plotBg, 3 * s);
    // Segmented fill
    const float yl = y(db);
    if (db > dbMin) {
        const float ySeg12 = y(-12.0f), ySeg3 = y(-3.0f);
        dl->AddRectFilled(ImVec2(x0 + 1, std::max(yl, ySeg12)), ImVec2(x1 - 1, bot), meterColor(-20), 2 * s);
        if (yl < ySeg12) dl->AddRectFilled(ImVec2(x0 + 1, std::max(yl, ySeg3)), ImVec2(x1 - 1, ySeg12), meterColor(-6));
        if (yl < ySeg3) dl->AddRectFilled(ImVec2(x0 + 1, yl), ImVec2(x1 - 1, ySeg3), meterColor(0));
    }
    if (holdDb > dbMin) dl->AddLine(ImVec2(x0, y(holdDb)), ImVec2(x1, y(holdDb)), meterColor(holdDb), 2 * s);
    if (markerDb > dbMin) {
        const float my = y(markerDb);
        dl->AddTriangleFilled(ImVec2(x1 + 6 * s, my - 4 * s), ImVec2(x1 + 6 * s, my + 4 * s), ImVec2(x1 + 1, my), col::accent);
        dl->AddLine(ImVec2(x0, my), ImVec2(x1, my), col::accent, 1.5f * s);
    }
    ImGui::PushFont(fontSmall());
    for (float d : {0.0f, -12.0f, -24.0f, -36.0f, -48.0f}) {
        char b[8];
        std::snprintf(b, sizeof(b), "%.0f", d);
        dl->AddText(ImVec2(p.x + size.x - ImGui::CalcTextSize(b).x, y(d) - 7 * s), col::textDim, b);
    }
    const ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(p.x + (size.x - ts.x) * 0.5f, bot + 3 * s), col::textDim, label);
    ImGui::PopFont();
    ImGui::Dummy(size);
}

void HMeter(float db, float holdDb, ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float dbMin = -60.0f;
    auto x = [&](float d) { return p.x + (std::clamp(d, dbMin, 0.0f) - dbMin) / -dbMin * size.x; };
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), col::plotBg, 3);
    if (db > dbMin) dl->AddRectFilled(ImVec2(p.x + 1, p.y + 1), ImVec2(x(db), p.y + size.y - 1), meterColor(db), 2);
    if (holdDb > dbMin) dl->AddLine(ImVec2(x(holdDb), p.y), ImVec2(x(holdDb), p.y + size.y), col::white, 2);
    ImGui::Dummy(size);
}

void Caption(const char* text) {
    ImGui::PushFont(fontSmall());
    ImGui::TextColored(toVec4(col::textDim), "%s", text);
    ImGui::PopFont();
}

std::string formatFreq(float hz) {
    char b[32];
    if (hz >= 10000.0f) std::snprintf(b, sizeof(b), "%.1f kHz", hz / 1000.0f);
    else if (hz >= 1000.0f) std::snprintf(b, sizeof(b), "%.2f kHz", hz / 1000.0f);
    else std::snprintf(b, sizeof(b), "%.0f Hz", hz);
    return b;
}

float FreqAxis::toX(float f) const {
    return x0 + (std::log10(std::max(f, 1.0f)) - std::log10(fmin)) / (std::log10(fmax) - std::log10(fmin)) * (x1 - x0);
}
float FreqAxis::toFreq(float x) const {
    const float t = (x - x0) / (x1 - x0);
    return std::pow(10.0f, std::log10(fmin) + t * (std::log10(fmax) - std::log10(fmin)));
}
float DbAxis::toY(float db) const { return y0 + (dbMax - db) / (dbMax - dbMin) * (y1 - y0); }
float DbAxis::toDb(float y) const { return dbMax - (y - y0) / (y1 - y0) * (dbMax - dbMin); }

void drawFreqGrid(ImDrawList* dl, const FreqAxis& fx, float yTop, float yBottom, bool labels) {
    const float s = dpi();
    ImGui::PushFont(fontSmall());
    for (float dec = 10.0f; dec <= 10000.0f; dec *= 10.0f) {
        for (int m = 1; m <= 9; ++m) {
            const float f = dec * m;
            if (f < fx.fmin || f > fx.fmax) continue;
            const float x = fx.toX(f);
            const bool major = m == 1 || m == 2 || m == 5;
            dl->AddLine(ImVec2(x, yTop), ImVec2(x, yBottom), major ? col::gridStrong : col::grid);
            if (labels && major && f >= 20.0f) {
                char b[16];
                if (f >= 1000.0f) std::snprintf(b, sizeof(b), "%.0fk", f / 1000.0f);
                else std::snprintf(b, sizeof(b), "%.0f", f);
                dl->AddText(ImVec2(x + 3 * s, yBottom - 15 * s), col::textDim, b);
            }
        }
    }
    ImGui::PopFont();
}

} // namespace gib::ui
