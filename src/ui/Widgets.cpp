#include "ui/Widgets.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
// Outline thickness: a crisp 1 px in most styles, a scaled heavier line in bold ones.
float borderPx() { return spec().border <= 1.0f ? 1.0f : spec().border * dpi(); }
int glowA(int a) { return std::clamp((int)((float)a * spec().glow + 0.5f), 0, 255); }

// Dim colors of custom-drawn widgets inside BeginDisabled().
ImU32 dis(ImU32 c) {
    if (!isDisabled()) return c;
    return withAlpha(c, (int)((float)(c >> 24) * 0.35f));
}

// Applies the style's letter case to a caption written in upper case. Returns buf.
const char* cased(const char* t, char* buf, size_t n) {
    const LabelCase lc = spec().labelCase;
    auto isAlpha = [](char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'); };
    auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? (char)(ch + 32) : ch; };
    size_t i = 0;
    bool first = true;   // first word of the caption
    while (t[i] && i + 1 < n) {
        if (!isAlpha(t[i])) {
            buf[i] = t[i];
            ++i;
            continue;
        }
        size_t e = i;
        while (isAlpha(t[e])) ++e;
        const size_t len = e - i;
        // Title case: "Gain Map", "How it Works"; single letters and abbreviations (EQ, LFO, CPU, FB) stay as they are.
        bool abbr = false;
        for (const char* w : {"EQ", "LFO", "CPU", "FB"}) abbr |= std::strlen(w) == len && std::strncmp(t + i, w, len) == 0;
        const bool keep = lc == LabelCase::Upper || (lc == LabelCase::Title && (len == 1 || abbr));
        const bool cap = lc == LabelCase::Title && (len > 2 || first);
        for (size_t k = i; k < e && k + 1 < n; ++k) buf[k] = keep || (cap && k == i) ? t[k] : lower(t[k]);
        i = std::min(e, n - 1);
        first = false;
    }
    buf[i] = '\0';
    return buf;
}

// Text with extra letter spacing (tracking in px). Returns the advance.
float textTracked(ImDrawList* dl, ImVec2 pos, ImU32 c, const char* t, float tracking) {
    if (tracking <= 0.0f) {
        if (dl) dl->AddText(pos, c, t);
        return ImGui::CalcTextSize(t).x;
    }
    float x = pos.x;
    for (const char* q = t; *q;) {
        unsigned int cp;
        const int len = ImTextCharFromUtf8(&cp, q, nullptr);
        if (len <= 0) break;
        if (dl) dl->AddText(ImVec2(std::floor(x), pos.y), c, q, q + len);
        x += ImGui::CalcTextSize(q, q + len).x + tracking;
        q += len;
    }
    return x - pos.x;
}

// Filled disc with a vertical gradient.
void gradDisc(ImDrawList* dl, ImVec2 c, float r, ImU32 top, ImU32 bottom, int seg = 40) {
    const int v0 = dl->VtxBuffer.Size;
    dl->AddCircleFilled(c, r, IM_COL32_WHITE, seg);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), top, bottom);
}

void textCentered(ImDrawList* dl, ImVec2 center, ImU32 c, const char* t) {
    const ImVec2 ts = ImGui::CalcTextSize(t);
    dl->AddText(ImVec2(std::floor(center.x - ts.x * 0.5f), std::floor(center.y - ts.y * 0.5f)), c, t);
}

// Short scale-end label: "-60", "20k", "0.1".
void compact(char* b, size_t n, float v, Unit unit) {
    if (unit == Unit::Percent) v *= 100.0f;
    const float a = std::fabs(v);
    if (a >= 1000.0f) {
        const float k = v / 1000.0f;
        if (std::fabs(k - std::round(k)) < 0.05f) std::snprintf(b, n, "%.0fk", k);
        else std::snprintf(b, n, "%.1fk", k);
    } else if (a >= 10.0f || std::fabs(a - std::round(a)) < 0.005f) std::snprintf(b, n, "%.0f", v);
    else if (a >= 1.0f) std::snprintf(b, n, "%.1f", v);
    else std::snprintf(b, n, "%.2g", v);
}

// Inline value editing: one knob at a time.
ImGuiID g_editId = 0;
char g_editBuf[32] = "";
bool g_editFocus = false;
int g_editFrame = 0;
const char* g_debugEditLabel = nullptr;
} // namespace

void DebugEditKnob(const char* label) { g_debugEditLabel = label; }

bool isDisabled() { return (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0; }

// ------------------------------------------------------------------ values

void formatValue(char* buf, size_t size, float v, Unit unit) {
    switch (unit) {
    case Unit::Db: std::snprintf(buf, size, "%.1f dB", v); break;
    case Unit::DbSigned: std::snprintf(buf, size, "%+.1f dB", std::fabs(v) < 0.05f ? 0.0f : v); break;
    case Unit::Ms:
        if (v >= 1000.0f) std::snprintf(buf, size, "%.2f s", v / 1000.0f);
        else if (v >= 100.0f) std::snprintf(buf, size, "%.0f ms", v);
        else std::snprintf(buf, size, "%.1f ms", v);
        break;
    case Unit::Hz:
        if (v >= 10000.0f) std::snprintf(buf, size, "%.1f kHz", v / 1000.0f);
        else if (v >= 1000.0f) std::snprintf(buf, size, "%.2f kHz", v / 1000.0f);
        else if (v >= 100.0f) std::snprintf(buf, size, "%.0f Hz", v);
        else if (v >= 10.0f) std::snprintf(buf, size, "%.1f Hz", v);
        else std::snprintf(buf, size, "%.2f Hz", v);   // LFO rates
        break;
    case Unit::Percent: std::snprintf(buf, size, "%.0f %%", v * 100.0f); break;
    case Unit::Ratio: std::snprintf(buf, size, "%.1f:1", v); break;
    case Unit::Q: std::snprintf(buf, size, "%.2f", v); break;
    case Unit::Bipolar: std::snprintf(buf, size, "%+.2f", std::fabs(v) < 0.005f ? 0.0f : v); break;
    case Unit::Degrees: std::snprintf(buf, size, "%.0f deg", v); break;
    }
}

bool parseValue(const char* text, Unit unit, float* out) {
    char tmp[48];
    size_t n = 0;
    for (const char* p = text; *p && n + 1 < sizeof(tmp); ++p) {
        if (*p == ' ' || *p == '\t') continue;   // "1 200 hz", "- 3 db"
        tmp[n++] = *p == ',' ? '.' : (char)std::tolower((unsigned char)*p);
    }
    tmp[n] = '\0';
    char* end = nullptr;
    float v = std::strtof(tmp, &end);
    if (end == tmp || !std::isfinite(v)) return false;
    const char* suf = end;
    if (*suf == 'k') {   // "1.2k", "1.2khz"
        v *= 1000.0f;
        ++suf;
    }
    switch (unit) {
    case Unit::Ms:
        if (std::strcmp(suf, "s") == 0 || std::strncmp(suf, "sec", 3) == 0) v *= 1000.0f;   // "0.5 s"
        break;
    case Unit::Percent: v /= 100.0f; break;   // "50" and "50%" both mean 50 %
    default: break;                           // "hz", "db", ":1" are just decoration
    }
    *out = v;
    return true;
}

// ------------------------------------------------------------------ knob

ImVec2 KnobSize(const KnobStyle& st) {
    const float s = dpi();
    const float w = st.width > 0.0f ? st.width * s : std::max(st.diameter + 30.0f, 76.0f) * s;
    const float h = 9.0f * s + st.diameter * s + 12.0f * s + ImGui::GetFontSize() * 0.87f + 3.0f * s + ImGui::GetFontSize() + 6.0f * s;
    return ImVec2(std::floor(w), std::floor(h));
}

bool Knob(const char* id, const char* label, float* v, float vmin, float vmax, float def, Unit unit, Scale scale,
          const KnobStyle& st) {
    const ImU32 color = st.color ? st.color : accent();
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float s = dpi();
    const ImVec2 size = KnobSize(st);
    const float w = size.x;
    const float R = st.diameter * s * 0.5f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const StyleSpec& sp = spec();
    const float capH = ImGui::GetFontSize() * 0.87f + 3.0f * s;   // caption line
    const ImVec2 c(std::floor(pos.x + w * 0.5f), std::floor(pos.y + 9.0f * s + R + (sp.labelAbove ? capH : 0.0f)));
    const float labelY = sp.labelAbove ? pos.y + 1.0f * s : c.y + R + 12.0f * s;
    const float valueY = std::floor(pos.y + 9.0f * s + 2.0f * R + 12.0f * s + capH);
    const float valueH = std::floor(ImGui::GetFontSize() + 6.0f * s);
    const bool disabled = isDisabled();

    ImGui::PushID(id);
    ImGui::BeginGroup();
    ImGui::InvisibleButton("##knob", ImVec2(w, valueY - pos.y));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    bool changed = false;
    float t = toNorm(*v, vmin, vmax, scale);

    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) && io.MouseDelta.y != 0.0f) {
        const float speed = io.KeyShift ? 0.0008f : 0.0045f;
        t = std::clamp(t - io.MouseDelta.y * speed / s, 0.0f, 1.0f);
        *v = fromNorm(t, vmin, vmax, scale);
        changed = true;
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *v = def;
        changed = true;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        t = std::clamp(t + io.MouseWheel * (io.KeyShift ? 0.002f : 0.02f), 0.0f, 1.0f);
        *v = fromNorm(t, vmin, vmax, scale);
        changed = true;
    }
    if (active || hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (hovered && !active && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(300.0f * s);
        if (st.tip) ImGui::TextUnformatted(st.tip);
        ImGui::PushFont(fontSmall());
        char d[32];
        formatValue(d, sizeof(d), def, unit);
        ImGui::TextColored(toVec4(col::textDim),
                           "Drag or wheel (Shift = fine). Double-click: default (%s). Click the value to type. Right-click for more.", d);
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    // ---- value box: click to type
    const ImGuiID editId = ImGui::GetID("##edit");
    const ImRect vr(ImVec2(pos.x + 3.0f * s, valueY), ImVec2(pos.x + w - 3.0f * s, valueY + valueH));
    bool beginEdit = false;
    if (g_editId == editId && ImGui::GetFrameCount() - g_editFrame > 1) g_editId = 0;   // the view was hidden meanwhile
    const bool editing = g_editId == editId;
    bool valueHovered = false;
    if (editing) {
        g_editFrame = ImGui::GetFrameCount();
        ImGui::SetCursorScreenPos(vr.Min);
        ImGui::SetNextItemWidth(vr.GetWidth());
        if (g_editFocus) {
            ImGui::SetKeyboardFocusHere();
            g_editFocus = false;
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * s, 3.0f * s));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, toVec4(col::well));
        ImGui::PushStyleColor(ImGuiCol_Border, toVec4(color));
        const bool enter = ImGui::InputText("##edit", g_editBuf, sizeof(g_editBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        const bool escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (enter || (ImGui::IsItemDeactivated() && !escaped)) {   // Enter or clicking elsewhere applies
            float nv;
            if (parseValue(g_editBuf, unit, &nv)) {
                *v = std::clamp(nv, vmin, vmax);
                changed = true;
            }
            g_editId = 0;
        } else if (ImGui::IsItemDeactivated()) {   // Esc cancels
            g_editId = 0;
        }
    } else {
        ImGui::SetCursorScreenPos(vr.Min);
        if (ImGui::InvisibleButton("##value", vr.GetSize())) beginEdit = true;
        valueHovered = ImGui::IsItemHovered();
        if (valueHovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
            Tip("Click to type a value. Enter or click away = apply, Esc = cancel.\nUnits are optional: 1.2k, 1200 hz, -3 db, 50%.");
        }
    }

    // ---- context menu
    if ((hovered || valueHovered) && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !disabled) ImGui::OpenPopup("##ctx");
    if (ImGui::BeginPopup("##ctx")) {
        char d[32], item[64];
        formatValue(d, sizeof(d), def, unit);
        ImGui::PushFont(fontSmallBold());
        ImGui::TextColored(toVec4(col::textDim), "%s", label);
        ImGui::PopFont();
        ImGui::Separator();
        std::snprintf(item, sizeof(item), "Reset to default  (%s)", d);
        if (ImGui::MenuItem(item)) {
            *v = def;
            changed = true;
        }
        if (ImGui::MenuItem("Type value...")) beginEdit = true;
        ImGui::EndPopup();
    }
    if (g_debugEditLabel && std::strcmp(g_debugEditLabel, label) == 0) {
        g_debugEditLabel = nullptr;
        beginEdit = true;
    }
    if (beginEdit && !disabled) {
        g_editId = editId;
        g_editFocus = true;
        g_editFrame = ImGui::GetFrameCount();
        formatValue(g_editBuf, sizeof(g_editBuf), *v, unit);
    }
    t = std::clamp(toNorm(*v, vmin, vmax, scale), 0.0f, 1.0f);

    // ---- draw: the knob itself, in the style's design
    const float a0 = 0.75f * kPiF, a1 = 2.25f * kPiF;
    const bool bipolar = scale == Scale::Linear && vmin < 0.0f && vmax > 0.0f;
    const float tz = bipolar ? toNorm(0.0f, vmin, vmax, scale) : 0.0f;
    const float va = a0 + t * (a1 - a0), za = a0 + tz * (a1 - a0);
    const float arcLo = std::min(va, za), arcHi = std::max(va, za);
    const bool hasArc = std::fabs(va - za) > 0.012f;
    const bool hot = !disabled && (active || hovered);
    const ImVec2 dir(std::cos(va), std::sin(va));
    const ImU32 face = active ? sp.knobFaceActive : hovered ? sp.knobFaceHover : sp.knobFaceHi;
    auto arc = [&](float r, float aa, float ab, ImU32 col, float th) {
        dl->PathArcTo(c, r, aa, ab, 40);
        dl->PathStroke(col, 0, th);
    };
    auto at = [&](float a, float r) { return ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r); };
    auto ticks = [&](float r0, float len, ImU32 cMajor, ImU32 cMinor, float wMajor, float wMinor) {
        const int n = 11;
        for (int i = 0; i < n; ++i) {
            const float a = a0 + (a1 - a0) * (float)i / (float)(n - 1);
            const bool major = i == 0 || i == n - 1 || i == n / 2;
            if (!major && (cMinor >> 24) == 0) continue;
            dl->AddLine(at(a, r0), at(a, r0 + (major ? len : len * 0.62f)), dis(major ? cMajor : cMinor), (major ? wMajor : wMinor) * s);
        }
    };
    auto endLabels = [&]() {   // range ends under the knob
        ImGui::PushFont(fontTiny());
        char b[16];
        const float ey = std::floor(c.y + R * 0.72f + 5.0f * s), ex = R * 0.72f + 8.0f * s;
        compact(b, sizeof(b), vmin, unit);
        ImVec2 ts = ImGui::CalcTextSize(b);
        // keep both end labels inside this knob's own cell so neighbours never touch
        dl->AddText(ImVec2(std::floor(std::max(pos.x + 2.0f * s, c.x - ex - ts.x * 0.8f)), ey), dis(col::textFaint), b);
        compact(b, sizeof(b), vmax, unit);
        ts = ImGui::CalcTextSize(b);
        dl->AddText(ImVec2(std::floor(std::min(pos.x + w - 2.0f * s - ts.x, c.x + ex - ts.x * 0.2f)), ey), dis(col::textFaint), b);
        ImGui::PopFont();
    };

    switch (sp.knob) {
    case KnobKind::Classic: {
        if (sp.knobTicks) ticks(R + 2.5f * s, 4.0f * s, hl(120), hl(55), 1.4f, 1.0f);
        endLabels();
        // value arc in a groove
        const float ra = R - 2.0f * s;
        const float thick = sp.knobArc * s;
        arc(ra, a0, a1, sp.knobGrooveEdge, thick + 2.0f * s);
        arc(ra, a0, a1, dis(sp.knobGroove), thick);
        if (hasArc) {
            if (hot || (sp.knobArcGlow && !disabled)) arc(ra, arcLo, arcHi, withAlpha(color, hot ? glowA(60) : 44), thick + 4.0f * s);
            arc(ra, arcLo, arcHi, dis(color), thick);
        }
        if (bipolar) dl->AddLine(at(za, ra - thick * 0.5f), at(za, ra + thick * 0.5f), dis(col::white), 1.2f * s);   // center detent
        // body: drop shadow, lit rim, graded face, pointer
        const float rb = R - 6.5f * s;
        if (sp.shadow > 0.0f) dl->AddCircleFilled(ImVec2(c.x, c.y + 2.5f * s), rb + 1.5f * s, shade(disabled ? 40 : 110), 36);
        {
            const int v0 = dl->VtxBuffer.Size;
            dl->AddCircleFilled(c, rb, IM_COL32(255, 255, 255, 255), 36);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - rb), ImVec2(c.x, c.y + rb),
                                                          dis(sp.knobRimHi), dis(sp.knobRimLo));
            const int v1 = dl->VtxBuffer.Size;
            dl->AddCircleFilled(c, rb - 1.4f * s, IM_COL32(255, 255, 255, 255), 36);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v1, dl->VtxBuffer.Size, ImVec2(c.x, c.y - rb), ImVec2(c.x, c.y + rb), dis(face),
                                                          dis(sp.knobFaceLo));
        }
        const ImVec2 pa(c.x + dir.x * rb * 0.38f, c.y + dir.y * rb * 0.38f), pb(c.x + dir.x * (rb - 3.0f * s), c.y + dir.y * (rb - 3.0f * s));
        dl->AddLine(pa, pb, dis(sp.knobPointer), sp.knobPointerW * s);
        dl->AddCircleFilled(pb, 1.1f * s, dis(sp.knobPointer), 8);
        break;
    }
    case KnobKind::Cap: {   // flat matte cap, thin pointer, hairline arc
        endLabels();
        const float ra = R - 1.5f * s;
        arc(ra, a0, a1, dis(sp.knobGroove), 1.0f * s);
        if (hasArc) arc(ra, arcLo, arcHi, dis(color), sp.knobArc * s);
        const float rb = R - 5.5f * s;
        dl->AddCircleFilled(c, rb, dis(face), 48);
        dl->AddLine(at(va, rb * 0.42f), at(va, rb - 2.5f * s), dis(sp.knobPointer), sp.knobPointerW * s);
        break;
    }
    case KnobKind::Ring: {   // no cap: a thick value ring with a notch
        endLabels();
        const float th = 5.0f * s, rr = R - 3.5f * s;
        if (hot) dl->AddCircleFilled(c, rr - th * 0.5f - 1.0f * s, hl(14), 40);
        arc(rr, a0, a1, dis(sp.knobGroove), th);
        if (hasArc) arc(rr, arcLo, arcHi, dis(color), th);
        if (bipolar) dl->AddLine(at(za, rr - th * 0.5f), at(za, rr + th * 0.5f), dis(col::plotBg), 1.5f * s);
        dl->AddLine(at(va, rr - th * 0.5f - 3.5f * s), at(va, rr + th * 0.5f + 1.0f * s), dis(sp.knobPointer), sp.knobPointerW * s);
        dl->AddCircleFilled(c, 1.6f * s, dis(hot ? col::text : col::textFaint), 10);
        break;
    }
    case KnobKind::Dots: {   // LED ring around a small dark cap
        endLabels();
        const int n = 17;
        const float rd = R - 2.0f * s;
        const float tLo = std::min(t, tz) - 0.001f, tHi = std::max(t, tz) + 0.001f;
        for (int i = 0; i < n; ++i) {
            const float ti = (float)i / (float)(n - 1);
            const ImVec2 q = at(a0 + (a1 - a0) * ti, rd);
            const bool lit = bipolar ? (ti >= tLo && ti <= tHi) : ti <= tHi && (t > 0.001f || i == 0);
            if (lit) {
                if (!disabled && sp.glow > 0.0f) dl->AddCircleFilled(q, 3.4f * s, withAlpha(color, glowA(hot ? 44 : 28)), 12);
                dl->AddCircleFilled(q, 1.7f * s, dis(color), 10);
            } else {
                dl->AddCircleFilled(q, 1.3f * s, dis(sp.knobGroove), 8);
            }
        }
        const float rb = R - 8.5f * s;
        dl->AddCircleFilled(c, rb, dis(face), 40);
        dl->AddCircle(c, rb, dis(withAlpha(color, hot ? 230 : 130)), 40, 1.3f * s);
        if (!disabled && sp.glow > 0.0f) dl->AddLine(at(va, rb * 0.30f), at(va, rb - 2.0f * s), withAlpha(color, glowA(50)), 4.5f * s);
        dl->AddLine(at(va, rb * 0.30f), at(va, rb - 2.0f * s), dis(sp.knobPointer), sp.knobPointerW * s);
        break;
    }
    case KnobKind::Soft: {   // light dome on a soft shadow, indicator dot, slim track
        endLabels();
        const float ra = R - 2.0f * s;
        arc(ra, a0, a1, dis(sp.knobGroove), 3.0f * s);
        if (hasArc) arc(ra, arcLo, arcHi, dis(color), 3.0f * s);
        const float rb = R - 7.5f * s;
        if (!disabled) {
            dl->AddCircleFilled(ImVec2(c.x, c.y + 4.0f * s), rb + 2.5f * s, shade(34), 40);
            dl->AddCircleFilled(ImVec2(c.x, c.y + 2.0f * s), rb + 1.0f * s, shade(60), 40);
        }
        gradDisc(dl, c, rb, dis(face), dis(sp.knobFaceLo));
        dl->AddCircle(c, rb, dis(sp.knobRimLo), 40, 1.0f);
        dl->AddCircleFilled(at(va, rb - 5.0f * s), (hot ? 2.9f : 2.5f) * s, dis(color), 12);
        break;
    }
    case KnobKind::Pointer: {   // outlined disc with a chicken-head pointer
        ticks(R + 1.5f * s, 5.0f * s, col::text, 0, 2.0f, 0.0f);
        endLabels();
        const float ra = R - 2.5f * s;
        arc(ra, a0, a1, dis(sp.knobGroove), sp.knobArc * s);
        if (hasArc) arc(ra, arcLo, arcHi, dis(color), sp.knobArc * s);
        const float rb = R - 8.0f * s;
        dl->AddCircleFilled(c, rb, dis(face), 40);
        dl->AddCircle(c, rb, dis(sp.knobRimHi), 40, 2.0f * s);
        const ImVec2 nrm(-dir.y, dir.x);
        const ImVec2 tip = at(va, rb + 2.5f * s);
        const ImVec2 back(c.x - dir.x * rb * 0.50f, c.y - dir.y * rb * 0.50f);
        dl->AddTriangleFilled(tip, ImVec2(back.x + nrm.x * rb * 0.44f, back.y + nrm.y * rb * 0.44f),
                              ImVec2(back.x - nrm.x * rb * 0.44f, back.y - nrm.y * rb * 0.44f), dis(sp.knobPointer));
        break;
    }
    case KnobKind::Metal: {   // knurled metal knob with a skirt and a printed scale; the pointer alone shows the value
        ticks(R - 1.0f * s, 4.5f * s, withAlpha(col::text, 230), withAlpha(col::text, 120), 1.5f, 1.0f);
        endLabels();
        const float rb = R - 5.0f * s;
        if (!disabled) {
            dl->AddCircleFilled(ImVec2(c.x + 1.5f * s, c.y + 4.5f * s), rb + 1.5f * s, shade(70), 40);
            dl->AddCircleFilled(ImVec2(c.x + 0.5f * s, c.y + 2.0f * s), rb + 1.0f * s, shade(120), 40);
        }
        dl->AddCircleFilled(c, rb, dis(sp.knobRimLo), 48);
        const int teeth = 36;   // knurling turns with the knob
        for (int i = 0; i < teeth; ++i) {
            const float a = va + (float)i * 2.0f * kPiF / (float)teeth;
            const float lit = 0.5f - 0.5f * std::sin(a);   // lit from above
            dl->AddLine(at(a, rb - 3.2f * s), at(a, rb - 0.3f * s), dis(mixCol(sp.knobRimLo, sp.knobRimHi, 0.25f + 0.75f * lit)), 1.3f * s);
        }
        const float rc = rb - 3.6f * s;
        gradDisc(dl, c, rc, dis(face), dis(sp.knobFaceLo));
        dl->AddCircle(c, rc, dis(hl(70)), 40, 1.0f);
        gradDisc(dl, c, rc * 0.60f, dis(mixCol(sp.knobFaceLo, face, 0.35f)), dis(mixCol(sp.knobFaceLo, face, 0.9f)), 32);   // dished top
        dl->AddLine(at(va, rc * 0.15f), at(va, rb - 0.5f * s), dis(sp.knobPointer), sp.knobPointerW * s);
        break;
    }
    }

    // ---- draw: caption + value
    {
        char cap[64];
        ImGui::PushFont(sp.labelBold ? fontSmallBold() : fontSmall());
        textCentered(dl, ImVec2(c.x, labelY + ImGui::GetFontSize() * 0.5f - 1.0f * s), dis(hovered || active ? col::text : col::textDim),
                     cased(label, cap, sizeof(cap)));
        ImGui::PopFont();
    }
    if (!editing) {
        if (sp.valueBox) {
            dl->AddRectFilled(vr.Min, vr.Max, dis(col::well), uiRound(4.0f * s));
            dl->AddRect(vr.Min, vr.Max, valueHovered && !disabled ? withAlpha(color, 200) : dis(sp.hairline ? col::wellBorder : hl(22)), uiRound(4.0f * s), 0,
                        valueHovered && !disabled ? 1.0f : borderPx());
        } else if (valueHovered && !disabled) {
            dl->AddRect(vr.Min, vr.Max, col::border, sp.pill ? vr.GetHeight() * 0.5f : uiRound(4.0f * s));
        }
        char buf[48];
        formatValue(buf, sizeof(buf), *v, unit);
        const ImU32 vc = sp.valueAccent ? (hot || valueHovered ? col::white : color) : active || hovered || valueHovered ? col::white : col::text;
        textCentered(dl, vr.GetCenter(), dis(vc), buf);
    }
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(size);
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

// ------------------------------------------------------------------ icons

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 color) {
    const float r = size * 0.5f;
    const float th = std::max(1.5f, size * 0.105f);
    auto arrowHead = [&](ImVec2 p, ImVec2 d, float h) {   // filled triangle with its tip at p + d*h
        const ImVec2 n(-d.y, d.x);
        dl->AddTriangleFilled(ImVec2(p.x + d.x * h, p.y + d.y * h), ImVec2(p.x + n.x * h * 0.75f, p.y + n.y * h * 0.75f),
                              ImVec2(p.x - n.x * h * 0.75f, p.y - n.y * h * 0.75f), color);
    };
    switch (icon) {
    case Icon::None: break;
    case Icon::Power: {
        const float rr = r * 0.66f;
        dl->PathArcTo(c, rr, -kPiF * 0.5f + 0.7f, kPiF * 1.5f - 0.7f, 24);
        dl->PathStroke(color, 0, th);
        dl->AddLine(ImVec2(c.x, c.y - rr - th * 0.5f), ImVec2(c.x, c.y - rr * 0.1f), color, th);
        break;
    }
    case Icon::Undo:
    case Icon::Redo: {
        // Curved arrow: head on the left (undo) or right (redo), tail sweeping over the top.
        const float sx = icon == Icon::Undo ? 1.0f : -1.0f;
        const float rr = r * 0.6f;
        const ImVec2 cc(c.x + sx * r * 0.08f, c.y + r * 0.14f);
        const int n = 20;
        const float aStart = -0.86f * kPiF, aEnd = 0.38f * kPiF;
        for (int i = 0; i <= n; ++i) {
            const float a = aStart + (aEnd - aStart) * (float)i / (float)n;
            dl->PathLineTo(ImVec2(cc.x + sx * std::cos(a) * rr, cc.y + std::sin(a) * rr));
        }
        dl->PathStroke(color, 0, th);
        const ImVec2 p(cc.x + sx * std::cos(aStart) * rr, cc.y + std::sin(aStart) * rr);
        const ImVec2 d(sx * std::sin(aStart), -std::cos(aStart));   // tangent towards decreasing angle
        arrowHead(ImVec2(p.x - d.x * r * 0.1f, p.y - d.y * r * 0.1f), d, r * 0.52f);
        break;
    }
    case Icon::Reset: {
        // Clockwise circular arrow with a gap at the top right.
        const float rr = r * 0.6f;
        const float aStart = -0.2f * kPiF, aEnd = 1.42f * kPiF;
        dl->PathArcTo(c, rr, aStart, aEnd, 24);
        dl->PathStroke(color, 0, th);
        const ImVec2 p(c.x + std::cos(aEnd) * rr, c.y + std::sin(aEnd) * rr);
        const ImVec2 d(-std::sin(aEnd), std::cos(aEnd));
        arrowHead(ImVec2(p.x - d.x * r * 0.08f, p.y - d.y * r * 0.08f), d, r * 0.5f);
        break;
    }
    case Icon::Save: {
        // Floppy disk.
        const float h = r * 0.68f;
        const ImVec2 a(c.x - h, c.y - h), b(c.x + h, c.y + h);
        const float cut = h * 0.45f;
        const ImVec2 pts[5] = {a, ImVec2(b.x - cut, a.y), ImVec2(b.x, a.y + cut), b, ImVec2(a.x, b.y)};
        dl->AddPolyline(pts, 5, color, ImDrawFlags_Closed, th * 0.85f);
        dl->AddRectFilled(ImVec2(c.x - h * 0.5f, a.y + th * 0.3f), ImVec2(c.x + h * 0.3f, a.y + h * 0.55f), color);
        dl->AddRect(ImVec2(c.x - h * 0.55f, c.y + h * 0.1f), ImVec2(c.x + h * 0.55f, b.y), color, 0, 0, th * 0.75f);
        break;
    }
    case Icon::Prev:
    case Icon::Next: {
        const float sx = icon == Icon::Prev ? -1.0f : 1.0f;
        const float h = r * 0.5f;
        dl->AddTriangleFilled(ImVec2(c.x + sx * h * 0.75f, c.y), ImVec2(c.x - sx * h * 0.6f, c.y - h), ImVec2(c.x - sx * h * 0.6f, c.y + h), color);
        break;
    }
    case Icon::Help: {
        dl->AddCircle(c, r * 0.72f, color, 24, th * 0.8f);
        ImGui::PushFont(fontSmallBold());
        const ImVec2 ts = ImGui::CalcTextSize("?");
        dl->AddText(ImVec2(std::floor(c.x - ts.x * 0.5f + 0.5f), std::floor(c.y - ts.y * 0.5f)), color, "?");
        ImGui::PopFont();
        break;
    }
    case Icon::Learn: {
        // "Capture": a dot with a ring, like a record button.
        dl->AddCircle(c, r * 0.7f, color, 24, th * 0.8f);
        dl->AddCircleFilled(c, r * 0.34f, color, 16);
        break;
    }
    case Icon::ChevronDown: {
        const float h = r * 0.42f;
        const ImVec2 pts[3] = {ImVec2(c.x - h, c.y - h * 0.5f), ImVec2(c.x, c.y + h * 0.5f), ImVec2(c.x + h, c.y - h * 0.5f)};
        dl->AddPolyline(pts, 3, color, 0, th);
        break;
    }
    case Icon::Plus:
        dl->AddLine(ImVec2(c.x, c.y - r * 0.5f), ImVec2(c.x, c.y + r * 0.5f), color, th);
        [[fallthrough]];
    case Icon::Minus: dl->AddLine(ImVec2(c.x - r * 0.5f, c.y), ImVec2(c.x + r * 0.5f, c.y), color, th); break;
    case Icon::Warning: {
        const float h = r * 0.75f;
        const ImVec2 pts[3] = {ImVec2(c.x, c.y - h), ImVec2(c.x + h, c.y + h * 0.8f), ImVec2(c.x - h, c.y + h * 0.8f)};
        dl->AddPolyline(pts, 3, color, ImDrawFlags_Closed, th * 0.8f);
        dl->AddLine(ImVec2(c.x, c.y - h * 0.3f), ImVec2(c.x, c.y + h * 0.25f), color, th * 0.8f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + h * 0.53f), th * 0.5f, color, 8);
        break;
    }
    case Icon::Check: {
        const ImVec2 pts[3] = {ImVec2(c.x - r * 0.5f, c.y), ImVec2(c.x - r * 0.12f, c.y + r * 0.4f), ImVec2(c.x + r * 0.55f, c.y - r * 0.4f)};
        dl->AddPolyline(pts, 3, color, 0, th);
        break;
    }
    case Icon::Bolt: {
        const ImVec2 pts[6] = {ImVec2(c.x + r * 0.15f, c.y - r * 0.75f), ImVec2(c.x - r * 0.45f, c.y + r * 0.1f), ImVec2(c.x - r * 0.02f, c.y + r * 0.1f),
                               ImVec2(c.x - r * 0.15f, c.y + r * 0.75f), ImVec2(c.x + r * 0.45f, c.y - r * 0.1f), ImVec2(c.x + r * 0.02f, c.y - r * 0.1f)};
        dl->AddConcavePolyFilled(pts, 6, color);
        break;
    }
    case Icon::Gear: {   // 8 teeth around a ring
        const int teeth = 8;
        ImVec2 pts[teeth * 4];
        for (int i = 0; i < teeth; ++i) {
            const float a0 = (float)i / teeth * 6.2831853f;
            const float w = 6.2831853f / teeth;
            const float ro = r * 0.78f, ri = r * 0.56f;
            const float as[4] = {a0 - w * 0.30f, a0 - w * 0.17f, a0 + w * 0.17f, a0 + w * 0.30f};
            const float rs[4] = {ri, ro, ro, ri};
            for (int k = 0; k < 4; ++k) pts[i * 4 + k] = ImVec2(c.x + std::cos(as[k]) * rs[k], c.y + std::sin(as[k]) * rs[k]);
        }
        dl->AddPolyline(pts, teeth * 4, color, ImDrawFlags_Closed, th * 0.9f);
        dl->AddCircle(c, r * 0.24f, color, 16, th * 0.9f);
        break;
    }
    }
}

namespace {
// Raised button face shared by icon/text buttons.
void buttonFace(ImDrawList* dl, const ImRect& r, bool hov, bool held, float rounding, ImU32 rim = 0) {
    const StyleSpec& sp = spec();
    const ImU32 top = held ? col::btnHeld : hov ? col::btnHover : col::btnHi;
    const ImU32 bot = held ? col::btnLoHeld : hov ? col::btnLoHover : col::btnLo;
    rounding = sp.pill ? r.GetHeight() * 0.5f : uiRound(rounding);
    if (sp.panel == PanelKind::Card && !isDisabled()) {   // soft lift instead of a hard edge
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f), ImVec2(r.Max.x, r.Max.y + 3.0f), shade(40), rounding);
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.0f), shade(70), rounding);
    } else if (sp.shadow > 0.0f) {
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.5f), shade(90), rounding);
    }
    GradRect(dl, r.Min, r.Max, dis(top), dis(bot), rounding);
    if (sp.panel == PanelKind::Plate) {   // bevel: light from above
        dl->AddLine(ImVec2(r.Min.x + rounding, r.Min.y + 1.0f), ImVec2(r.Max.x - rounding, r.Min.y + 1.0f), dis(hl(held ? 0 : 46)));
        dl->AddRect(r.Min, r.Max, rim ? rim : dis(IM_COL32(0, 0, 0, 200)), rounding);
        return;
    }
    dl->AddRect(r.Min, r.Max, rim ? rim : dis(sp.hairline ? col::border : hl(24)), rounding, 0, rim ? borderPx() : 1.0f);
}
float ctlRound(float h, float base) { return spec().pill ? h * 0.5f : uiRound(base); }
} // namespace

bool IconButton(const char* id, Icon icon, const char* tooltip, const IconButtonStyle& st) {
    const float s = dpi();
    const float size = st.size > 0.0f ? st.size : ImGui::GetFrameHeight();
    const ImU32 color = st.color ? st.color : accent();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!st.enabled);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect r(p, ImVec2(p.x + size, p.y + size));
    if (st.framed) buttonFace(dl, r, hov, held, 5.0f * s, st.lit ? withAlpha(color, 170) : 0);
    else if (hov) dl->AddRectFilled(r.Min, r.Max, hl(18), ctlRound(size, 5.0f * s));
    const ImU32 fg = st.lit ? color : hov ? col::white : col::text;
    DrawIcon(dl, icon, ImVec2(std::floor(r.GetCenter().x) + 0.5f, std::floor(r.GetCenter().y) + 0.5f + (held ? 1.0f : 0.0f)), size * 0.72f,
             st.enabled ? fg : withAlpha(col::textDim, 90));
    ImGui::EndDisabled();
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(320.0f * s);
        ImGui::TextUnformatted(tooltip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    return clicked && st.enabled;
}

bool PowerButton(const char* id, int32_t* on, float size, ImU32 color) {
    const float s = dpi();
    if (size <= 0.0f) size = 22.0f * s;
    if (!color) color = accent();
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##pwr", ImVec2(size, size));
    if (clicked) *on = !*on;
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(std::floor(p.x + size * 0.5f) + 0.5f, std::floor(p.y + size * 0.5f) + 0.5f);
    const float r = size * 0.5f;
    if (*on && spec().glow > 0.0f) dl->AddCircleFilled(c, r + 2.5f * s, withAlpha(color, glowA(hov ? 60 : 36)), 28);   // glow
    if (spec().shadow > 0.0f) dl->AddCircleFilled(ImVec2(c.x, c.y + 1.0f), r, shade(120), 28);
    {
        const int v0 = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, r - 0.5f, IM_COL32(255, 255, 255, 255), 28);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r),
                                                      hov ? spec().pwrHover : spec().pwrHi, spec().pwrLo);
    }
    dl->AddCircle(c, r - 0.5f, *on ? withAlpha(color, 200) : hl(30), 28, 1.2f * s * std::max(1.0f, spec().border * 0.75f));
    DrawIcon(dl, Icon::Power, c, size * 0.7f, *on ? color : (hov ? col::text : col::textFaint));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip(*on ? "On - click to bypass" : "Bypassed - click to turn on");
    ImGui::PopID();
    return clicked;
}

bool Toggle(const char* label, int32_t* on, const char* tip, float width) {
    const float s = dpi();
    const StyleSpec& sp = spec();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const float h = ImGui::GetFrameHeight();
    const float w = width > 0.0f ? width : ts.x + 34.0f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(w, h));
    if (clicked) *on = !*on;
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect r(p, ImVec2(p.x + w, p.y + h));
    const ImU32 ac = accent();
    const ImVec2 led(std::floor(p.x + 13.0f * s) + 0.5f, std::floor(p.y + h * 0.5f) + 0.5f);
    float textX = p.x + 24.0f * s;
    ImU32 textCol = dis(*on ? col::white : col::textDim);
    switch (sp.toggle) {
    case ToggleKind::Led: {   // raised button with an LED
        buttonFace(dl, r, hov, held, 5.0f * s, *on ? dis(withAlpha(ac, 150)) : 0);
        if (*on) {
            if (sp.glow > 0.0f) dl->AddCircleFilled(led, 7.0f * s, dis(withAlpha(ac, glowA(50))), 20);
            dl->AddCircleFilled(led, 4.0f * s, dis(ac), 16);
            dl->AddCircleFilled(ImVec2(led.x - 1.0f * s, led.y - 1.2f * s), 1.3f * s, dis(IM_COL32(255, 255, 255, 170)), 8);
        } else {
            dl->AddCircleFilled(led, 4.0f * s, dis(sp.light ? col::panel3 : col::plotBg), 16);
            dl->AddCircle(led, 4.0f * s, dis(hl(46)), 16);
        }
        break;
    }
    case ToggleKind::Fill: {   // outlined pill, filled when on
        const float rnd = ctlRound(h, 5.0f * s);
        if (*on) dl->AddRectFilled(r.Min, r.Max, dis(hov ? mixCol(col::select, col::white, 0.12f) : col::select), rnd);
        else if (hov) dl->AddRectFilled(r.Min, r.Max, col::panel3, rnd);
        dl->AddRect(r.Min, r.Max, dis(col::border), rnd);
        if (*on) dl->AddCircleFilled(led, 3.0f * s, dis(col::onSelect), 12);
        else dl->AddCircle(led, 3.0f * s, dis(col::textDim), 12, 1.0f * s);
        textCol = dis(*on ? col::onSelect : col::textDim);
        break;
    }
    case ToggleKind::Switch: {   // slide switch
        const float tw = 26.0f * s, th = 15.0f * s;
        const ImRect tr(ImVec2(std::floor(p.x + 1.0f * s), std::floor(p.y + (h - th) * 0.5f)), ImVec2(std::floor(p.x + 1.0f * s) + tw, std::floor(p.y + (h - th) * 0.5f) + th));
        dl->AddRectFilled(tr.Min, tr.Max, dis(*on ? ac : hov ? mixCol(col::border, col::textFaint, 0.5f) : col::border), th * 0.5f);
        const ImVec2 kc(*on ? tr.Max.x - th * 0.5f : tr.Min.x + th * 0.5f, tr.GetCenter().y);
        dl->AddCircleFilled(ImVec2(kc.x, kc.y + 1.0f * s), th * 0.5f - 1.5f * s, IM_COL32(0, 0, 0, isDisabled() ? 10 : 50), 20);
        dl->AddCircleFilled(kc, th * 0.5f - 2.0f * s, dis(IM_COL32_WHITE), 20);
        textX = tr.Max.x + 7.0f * s;
        textCol = dis(*on || hov ? col::text : col::textDim);
        break;
    }
    case ToggleKind::Box: {   // flat button with a check box
        buttonFace(dl, r, hov, held, 5.0f * s, *on ? dis(withAlpha(ac, 220)) : 0);
        const float bh = 6.0f * s;
        const ImRect br(ImVec2(led.x - bh, led.y - bh), ImVec2(led.x + bh, led.y + bh));
        if (*on) {
            dl->AddRectFilled(br.Min, br.Max, dis(ac), uiRound(2.0f * s));
            DrawIcon(dl, Icon::Check, led, 13.0f * s, dis(col::onAccent));
        } else {
            dl->AddRect(br.Min, br.Max, dis(col::textDim), uiRound(2.0f * s), 0, borderPx());
        }
        textX = p.x + 26.0f * s;
        break;
    }
    case ToggleKind::Lever: {   // bat switch on the faceplate
        if (hov) dl->AddRectFilled(r.Min, r.Max, hl(12), uiRound(4.0f * s));
        const ImVec2 n(led.x, led.y);
        dl->AddCircleFilled(ImVec2(n.x, n.y + 1.0f * s), 7.0f * s, shade(110), 20);
        gradDisc(dl, n, 6.5f * s, dis(sp.knobRimHi), dis(sp.knobRimLo), 20);   // nut
        dl->AddCircleFilled(n, 3.6f * s, dis(IM_COL32(12, 12, 13, 255)), 16);
        const ImVec2 tipP(n.x, n.y + (*on ? -7.0f : 7.0f) * s);
        dl->AddLine(n, tipP, dis(sp.knobFaceLo), 4.6f * s);
        dl->AddLine(n, tipP, dis(sp.knobFaceHi), 2.6f * s);
        dl->AddCircleFilled(tipP, 2.9f * s, dis(sp.knobFaceHi), 12);
        dl->AddCircleFilled(ImVec2(tipP.x - 0.8f * s, tipP.y - 0.8f * s), 1.0f * s, dis(IM_COL32(255, 255, 255, 150)), 8);
        if (*on) textCol = dis(mixCol(ac, col::white, 0.35f));   // the legend lights up
        textX = p.x + 27.0f * s;
        break;
    }
    }
    dl->AddText(ImVec2(textX, std::floor(p.y + (h - ts.y) * 0.5f)), textCol, label, ImGui::FindRenderedTextEnd(label));
    if (tip) Tip(tip);
    return clicked;
}

bool TextButton(const char* label, Icon icon, const char* tip, float width, bool primary) {
    const float s = dpi();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const float h = ImGui::GetFrameHeight();
    const float iconW = icon != Icon::None ? h * 0.8f : 0.0f;
    const float w = width > 0.0f ? width : ts.x + iconW + 22.0f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect r(p, ImVec2(p.x + w, p.y + h));
    const ImU32 ac = accent();
    if (primary && !isDisabled()) {
        const float rnd = ctlRound(h, 5.0f * s);
        if (spec().shadow > 0.0f) dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.5f), shade(90), rnd);
        if (spec().selectFill) {
            dl->AddRectFilled(r.Min, r.Max, held ? mixCol(col::select, col::onSelect, 0.15f) : hov ? mixCol(col::select, col::white, 0.15f) : col::select, rnd);
            dl->AddRect(r.Min, r.Max, spec().hairline ? col::border : col::select, rnd, 0, borderPx());
        } else {
            GradRect(dl, r.Min, r.Max, mixCol(col::panel2, ac, held ? 0.35f : hov ? 0.62f : 0.5f),
                     mixCol(spec().light ? col::panel2 : col::panelLo, ac, held ? 0.3f : 0.36f), rnd);
            dl->AddRect(r.Min, r.Max, withAlpha(ac, 200), rnd, 0, borderPx());
        }
    } else {
        buttonFace(dl, r, hov, held, 5.0f * s);
    }
    const float total = ts.x + iconW;
    float x = std::floor(p.x + (w - total) * 0.5f);
    const float y = p.y + (held ? 1.0f : 0.0f);
    const ImU32 fg = dis(primary && spec().selectFill && !isDisabled() ? col::onSelect : primary || hov ? col::white : col::text);
    if (icon != Icon::None) {
        DrawIcon(dl, icon, ImVec2(std::floor(x + h * 0.32f) + 0.5f, std::floor(y + h * 0.5f) + 0.5f), h * 0.62f, fg);
        x += iconW;
    }
    dl->AddText(ImVec2(x, std::floor(y + (h - ts.y) * 0.5f)), fg, label, ImGui::FindRenderedTextEnd(label));
    if (tip) Tip(tip);
    return clicked;
}

bool ComboBegin(const char* id, const char* preview, float width) {
    const float s = dpi();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool disabled = isDisabled();
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleColor(ImGuiCol_Border, toVec4(spec().hairline ? col::border : hl(26)));
    const bool open = ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge | ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleColor();
    // Fade the preview out under the chevron, then draw the chevron (on the parent's draw list).
    const ImVec2 a(p.x + width - h - 6.0f * s, p.y + 1.0f), b(p.x + width - 1.0f, p.y + h - 1.0f);
    const ImU32 bg = col::field;
    dl->AddRectFilledMultiColor(a, ImVec2(a.x + 8.0f * s, b.y), bg & 0x00FFFFFF, bg, bg, bg & 0x00FFFFFF);
    dl->AddRectFilled(ImVec2(a.x + 8.0f * s, a.y), b, bg, std::max(0.0f, ImGui::GetStyle().FrameRounding - 1.0f), ImDrawFlags_RoundCornersRight);
    DrawIcon(dl, Icon::ChevronDown, ImVec2(std::floor(p.x + width - h * 0.5f) + 0.5f, std::floor(p.y + h * 0.5f) + 0.5f), 13.0f * s,
             disabled ? col::textFaint : col::textDim);
    return open;
}

bool Segmented(const char* id, int* value, const char* const* labels, int count, float width) {
    const float s = dpi();
    ImGui::PushID(id);
    ImGui::BeginGroup();
    const float h = ImGui::GetFrameHeight();
    float widths[12];
    count = std::min(count, 12);
    float total = 0.0f;
    for (int i = 0; i < count; ++i) {
        widths[i] = width > 0.0f ? std::floor(width / (float)count) : ImGui::CalcTextSize(labels[i]).x + 22.0f * s;
        total += widths[i];
    }
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImRect r(p, ImVec2(p.x + total, p.y + h));
    const StyleSpec& sp = spec();
    const float rnd = ctlRound(h, 5.0f * s);
    const bool chip = sp.panel == PanelKind::Card;   // selected segment is a raised chip on a track
    dl->AddRectFilled(r.Min, r.Max, dis(chip ? col::panel3 : col::well), rnd);
    bool changed = false;
    float x = p.x;
    const ImU32 ac = accent();
    for (int i = 0; i < count; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##seg", ImVec2(widths[i], h)) && *value != i) {
            *value = i;
            changed = true;
        }
        ImGui::PopID();
        const bool sel = *value == i, hov = ImGui::IsItemHovered();
        const ImRect sr(ImVec2(x, p.y), ImVec2(x + widths[i], p.y + h));
        const ImDrawFlags fl = count == 1 ? ImDrawFlags_RoundCornersAll
                               : i == 0   ? ImDrawFlags_RoundCornersLeft
                               : i == count - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
        if (sel && chip) {
            const ImRect cr(ImVec2(sr.Min.x + 2.0f * s, sr.Min.y + 2.0f * s), ImVec2(sr.Max.x - 2.0f * s, sr.Max.y - 2.0f * s));
            if (!isDisabled()) dl->AddRectFilled(ImVec2(cr.Min.x, cr.Min.y + 1.0f * s), ImVec2(cr.Max.x, cr.Max.y + 1.5f * s), shade(110), rnd - 2.0f * s);
            dl->AddRectFilled(cr.Min, cr.Max, dis(col::panel2), rnd - 2.0f * s);
        } else if (sel && sp.selectFill) {
            dl->AddRectFilled(sr.Min, sr.Max, dis(col::select), rnd, sp.pill ? ImDrawFlags_RoundCornersAll : fl);
        } else if (sel) {
            GradRect(dl, sr.Min, sr.Max, dis(mixCol(col::panel3, ac, 0.55f)), dis(mixCol(col::panel2, ac, 0.32f)), rnd, fl);
            dl->AddRect(sr.Min, sr.Max, dis(withAlpha(ac, 210)), rnd, fl, borderPx());
        } else if (hov) {
            dl->AddRectFilled(sr.Min, sr.Max, hl(14), rnd, fl);
        }
        if (i && !sel && *value != i - 1 && !chip) dl->AddLine(ImVec2(x, p.y + 5.0f * s), ImVec2(x, p.y + h - 5.0f * s), hl(24));
        textCentered(dl, sr.GetCenter(), dis(sel ? (sp.selectFill && !chip ? col::onSelect : col::white) : hov ? col::text : col::textDim), labels[i]);
        x += widths[i];
    }
    if (!chip) dl->AddRect(r.Min, r.Max, dis(sp.hairline ? col::border : hl(26)), rnd);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(r.GetSize());
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

// ------------------------------------------------------------------ meters

namespace {
ImU32 meterColor(float db) {
    if (db > -3.0f) return spec().meterR;
    if (db > -12.0f) return spec().meterY;
    return spec().meterG;
}
} // namespace

void VMeter(const char* label, float db, float holdDb, ImVec2 size, float markerDb, ImU32 markerColor) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float s = dpi();
    if (!markerColor) markerColor = accent();
    const float dbMin = -60.0f, dbMax = 0.0f;

    // Caption on top, peak readout under it, bar + scale below.
    ImGui::PushFont(fontSmallBold());
    char cap[32];
    textCentered(dl, ImVec2(p.x + size.x * 0.5f, p.y + 7.0f * s), col::textDim, spec().labelCase == LabelCase::Lower ? cased(label, cap, sizeof(cap)) : label);
    ImGui::PopFont();
    const ImRect rd(ImVec2(p.x, p.y + 17.0f * s), ImVec2(p.x + size.x, p.y + 37.0f * s));
    dl->AddRectFilled(rd.Min, rd.Max, col::well, uiRound(4.0f * s));
    dl->AddRect(rd.Min, rd.Max, spec().hairline ? col::wellBorder : hl(20), uiRound(4.0f * s));
    char b[16];
    if (holdDb > -99.0f) std::snprintf(b, sizeof(b), "%.1f", holdDb);
    else std::snprintf(b, sizeof(b), "-inf");
    ImGui::PushFont(fontSmall());
    textCentered(dl, rd.GetCenter(), holdDb > -0.3f ? meterColor(0.0f) : holdDb > -99.0f ? col::text : col::textFaint, b);
    ImGui::PopFont();

    const float top = rd.Max.y + 10.0f * s, bot = p.y + size.y - 4.0f * s;
    const float x0 = p.x + 1.0f * s, x1 = p.x + std::floor(size.x * 0.44f);
    auto y = [&](float d) { return bot - (std::clamp(d, dbMin, dbMax) - dbMin) / (dbMax - dbMin) * (bot - top); };
    const ImRect bar(ImVec2(x0, top - 2.0f * s), ImVec2(x1, bot + 2.0f * s));
    PlotFrame(dl, bar, PlotKind::Screen);
    const MeterKind mk = spec().meter;
    const float yl = y(db);
    float ix0 = x0 + 2.0f * s, ix1 = x1 - 2.0f * s;
    if (mk == MeterKind::Line) {   // thin bar on a faint track
        const float mid = std::floor((ix0 + ix1) * 0.5f), hw = std::max(1.5f * s, (ix1 - ix0) * 0.16f);
        ix0 = mid - hw, ix1 = mid + hw;
        dl->AddRectFilled(ImVec2(ix0, top), ImVec2(ix1, bot), hl(22));
    }
    if (db > dbMin) {
        const float y12 = y(-12.0f), y3 = y(-3.0f);
        GradRect(dl, ImVec2(ix0, std::max(yl, y12)), ImVec2(ix1, bot), spec().meterG, spec().meterGLo);
        if (yl < y12) dl->AddRectFilled(ImVec2(ix0, std::max(yl, y3)), ImVec2(ix1, y12), meterColor(-6.0f));
        if (yl < y3) dl->AddRectFilled(ImVec2(ix0, yl), ImVec2(ix1, y3), meterColor(0.0f));
        if (mk == MeterKind::Led) {   // fine LED segmentation
            const float step = 3.0f * s;
            for (float yy = bot - step; yy > yl; yy -= step)
                dl->AddLine(ImVec2(ix0, std::floor(yy) + 0.5f), ImVec2(ix1, std::floor(yy) + 0.5f), withAlpha(col::plotBg, 150));
        } else if (mk == MeterKind::Blocks) {   // chunky LED ladder
            const float step = 8.0f * s;
            for (float yy = bot - step; yy > yl - step; yy -= step)
                dl->AddRectFilled(ImVec2(ix0, std::floor(yy)), ImVec2(ix1, std::floor(yy) + 2.0f * s), col::plotBg);
        }
    }
    if (holdDb > dbMin) dl->AddRectFilled(ImVec2(ix0, y(holdDb) - 1.0f * s), ImVec2(ix1, y(holdDb) + 1.0f * s), meterColor(holdDb));
    PlotFrameBorder(dl, bar, PlotKind::Screen);
    ImGui::PushFont(fontTiny());
    for (float d = 0.0f; d >= -60.0f; d -= 6.0f) {
        const float yy = std::floor(y(d)) + 0.5f;
        const bool major = std::fmod(-d, 12.0f) < 0.5f;
        dl->AddLine(ImVec2(x1 + 2.0f * s, yy), ImVec2(x1 + (major ? 7.0f : 4.5f) * s, yy), major ? hl(90) : hl(45));
        if (major) {
            std::snprintf(b, sizeof(b), "%.0f", d);
            const ImVec2 ts = ImGui::CalcTextSize(b);
            dl->AddText(ImVec2(p.x + size.x - ts.x, std::floor(yy - ts.y * 0.5f)), col::textDim, b);
        }
    }
    ImGui::PopFont();
    if (markerDb > dbMin) {
        const float my = std::floor(y(markerDb)) + 0.5f;
        dl->AddLine(ImVec2(x0, my), ImVec2(x1 + 1.0f * s, my), markerColor, 1.5f * s);
        dl->AddTriangleFilled(ImVec2(x1 + 8.0f * s, my - 4.5f * s), ImVec2(x1 + 8.0f * s, my + 4.5f * s), ImVec2(x1 + 1.0f * s, my), markerColor);
    }
    ImGui::Dummy(size);
}

void HMeter(float db, float holdDb, ImVec2 size, bool scale) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float s = dpi();
    const float dbMin = -60.0f;
    const float scaleH = scale ? 18.0f * s : 0.0f;
    const ImRect bar(p, ImVec2(p.x + size.x, p.y + size.y - scaleH));
    auto x = [&](float d) { return bar.Min.x + 2.0f * s + (std::clamp(d, dbMin, 0.0f) - dbMin) / -dbMin * (bar.GetWidth() - 4.0f * s); };
    PlotFrame(dl, bar, PlotKind::Screen);
    const MeterKind mk = spec().meter;
    float y0 = bar.Min.y + 2.0f * s, y1 = bar.Max.y - 2.0f * s;
    if (mk == MeterKind::Line) {
        const float mid = std::floor((y0 + y1) * 0.5f), hh = std::max(1.5f * s, (y1 - y0) * 0.16f);
        y0 = mid - hh, y1 = mid + hh;
        dl->AddRectFilled(ImVec2(x(dbMin), y0), ImVec2(x(0.0f), y1), hl(22));
    }
    if (db > dbMin) {
        const float xl = x(db), x12 = x(-12.0f), x3 = x(-3.0f);
        const auto& hm = spec().hmeter;
        GradRect(dl, ImVec2(x(dbMin), y0), ImVec2(std::min(xl, x12), y1), hm[0][0], hm[0][1]);
        if (xl > x12) GradRect(dl, ImVec2(x12, y0), ImVec2(std::min(xl, x3), y1), hm[1][0], hm[1][1]);
        if (xl > x3) GradRect(dl, ImVec2(x3, y0), ImVec2(xl, y1), hm[2][0], hm[2][1]);
        if (mk == MeterKind::Led) {
            const float step = 4.0f * s;
            for (float xx = x(dbMin) + step; xx < xl; xx += step)
                dl->AddLine(ImVec2(std::floor(xx) + 0.5f, y0), ImVec2(std::floor(xx) + 0.5f, y1), withAlpha(col::plotBg, 130));
        } else if (mk == MeterKind::Blocks) {
            const float step = 10.0f * s;
            for (float xx = x(dbMin) + step; xx < xl + step; xx += step)
                dl->AddRectFilled(ImVec2(std::floor(xx) - 2.0f * s, y0), ImVec2(std::floor(xx), y1), col::plotBg);
        }
    }
    if (holdDb > dbMin) dl->AddRectFilled(ImVec2(x(holdDb) - 1.0f * s, y0), ImVec2(x(holdDb) + 1.0f * s, y1), col::white);
    PlotFrameBorder(dl, bar, PlotKind::Screen);
    if (scale) {
        ImGui::PushFont(fontTiny());
        for (float d = -60.0f; d <= 0.0f; d += 6.0f) {
            const float xx = std::floor(x(d)) + 0.5f;
            const bool major = std::fmod(-d, 12.0f) < 0.5f;
            dl->AddLine(ImVec2(xx, bar.Max.y + 2.0f * s), ImVec2(xx, bar.Max.y + (major ? 6.0f : 4.0f) * s), hl(major ? 90 : 45));
            if (major) {
                char b[8];
                std::snprintf(b, sizeof(b), "%.0f", d);
                const ImVec2 ts = ImGui::CalcTextSize(b);
                dl->AddText(ImVec2(std::clamp(std::floor(xx - ts.x * 0.5f), bar.Min.x, bar.Max.x - ts.x), bar.Max.y + 6.0f * s), col::textDim, b);
            }
        }
        ImGui::PopFont();
    }
    ImGui::Dummy(size);
}

// ------------------------------------------------------------------ text helpers

void Caption(const char* text) {
    ImGui::PushFont(fontSmallBold());
    ImGui::TextColored(toVec4(col::textDim), "%s", text);
    ImGui::PopFont();
}

void Tip(const char* text, bool delay) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | (delay ? ImGuiHoveredFlags_DelayNormal : ImGuiHoveredFlags_DelayShort))) return;
    if (!ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(340.0f * dpi());
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

std::string formatFreq(float hz) {
    char b[32];
    formatValue(b, sizeof(b), hz, Unit::Hz);
    return b;
}

// ------------------------------------------------------------------ surfaces

void GradRect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom, float rounding, ImDrawFlags flags) {
    if (b.x <= a.x || b.y <= a.y) return;
    if (rounding <= 0.0f) {
        dl->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
        return;
    }
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, top, rounding, flags);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, a, ImVec2(a.x, b.y), top, bottom);
}

float PanelHeaderH() { return std::floor(23.0f * dpi()); }

namespace {
void screw(ImDrawList* dl, ImVec2 c, float r, float angle) {
    dl->AddCircleFilled(ImVec2(c.x, c.y + 0.6f), r + 0.8f, IM_COL32(0, 0, 0, 150), 12);
    gradDisc(dl, c, r, spec().knobRimHi, mixCol(spec().knobRimLo, spec().knobRimHi, 0.35f), 12);
    const ImVec2 d(std::cos(angle) * r * 0.75f, std::sin(angle) * r * 0.75f);
    dl->AddLine(ImVec2(c.x - d.x, c.y - d.y), ImVec2(c.x + d.x, c.y + d.y), IM_COL32(0, 0, 0, 210), std::max(1.0f, r * 0.34f));
}
void screws(ImDrawList* dl, const ImRect& r, float inset, float rad) {
    const ImVec2 cs[4] = {ImVec2(r.Min.x + inset, r.Min.y + inset), ImVec2(r.Max.x - inset, r.Min.y + inset),
                          ImVec2(r.Min.x + inset, r.Max.y - inset), ImVec2(r.Max.x - inset, r.Max.y - inset)};
    for (int i = 0; i < 4; ++i) screw(dl, cs[i], rad, 0.6f + (float)i * 1.9f + r.Min.x * 0.013f);
}
// Faceplate bevel: light catches the top and left edge, the bottom and right fall into shadow.
void bevel(ImDrawList* dl, const ImRect& r, float rnd) {
    dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 220), rnd);
    dl->AddLine(ImVec2(r.Min.x + rnd + 1.0f, r.Min.y + 1.5f), ImVec2(r.Max.x - rnd - 1.0f, r.Min.y + 1.5f), hl(48));
    dl->AddLine(ImVec2(r.Min.x + 1.5f, r.Min.y + rnd + 1.0f), ImVec2(r.Min.x + 1.5f, r.Max.y - rnd - 1.0f), hl(22));
    dl->AddLine(ImVec2(r.Min.x + rnd + 1.0f, r.Max.y - 1.5f), ImVec2(r.Max.x - rnd - 1.0f, r.Max.y - 1.5f), IM_COL32(0, 0, 0, 90));
}
// Soft multi-layer shadow under a card.
void softShadow(ImDrawList* dl, const ImRect& r, float rnd, float s) {
    for (int i = 3; i >= 1; --i) {
        const float g = (float)i * 1.6f * s;
        dl->AddRectFilled(ImVec2(r.Min.x - g * 0.4f, r.Min.y + g * 0.5f), ImVec2(r.Max.x + g * 0.4f, r.Max.y + g * 1.1f), shade(30), rnd + g * 0.6f);
    }
}
bool isScreen(const ImRect& r, PlotKind kind) {
    const float lim = 60.0f * dpi();
    return kind == PlotKind::Screen || (kind == PlotKind::Auto && r.GetWidth() >= lim && r.GetHeight() >= lim);
}
float plotRound(const ImRect& r, bool screen) {
    const float lim = 60.0f * dpi();
    const bool big = r.GetWidth() >= lim && r.GetHeight() >= lim;
    const float base = uiRound(4.0f * dpi()) * (screen && big ? spec().screenRound : 1.0f);
    return std::min(base, big ? base : std::max(2.0f * dpi(), std::min(r.GetWidth(), r.GetHeight()) * 0.3f));
}
} // namespace

ImRect Panel(ImDrawList* dl, const ImRect& r, const char* title, ImU32 accentColor) {
    const float s = dpi();
    const StyleSpec& sp = spec();
    const float rnd = uiRound(6.0f * s);
    const float hh = PanelHeaderH();
    if (!accentColor) accentColor = accent();
    char cap[96];
    title = cased(title, cap, sizeof(cap));
    float textX = r.Min.x + 18.0f * s;
    ImU32 titleCol = col::panelTitle;
    switch (sp.panel) {
    case PanelKind::Bar:
    case PanelKind::Flat:
        if (sp.shadow > 0.0f) dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + 2.0f * s), shade(70), rnd);   // soft drop shadow
        GradRect(dl, r.Min, r.Max, col::panelHi, col::panelLo, rnd);
        GradRect(dl, r.Min, ImVec2(r.Max.x, r.Min.y + hh), col::headHi, col::headLo, rnd, ImDrawFlags_RoundCornersTop);
        dl->AddLine(ImVec2(r.Min.x + 1.0f, r.Min.y + hh), ImVec2(r.Max.x - 1.0f, r.Min.y + hh), col::borderDark, sp.panel == PanelKind::Flat ? borderPx() : 1.0f);
        dl->AddRect(r.Min, r.Max, col::panelBorder, rnd, 0, borderPx());
        if (sp.panel == PanelKind::Bar)
            dl->AddRectFilled(ImVec2(r.Min.x + 9.0f * s, r.Min.y + 7.0f * s), ImVec2(r.Min.x + 12.0f * s, r.Min.y + hh - 7.0f * s), accentColor, 1.0f * s);
        else   // a square marker instead of the tick
            dl->AddRectFilled(ImVec2(r.Min.x + 7.0f * s, r.Min.y + hh * 0.5f - 3.0f * s), ImVec2(r.Min.x + 13.0f * s, r.Min.y + hh * 0.5f + 3.0f * s), accentColor);
        break;
    case PanelKind::Outline:   // part of the body: just a hairline and a quiet caption
        dl->AddRect(r.Min, r.Max, col::panelBorder, rnd);
        dl->AddCircleFilled(ImVec2(r.Min.x + 14.0f * s, std::floor(r.Min.y + hh * 0.5f) + 1.0f * s), 2.2f * s, accentColor, 12);
        textX = r.Min.x + 22.0f * s;
        break;
    case PanelKind::Glass: {
        dl->AddRectFilled(r.Min, r.Max, col::panelLo, rnd);
        dl->AddRectFilledMultiColor(ImVec2(r.Min.x + rnd, r.Min.y + 1.0f), ImVec2(r.Max.x - rnd, r.Min.y + hh * 2.2f), withAlpha(accentColor, 26), withAlpha(accentColor, 26),
                                    withAlpha(accentColor, 0), withAlpha(accentColor, 0));   // light falling in from the top
        dl->AddRect(r.Min, r.Max, mixCol(col::panelBorder, accentColor, 0.30f), rnd);
        const float ly = std::floor(r.Min.y + hh) + 0.5f;
        dl->AddLine(ImVec2(r.Min.x + 9.0f * s, ly), ImVec2(r.Max.x - 9.0f * s, ly), withAlpha(accentColor, glowA(22)), 4.0f * s);
        dl->AddLine(ImVec2(r.Min.x + 9.0f * s, ly), ImVec2(r.Max.x - 9.0f * s, ly), withAlpha(accentColor, 170));
        textX = r.Min.x + 11.0f * s;
        titleCol = mixCol(accentColor, col::white, 0.25f);
        break;
    }
    case PanelKind::Card:
        softShadow(dl, r, rnd, s);
        dl->AddRectFilled(r.Min, r.Max, col::panel, rnd);
        dl->AddRect(r.Min, r.Max, col::panelBorder, rnd);
        dl->AddRectFilled(ImVec2(r.Min.x + 12.0f * s, r.Min.y + hh * 0.5f - 1.5f * s), ImVec2(r.Min.x + 22.0f * s, r.Min.y + hh * 0.5f + 1.5f * s), accentColor, 1.5f * s);   // short dash
        textX = r.Min.x + 28.0f * s;
        break;
    case PanelKind::Plate:
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + 2.5f * s), shade(110), rnd);
        GradRect(dl, r.Min, r.Max, col::panelHi, col::panelLo, rnd);
        bevel(dl, r, rnd);
        screws(dl, r, 5.5f * s, 2.6f * s);
        {   // engraved rule either side of nothing: one line under the caption
            const float ly = std::floor(r.Min.y + hh) + 0.5f;
            dl->AddLine(ImVec2(r.Min.x + 12.0f * s, ly), ImVec2(r.Max.x - 12.0f * s, ly), IM_COL32(0, 0, 0, 150));
            dl->AddLine(ImVec2(r.Min.x + 12.0f * s, ly + 1.0f), ImVec2(r.Max.x - 12.0f * s, ly + 1.0f), hl(26));
        }
        dl->AddRectFilled(ImVec2(r.Min.x + 14.0f * s, r.Min.y + hh * 0.5f - 2.5f * s), ImVec2(r.Min.x + 19.0f * s, r.Min.y + hh * 0.5f + 2.5f * s), accentColor);
        textX = r.Min.x + 25.0f * s;
        break;
    }
    ImGui::PushFont(sp.labelBold ? fontSmallBold() : fontSmall());
    const float textY = std::floor(r.Min.y + (hh - ImGui::GetFontSize()) * 0.5f);
    if (sp.panel == PanelKind::Plate) textTracked(dl, ImVec2(textX, textY + 1.0f), IM_COL32(0, 0, 0, 170), title, sp.tracking * s);   // engraved
    textTracked(dl, ImVec2(textX, textY), titleCol, title, sp.tracking * s);
    ImGui::PopFont();
    return ImRect(ImVec2(r.Min.x + 8.0f * s, r.Min.y + hh + 8.0f * s), ImVec2(r.Max.x - 8.0f * s, r.Max.y - 8.0f * s));
}

void PanelLegend(ImDrawList* dl, const ImRect& panel, float& x, ImU32 color, const char* text) {
    const float s = dpi();
    ImGui::PushFont(fontSmall());
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float cy = panel.Min.y + PanelHeaderH() * 0.5f;
    x -= ts.x + 12.0f * s;
    dl->AddText(ImVec2(std::floor(x), std::floor(cy - ts.y * 0.5f)), col::textDim, text);
    x -= 15.0f * s;
    dl->AddRectFilled(ImVec2(std::floor(x), std::floor(cy - 3.0f * s)), ImVec2(std::floor(x) + 10.0f * s, std::floor(cy + 3.0f * s)), color, uiRound(1.5f * s));
    ImGui::PopFont();
}

void PlotFrame(ImDrawList* dl, const ImRect& r, PlotKind kind) {
    const bool screen = isScreen(r, kind);
    dl->AddRectFilled(r.Min, r.Max, screen ? col::plotBg : col::well, plotRound(r, screen));
    if (screen) beginScreenInk();
}

void PlotFrameBorder(ImDrawList* dl, const ImRect& r, PlotKind kind) {
    const float s = dpi();
    const StyleSpec& sp = spec();
    const bool screen = isScreen(r, kind);
    const float rnd = plotRound(r, screen);
    const bool big = r.GetWidth() >= 60.0f * s && r.GetHeight() >= 60.0f * s;
    if (screen && big && sp.scanlines) {   // CRT scanlines + a faint vignette at the sides
        for (float y = r.Min.y + 1.0f; y < r.Max.y - 1.0f; y += 3.0f) dl->AddLine(ImVec2(r.Min.x + 1.0f, y), ImVec2(r.Max.x - 1.0f, y), IM_COL32(0, 0, 0, 46));
        const float vw = std::min(60.0f * s, r.GetWidth() * 0.2f);
        dl->AddRectFilledMultiColor(r.Min, ImVec2(r.Min.x + vw, r.Max.y), IM_COL32(0, 0, 0, 70), 0, 0, IM_COL32(0, 0, 0, 70));
        dl->AddRectFilledMultiColor(ImVec2(r.Max.x - vw, r.Min.y), r.Max, 0, IM_COL32(0, 0, 0, 70), IM_COL32(0, 0, 0, 70), 0);
    }
    if (screen) endScreenInk();
    if (screen && rnd > 5.5f * s) {
        // The content is clipped to the rectangle: paint the body back over the four corners.
        const ImVec2 cs[4] = {r.Min, ImVec2(r.Max.x, r.Min.y), r.Max, ImVec2(r.Min.x, r.Max.y)};
        for (int k = 0; k < 4; ++k) {
            const float sx = (k == 0 || k == 3) ? 1.0f : -1.0f, sy = k < 2 ? 1.0f : -1.0f;
            const ImVec2 o(cs[k].x - sx * 0.5f, cs[k].y - sy * 0.5f);   // cover the outer half pixel too
            const ImVec2 cc(cs[k].x + sx * rnd, cs[k].y + sy * rnd);
            ImVec2 pts[12];
            int n = 0;
            pts[n++] = o;
            const int seg = 8;
            for (int i = 0; i <= seg; ++i) {
                const float a = (float)i / (float)seg * kPiF * 0.5f;
                // from the point on the horizontal edge round to the point on the vertical edge
                pts[n++] = ImVec2(cc.x - sx * rnd * std::sin(a), cc.y - sy * rnd * std::cos(a));
            }
            pts[0] = o;
            // fan from the corner: convex pieces
            for (int i = 1; i + 1 < n; ++i) dl->AddTriangleFilled(pts[0], pts[i], pts[i + 1], col::panel);
        }
    }
    const int in = (int)(90.0f * sp.inset + 0.5f);
    if (in > 0)
        dl->AddRectFilledMultiColor(ImVec2(r.Min.x + 1.0f, r.Min.y + 1.0f), ImVec2(r.Max.x - 1.0f, std::min(r.Max.y, r.Min.y + 12.0f * s)),
                                    IM_COL32(0, 0, 0, in), IM_COL32(0, 0, 0, in), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
    if (screen && big && sp.bezel) {   // heavy frame with a lit lower lip
        dl->AddRect(ImVec2(r.Min.x - 1.0f, r.Min.y - 1.0f), ImVec2(r.Max.x + 1.0f, r.Max.y + 1.0f), IM_COL32(0, 0, 0, 255), rnd + 1.0f, 0, 3.0f * s);
        dl->AddLine(ImVec2(r.Min.x + rnd, r.Max.y + 1.5f * s + 0.5f), ImVec2(r.Max.x - rnd, r.Max.y + 1.5f * s + 0.5f), hl(40));
        return;
    }
    dl->AddRect(r.Min, r.Max, screen ? col::plotBorder : col::wellBorder, rnd, 0, borderPx());
    if (sp.inset > 0.0f && !sp.light)
        dl->AddLine(ImVec2(r.Min.x + 3.0f * s, r.Max.y + 0.5f), ImVec2(r.Max.x - 3.0f * s, r.Max.y + 0.5f), hl(22));
}

// ------------------------------------------------------------------ app chrome

void DrawChrome(ImDrawList* dl, const ImRect& r, Chrome kind, const ChromeState& st) {
    const float s = dpi();
    const StyleSpec& sp = spec();
    const ImU32 ac = st.accent ? st.accent : accent();
    // what the original look uses for each surface
    float base = 8.0f;
    int shadowA = 80;
    ImU32 top = col::barHi, bot = col::barLo, edge = col::barBorder;
    switch (kind) {
    case Chrome::TopBar: break;
    case Chrome::StatusBar: base = 6.0f, shadowA = 0, top = col::statusHi, bot = col::statusLo, edge = col::cardBorder; break;
    case Chrome::SidePanel: base = 7.0f, shadowA = 70, top = col::panelHi, bot = col::panelLo, edge = col::cardBorder; break;
    case Chrome::ModuleFrame: top = col::frameHi, bot = col::frameLo, edge = col::frameBorder; break;
    case Chrome::ChainCard:
        base = 6.0f, shadowA = 70;
        top = st.selected ? mixCol(col::cardSelHi, ac, 0.16f) : st.hovered ? col::cardHover : col::cardHi;
        bot = st.selected ? mixCol(col::cardSelLo, ac, 0.06f) : col::cardLo;
        edge = st.selected ? withAlpha(ac, 230) : col::frameBorder;
        break;
    }
    const float rnd = uiRound(base * s);
    const float edgeW = kind == Chrome::ChainCard && st.selected ? std::max(1.6f * s, borderPx()) : borderPx();
    const bool accentEdge = kind == Chrome::ModuleFrame || kind == Chrome::ChainCard;
    const ImU32 edgeAc = kind == Chrome::ChainCard ? withAlpha(ac, st.selected ? 255 : st.on ? 150 : 60) : ac;
    auto topEdge = [&](float h) {   // accent-colored top edge, clipped out of the rounded shape
        dl->PushClipRect(r.Min, ImVec2(r.Max.x, r.Min.y + h), true);
        dl->AddRectFilled(r.Min, ImVec2(r.Max.x, r.Min.y + 12.0f * s), edgeAc, rnd);
        dl->PopClipRect();
    };
    const float hy = r.Min.y + st.headerH;

    switch (sp.panel) {
    case PanelKind::Bar:
    case PanelKind::Flat:
        if (shadowA && sp.shadow > 0.0f)
            dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + (kind == Chrome::ModuleFrame ? 3.0f : 2.0f) * s), shade(shadowA), rnd);
        GradRect(dl, r.Min, r.Max, top, bot, rnd);
        if (kind == Chrome::ModuleFrame && st.headerH > 0.0f) {
            GradRect(dl, r.Min, ImVec2(r.Max.x, hy), mixCol(col::frameHeadHi, ac, 0.10f), col::frameHeadLo, rnd, ImDrawFlags_RoundCornersTop);
            dl->AddLine(ImVec2(r.Min.x + 1.0f, hy), ImVec2(r.Max.x - 1.0f, hy), col::borderDark);
        }
        if (kind == Chrome::ChainCard) {
            topEdge(3.0f * s);
            dl->AddRect(r.Min, r.Max, edge, rnd, 0, st.selected ? edgeW : borderPx() > 1.0f ? borderPx() : 1.0f);
        } else {
            dl->AddRect(r.Min, r.Max, edge, rnd, 0, borderPx());
            if (kind == Chrome::ModuleFrame) topEdge(3.0f * s);
            if (kind == Chrome::TopBar) dl->AddLine(ImVec2(r.Min.x + 8.0f * s, r.Min.y + 1.0f), ImVec2(r.Max.x - 8.0f * s, r.Min.y + 1.0f), hl(22));
        }
        break;
    case PanelKind::Outline:   // one matte body: hairlines only; the selected card is filled
        if (kind == Chrome::ChainCard && (st.selected || st.hovered)) dl->AddRectFilled(r.Min, r.Max, st.selected ? col::cardSelHi : col::cardHover, rnd);
        dl->AddRect(r.Min, r.Max, kind == Chrome::ChainCard && st.selected ? col::white : col::border, rnd, 0, kind == Chrome::ChainCard && st.selected ? 1.4f * s : 1.0f);
        if (kind == Chrome::ModuleFrame && st.headerH > 0.0f) dl->AddLine(ImVec2(r.Min.x + rnd, hy), ImVec2(r.Max.x - rnd, hy), col::border);
        if (kind == Chrome::ChainCard) dl->AddCircleFilled(ImVec2(r.Max.x - 10.0f * s, r.Min.y + 10.0f * s), 2.5f * s, edgeAc, 12);   // module color as a small dot
        break;
    case PanelKind::Glass: {
        const ImU32 tint = accentEdge ? ac : col::accent;
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + 3.0f * s), shade(shadowA ? shadowA : 60), rnd);
        GradRect(dl, r.Min, r.Max, top, bot, rnd);
        const float gh = kind == Chrome::ModuleFrame && st.headerH > 0.0f ? st.headerH * 1.6f : r.GetHeight() * 0.7f;
        const int ga = kind == Chrome::ChainCard ? (st.selected ? 70 : st.hovered ? 30 : 14) : 22;
        dl->AddRectFilledMultiColor(ImVec2(r.Min.x + rnd, r.Min.y + 1.0f), ImVec2(r.Max.x - rnd, r.Min.y + gh), withAlpha(tint, ga), withAlpha(tint, ga), withAlpha(tint, 0),
                                    withAlpha(tint, 0));
        if (kind == Chrome::ChainCard && st.selected) dl->AddRect(ImVec2(r.Min.x - 1.5f * s, r.Min.y - 1.5f * s), ImVec2(r.Max.x + 1.5f * s, r.Max.y + 1.5f * s), withAlpha(ac, glowA(34)), rnd + 1.5f * s, 0, 3.0f * s);
        dl->AddRect(r.Min, r.Max, kind == Chrome::ChainCard ? (st.selected ? ac : mixCol(col::frameBorder, ac, st.on ? 0.35f : 0.1f)) : mixCol(edge, tint, 0.30f), rnd, 0, edgeW);
        if (kind == Chrome::ModuleFrame && st.headerH > 0.0f) {
            dl->AddLine(ImVec2(r.Min.x + rnd, hy), ImVec2(r.Max.x - rnd, hy), withAlpha(ac, glowA(24)), 5.0f * s);
            dl->AddLine(ImVec2(r.Min.x + rnd, hy), ImVec2(r.Max.x - rnd, hy), withAlpha(ac, 200));
        }
        break;
    }
    case PanelKind::Card:
        softShadow(dl, r, rnd, s);
        dl->AddRectFilled(r.Min, r.Max, kind == Chrome::ChainCard && st.selected ? col::cardSelHi : top, rnd);
        if (kind == Chrome::ModuleFrame && st.headerH > 0.0f) dl->AddLine(ImVec2(r.Min.x + 14.0f * s, hy), ImVec2(r.Max.x - 14.0f * s, hy), col::border);
        dl->AddRect(r.Min, r.Max, kind == Chrome::ChainCard && st.selected ? ac : edge, rnd, 0, kind == Chrome::ChainCard && st.selected ? 1.6f * s : 1.0f);
        if (kind == Chrome::ChainCard) {   // module color as a short bar under the card's top edge
            dl->AddRectFilled(ImVec2(r.Min.x + 14.0f * s, r.Max.y - 3.0f * s), ImVec2(r.Max.x - 14.0f * s, r.Max.y - 1.0f * s), withAlpha(edgeAc, st.selected ? 255 : (int)(edgeAc >> 24) * 3 / 4), 1.0f * s);
        } else if (kind == Chrome::ModuleFrame) {
            dl->AddRectFilled(ImVec2(r.Min.x + 14.0f * s, r.Min.y + st.headerH - 1.5f * s), ImVec2(r.Min.x + 150.0f * s, r.Min.y + st.headerH + 0.5f * s), ac, 1.0f * s);
        }
        break;
    case PanelKind::Plate:
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + 3.0f * s), shade(120), rnd);
        GradRect(dl, r.Min, r.Max, top, bot, rnd);
        if (kind == Chrome::ModuleFrame && st.headerH > 0.0f) {
            GradRect(dl, r.Min, ImVec2(r.Max.x, hy), mixCol(col::frameHeadHi, ac, 0.06f), col::frameHeadLo, rnd, ImDrawFlags_RoundCornersTop);
            dl->AddLine(ImVec2(r.Min.x + 1.0f, hy), ImVec2(r.Max.x - 1.0f, hy), IM_COL32(0, 0, 0, 200));
            dl->AddLine(ImVec2(r.Min.x + 1.0f, hy + 1.0f), ImVec2(r.Max.x - 1.0f, hy + 1.0f), hl(28));
        }
        bevel(dl, r, rnd);
        if (kind == Chrome::ChainCard) {
            // a lamp strip along the top instead of screws
            dl->AddRectFilled(ImVec2(r.Min.x + 8.0f * s, r.Min.y + 3.0f * s), ImVec2(r.Max.x - 8.0f * s, r.Min.y + 5.5f * s), IM_COL32(0, 0, 0, 200), 1.0f * s);
            dl->AddRectFilled(ImVec2(r.Min.x + 9.0f * s, r.Min.y + 3.5f * s), ImVec2(r.Max.x - 9.0f * s, r.Min.y + 5.0f * s), edgeAc, 1.0f * s);
            if (st.selected) dl->AddRect(r.Min, r.Max, ac, rnd, 0, 1.6f * s);
        } else if (kind != Chrome::StatusBar) {
            screws(dl, r, 6.5f * s, 3.0f * s);
        }
        break;
    }
}

void DashedHLine(ImDrawList* dl, float x0, float x1, float y, ImU32 c, float th) {
    const float dash = 6.0f * dpi(), gap = 4.0f * dpi();
    for (float x = x0; x < x1; x += dash + gap) dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + dash, x1), y), c, th);
}
void DashedVLine(ImDrawList* dl, float x, float y0, float y1, ImU32 c, float th) {
    const float dash = 6.0f * dpi(), gap = 4.0f * dpi();
    for (float y = y0; y < y1; y += dash + gap) dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + dash, y1)), c, th);
}

// ------------------------------------------------------------------ axes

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
    ImGui::PushFont(fontTiny());
    for (float dec = 10.0f; dec <= 10000.0f; dec *= 10.0f) {
        for (int m = 1; m <= 9; ++m) {
            const float f = dec * (float)m;
            if (f < fx.fmin || f > fx.fmax) continue;
            const float x = std::floor(fx.toX(f)) + 0.5f;
            const bool major = m == 1 || m == 2 || m == 5;
            dl->AddLine(ImVec2(x, yTop), ImVec2(x, yBottom), major ? col::gridStrong : col::grid);
            if (labels && major && f > 20.0f && f < 20000.0f) {
                char b[16];
                if (f >= 1000.0f) std::snprintf(b, sizeof(b), "%.0fk", f / 1000.0f);
                else std::snprintf(b, sizeof(b), "%.0f", f);
                dl->AddText(ImVec2(x + 3.0f * s, yBottom - 15.0f * s), col::textDim, b);
            }
        }
    }
    ImGui::PopFont();
}

} // namespace gib::ui
