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

// Dim colors of custom-drawn widgets inside BeginDisabled().
ImU32 dis(ImU32 c) {
    if (!isDisabled()) return c;
    return withAlpha(c, (int)((float)(c >> 24) * 0.35f));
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
        else std::snprintf(buf, size, "%.1f Hz", v);
        break;
    case Unit::Percent: std::snprintf(buf, size, "%.0f %%", v * 100.0f); break;
    case Unit::Ratio: std::snprintf(buf, size, "%.1f:1", v); break;
    case Unit::Q: std::snprintf(buf, size, "%.2f", v); break;
    case Unit::Bipolar: std::snprintf(buf, size, "%+.2f", std::fabs(v) < 0.005f ? 0.0f : v); break;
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
    const ImVec2 c(std::floor(pos.x + w * 0.5f), std::floor(pos.y + 9.0f * s + R));
    const float labelY = c.y + R + 12.0f * s;
    const float valueY = std::floor(labelY + ImGui::GetFontSize() * 0.87f + 3.0f * s);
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
        ImGui::PushStyleColor(ImGuiCol_FrameBg, toVec4(col::plotBg));
        ImGui::PushStyleColor(ImGuiCol_Border, toVec4(color));
        const bool enter = ImGui::InputText("##edit", g_editBuf, sizeof(g_editBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        if (enter) {   // Enter commits
            float nv;
            if (parseValue(g_editBuf, unit, &nv)) {
                *v = std::clamp(nv, vmin, vmax);
                changed = true;
            }
            g_editId = 0;
        } else if (ImGui::IsItemDeactivated()) {   // Esc or clicking elsewhere cancels
            g_editId = 0;
        }
    } else {
        ImGui::SetCursorScreenPos(vr.Min);
        if (ImGui::InvisibleButton("##value", vr.GetSize())) beginEdit = true;
        valueHovered = ImGui::IsItemHovered();
        if (valueHovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
            Tip("Click to type a value. Enter = apply, Esc = cancel.\nUnits are optional: 1.2k, 1200 hz, -3 db, 50%.");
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

    // ---- draw: tick scale
    const float a0 = 0.75f * kPiF, a1 = 2.25f * kPiF;
    const int ticks = 11;
    for (int i = 0; i < ticks; ++i) {
        const float a = a0 + (a1 - a0) * (float)i / (float)(ticks - 1);
        const bool major = i == 0 || i == ticks - 1 || i == ticks / 2;
        const float r0 = R + 2.5f * s, r1 = R + (major ? 6.5f : 5.0f) * s;
        const ImVec2 d(std::cos(a), std::sin(a));
        dl->AddLine(ImVec2(c.x + d.x * r0, c.y + d.y * r0), ImVec2(c.x + d.x * r1, c.y + d.y * r1),
                    dis(major ? IM_COL32(255, 255, 255, 120) : IM_COL32(255, 255, 255, 55)), (major ? 1.4f : 1.0f) * s);
    }
    ImGui::PushFont(fontTiny());
    {
        char b[16];
        const float ey = std::floor(c.y + R * 0.72f + 5.0f * s), ex = R * 0.72f + 8.0f * s;
        compact(b, sizeof(b), vmin, unit);
        ImVec2 ts = ImGui::CalcTextSize(b);
        // keep both end labels inside this knob's own cell so neighbours never touch
        dl->AddText(ImVec2(std::floor(std::max(pos.x + 2.0f * s, c.x - ex - ts.x * 0.8f)), ey), dis(col::textFaint), b);
        compact(b, sizeof(b), vmax, unit);
        ts = ImGui::CalcTextSize(b);
        dl->AddText(ImVec2(std::floor(std::min(pos.x + w - 2.0f * s - ts.x, c.x + ex - ts.x * 0.2f)), ey), dis(col::textFaint), b);
    }
    ImGui::PopFont();

    // ---- draw: value arc in a groove
    const float ra = R - 2.0f * s;
    const float thick = 3.6f * s;
    dl->PathArcTo(c, ra, a0, a1, 40);
    dl->PathStroke(IM_COL32(5, 6, 8, 255), 0, thick + 2.0f * s);
    dl->PathArcTo(c, ra, a0, a1, 40);
    dl->PathStroke(dis(IM_COL32(44, 49, 60, 255)), 0, thick);
    const bool bipolar = scale == Scale::Linear && vmin < 0.0f && vmax > 0.0f;
    const float tz = bipolar ? toNorm(0.0f, vmin, vmax, scale) : 0.0f;
    const float va = a0 + t * (a1 - a0), za = a0 + tz * (a1 - a0);
    if (std::fabs(va - za) > 0.012f) {
        if (!disabled && (active || hovered)) {
            dl->PathArcTo(c, ra, std::min(va, za), std::max(va, za), 40);
            dl->PathStroke(withAlpha(color, 60), 0, thick + 4.0f * s);
        }
        dl->PathArcTo(c, ra, std::min(va, za), std::max(va, za), 40);
        dl->PathStroke(dis(color), 0, thick);
    }
    if (bipolar) {   // center detent
        const ImVec2 d(std::cos(za), std::sin(za));
        dl->AddLine(ImVec2(c.x + d.x * (ra - thick * 0.5f), c.y + d.y * (ra - thick * 0.5f)),
                    ImVec2(c.x + d.x * (ra + thick * 0.5f), c.y + d.y * (ra + thick * 0.5f)), dis(col::white), 1.2f * s);
    }

    // ---- draw: body (drop shadow, lit rim, graded face, pointer)
    const float rb = R - 6.5f * s;
    dl->AddCircleFilled(ImVec2(c.x, c.y + 2.5f * s), rb + 1.5f * s, IM_COL32(0, 0, 0, disabled ? 40 : 110), 36);
    {
        const int v0 = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, rb, IM_COL32(255, 255, 255, 255), 36);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - rb), ImVec2(c.x, c.y + rb),
                                                      dis(IM_COL32(110, 119, 138, 255)), dis(IM_COL32(20, 23, 29, 255)));
        const int v1 = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, rb - 1.4f * s, IM_COL32(255, 255, 255, 255), 36);
        const ImU32 top = active ? IM_COL32(76, 84, 101, 255) : hovered ? IM_COL32(68, 75, 91, 255) : IM_COL32(60, 66, 81, 255);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v1, dl->VtxBuffer.Size, ImVec2(c.x, c.y - rb), ImVec2(c.x, c.y + rb), dis(top),
                                                      dis(IM_COL32(30, 34, 42, 255)));
    }
    const ImVec2 dir(std::cos(va), std::sin(va));
    const ImVec2 pa(c.x + dir.x * rb * 0.38f, c.y + dir.y * rb * 0.38f), pb(c.x + dir.x * (rb - 3.0f * s), c.y + dir.y * (rb - 3.0f * s));
    dl->AddLine(pa, pb, dis(col::white), 2.2f * s);
    dl->AddCircleFilled(pb, 1.1f * s, dis(col::white), 8);

    // ---- draw: caption + value box
    ImGui::PushFont(fontSmallBold());
    textCentered(dl, ImVec2(c.x, labelY + ImGui::GetFontSize() * 0.5f - 1.0f * s), dis(hovered || active ? col::text : col::textDim), label);
    ImGui::PopFont();
    if (!editing) {
        dl->AddRectFilled(vr.Min, vr.Max, dis(col::plotBg), 4.0f * s);
        dl->AddRect(vr.Min, vr.Max, valueHovered && !disabled ? withAlpha(color, 200) : dis(IM_COL32(255, 255, 255, 22)), 4.0f * s);
        char buf[48];
        formatValue(buf, sizeof(buf), *v, unit);
        textCentered(dl, vr.GetCenter(), dis(active || hovered || valueHovered ? col::white : col::text), buf);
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
    }
}

namespace {
// Raised button face shared by icon/text buttons.
void buttonFace(ImDrawList* dl, const ImRect& r, bool hov, bool held, float rounding, ImU32 rim = 0) {
    const ImU32 top = held ? IM_COL32(30, 34, 42, 255) : hov ? IM_COL32(64, 71, 87, 255) : IM_COL32(50, 56, 69, 255);
    const ImU32 bot = held ? IM_COL32(38, 43, 53, 255) : hov ? IM_COL32(44, 50, 62, 255) : IM_COL32(33, 37, 46, 255);
    dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.5f), IM_COL32(0, 0, 0, 90), rounding);
    GradRect(dl, r.Min, r.Max, dis(top), dis(bot), rounding);
    dl->AddRect(r.Min, r.Max, rim ? rim : dis(IM_COL32(255, 255, 255, 24)), rounding);
}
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
    else if (hov) dl->AddRectFilled(r.Min, r.Max, IM_COL32(255, 255, 255, 18), 5.0f * s);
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
    if (*on) dl->AddCircleFilled(c, r + 2.5f * s, withAlpha(color, hov ? 60 : 36), 28);   // glow
    dl->AddCircleFilled(ImVec2(c.x, c.y + 1.0f), r, IM_COL32(0, 0, 0, 120), 28);
    {
        const int v0 = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, r - 0.5f, IM_COL32(255, 255, 255, 255), 28);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r),
                                                      hov ? IM_COL32(66, 73, 89, 255) : IM_COL32(50, 56, 69, 255), IM_COL32(26, 29, 36, 255));
    }
    dl->AddCircle(c, r - 0.5f, *on ? withAlpha(color, 200) : IM_COL32(255, 255, 255, 30), 28, 1.2f * s);
    DrawIcon(dl, Icon::Power, c, size * 0.7f, *on ? color : (hov ? col::text : col::textFaint));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip(*on ? "On - click to bypass" : "Bypassed - click to turn on");
    ImGui::PopID();
    return clicked;
}

bool Toggle(const char* label, int32_t* on, const char* tip, float width) {
    const float s = dpi();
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
    buttonFace(dl, r, hov, held, 5.0f * s, *on ? dis(withAlpha(ac, 150)) : 0);
    const ImVec2 led(std::floor(p.x + 13.0f * s) + 0.5f, std::floor(p.y + h * 0.5f) + 0.5f);
    if (*on) {
        dl->AddCircleFilled(led, 7.0f * s, dis(withAlpha(ac, 50)), 20);
        dl->AddCircleFilled(led, 4.0f * s, dis(ac), 16);
        dl->AddCircleFilled(ImVec2(led.x - 1.0f * s, led.y - 1.2f * s), 1.3f * s, dis(IM_COL32(255, 255, 255, 170)), 8);
    } else {
        dl->AddCircleFilled(led, 4.0f * s, dis(IM_COL32(10, 12, 15, 255)), 16);
        dl->AddCircle(led, 4.0f * s, dis(IM_COL32(255, 255, 255, 46)), 16);
    }
    dl->AddText(ImVec2(p.x + 24.0f * s, std::floor(p.y + (h - ts.y) * 0.5f)), dis(*on ? col::white : col::textDim), label,
                ImGui::FindRenderedTextEnd(label));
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
        dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 1.0f), ImVec2(r.Max.x, r.Max.y + 1.5f), IM_COL32(0, 0, 0, 90), 5.0f * s);
        GradRect(dl, r.Min, r.Max, mixCol(col::panel2, ac, held ? 0.35f : hov ? 0.62f : 0.5f), mixCol(col::panelLo, ac, held ? 0.3f : 0.36f), 5.0f * s);
        dl->AddRect(r.Min, r.Max, withAlpha(ac, 200), 5.0f * s);
    } else {
        buttonFace(dl, r, hov, held, 5.0f * s);
    }
    const float total = ts.x + iconW;
    float x = std::floor(p.x + (w - total) * 0.5f);
    const float y = p.y + (held ? 1.0f : 0.0f);
    const ImU32 fg = dis(primary || hov ? col::white : col::text);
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
    ImGui::PushStyleColor(ImGuiCol_Border, toVec4(IM_COL32(255, 255, 255, 26)));
    const bool open = ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge | ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleColor();
    // Fade the preview out under the chevron, then draw the chevron (on the parent's draw list).
    const ImVec2 a(p.x + width - h - 6.0f * s, p.y + 1.0f), b(p.x + width - 1.0f, p.y + h - 1.0f);
    const ImU32 bg = IM_COL32(15, 17, 22, 255);
    dl->AddRectFilledMultiColor(a, ImVec2(a.x + 8.0f * s, b.y), bg & 0x00FFFFFF, bg, bg, bg & 0x00FFFFFF);
    dl->AddRectFilled(ImVec2(a.x + 8.0f * s, a.y), b, bg, 4.0f * s, ImDrawFlags_RoundCornersRight);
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
    const float rnd = 5.0f * s;
    dl->AddRectFilled(r.Min, r.Max, dis(col::plotBg), rnd);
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
        if (sel) {
            GradRect(dl, sr.Min, sr.Max, dis(mixCol(col::panel3, ac, 0.55f)), dis(mixCol(col::panel2, ac, 0.32f)), rnd, fl);
            dl->AddRect(sr.Min, sr.Max, dis(withAlpha(ac, 210)), rnd, fl);
        } else if (hov) {
            dl->AddRectFilled(sr.Min, sr.Max, IM_COL32(255, 255, 255, 14), rnd, fl);
        }
        if (i && !sel && *value != i - 1) dl->AddLine(ImVec2(x, p.y + 5.0f * s), ImVec2(x, p.y + h - 5.0f * s), IM_COL32(255, 255, 255, 24));
        textCentered(dl, sr.GetCenter(), dis(sel ? col::white : hov ? col::text : col::textDim), labels[i]);
        x += widths[i];
    }
    dl->AddRect(r.Min, r.Max, dis(IM_COL32(255, 255, 255, 26)), rnd);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(r.GetSize());
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

// ------------------------------------------------------------------ meters

namespace {
ImU32 meterColor(float db) {
    if (db > -3.0f) return IM_COL32(244, 84, 84, 255);
    if (db > -12.0f) return IM_COL32(242, 204, 82, 255);
    return IM_COL32(74, 214, 142, 255);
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
    textCentered(dl, ImVec2(p.x + size.x * 0.5f, p.y + 7.0f * s), col::textDim, label);
    ImGui::PopFont();
    const ImRect rd(ImVec2(p.x, p.y + 17.0f * s), ImVec2(p.x + size.x, p.y + 37.0f * s));
    dl->AddRectFilled(rd.Min, rd.Max, col::plotBg, 4.0f * s);
    dl->AddRect(rd.Min, rd.Max, IM_COL32(255, 255, 255, 20), 4.0f * s);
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
    PlotFrame(dl, bar);
    const float yl = y(db);
    const float ix0 = x0 + 2.0f * s, ix1 = x1 - 2.0f * s;
    if (db > dbMin) {
        const float y12 = y(-12.0f), y3 = y(-3.0f);
        GradRect(dl, ImVec2(ix0, std::max(yl, y12)), ImVec2(ix1, bot), IM_COL32(74, 214, 142, 255), IM_COL32(40, 150, 110, 255));
        if (yl < y12) dl->AddRectFilled(ImVec2(ix0, std::max(yl, y3)), ImVec2(ix1, y12), meterColor(-6.0f));
        if (yl < y3) dl->AddRectFilled(ImVec2(ix0, yl), ImVec2(ix1, y3), meterColor(0.0f));
        const float step = 3.0f * s;   // LED segmentation
        for (float yy = bot - step; yy > yl; yy -= step)
            dl->AddLine(ImVec2(ix0, std::floor(yy) + 0.5f), ImVec2(ix1, std::floor(yy) + 0.5f), IM_COL32(9, 11, 14, 150));
    }
    if (holdDb > dbMin) dl->AddRectFilled(ImVec2(ix0, y(holdDb) - 1.0f * s), ImVec2(ix1, y(holdDb) + 1.0f * s), meterColor(holdDb));
    PlotFrameBorder(dl, bar);
    ImGui::PushFont(fontTiny());
    for (float d = 0.0f; d >= -60.0f; d -= 6.0f) {
        const float yy = std::floor(y(d)) + 0.5f;
        const bool major = std::fmod(-d, 12.0f) < 0.5f;
        dl->AddLine(ImVec2(x1 + 2.0f * s, yy), ImVec2(x1 + (major ? 7.0f : 4.5f) * s, yy), major ? IM_COL32(255, 255, 255, 90) : IM_COL32(255, 255, 255, 45));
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
    PlotFrame(dl, bar);
    const float y0 = bar.Min.y + 2.0f * s, y1 = bar.Max.y - 2.0f * s;
    if (db > dbMin) {
        const float xl = x(db), x12 = x(-12.0f), x3 = x(-3.0f);
        GradRect(dl, ImVec2(x(dbMin), y0), ImVec2(std::min(xl, x12), y1), IM_COL32(88, 226, 156, 255), IM_COL32(44, 160, 116, 255));
        if (xl > x12) GradRect(dl, ImVec2(x12, y0), ImVec2(std::min(xl, x3), y1), IM_COL32(250, 214, 96, 255), IM_COL32(200, 160, 60, 255));
        if (xl > x3) GradRect(dl, ImVec2(x3, y0), ImVec2(xl, y1), IM_COL32(250, 96, 96, 255), IM_COL32(200, 60, 60, 255));
        const float step = 4.0f * s;
        for (float xx = x(dbMin) + step; xx < xl; xx += step)
            dl->AddLine(ImVec2(std::floor(xx) + 0.5f, y0), ImVec2(std::floor(xx) + 0.5f, y1), IM_COL32(9, 11, 14, 130));
    }
    if (holdDb > dbMin) dl->AddRectFilled(ImVec2(x(holdDb) - 1.0f * s, y0), ImVec2(x(holdDb) + 1.0f * s, y1), col::white);
    PlotFrameBorder(dl, bar);
    if (scale) {
        ImGui::PushFont(fontTiny());
        for (float d = -60.0f; d <= 0.0f; d += 6.0f) {
            const float xx = std::floor(x(d)) + 0.5f;
            const bool major = std::fmod(-d, 12.0f) < 0.5f;
            dl->AddLine(ImVec2(xx, bar.Max.y + 2.0f * s), ImVec2(xx, bar.Max.y + (major ? 6.0f : 4.0f) * s), IM_COL32(255, 255, 255, major ? 90 : 45));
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

ImRect Panel(ImDrawList* dl, const ImRect& r, const char* title, ImU32 accentColor) {
    const float s = dpi();
    const float rnd = 6.0f * s;
    const float hh = PanelHeaderH();
    if (!accentColor) accentColor = accent();
    dl->AddRectFilled(ImVec2(r.Min.x, r.Min.y + 2.0f * s), ImVec2(r.Max.x, r.Max.y + 2.0f * s), IM_COL32(0, 0, 0, 70), rnd);   // soft drop shadow
    GradRect(dl, r.Min, r.Max, col::panelHi, col::panelLo, rnd);
    GradRect(dl, r.Min, ImVec2(r.Max.x, r.Min.y + hh), IM_COL32(47, 53, 65, 255), IM_COL32(36, 41, 51, 255), rnd, ImDrawFlags_RoundCornersTop);
    dl->AddLine(ImVec2(r.Min.x + 1.0f, r.Min.y + hh), ImVec2(r.Max.x - 1.0f, r.Min.y + hh), col::borderDark);
    dl->AddRect(r.Min, r.Max, IM_COL32(62, 69, 84, 255), rnd);
    dl->AddRectFilled(ImVec2(r.Min.x + 9.0f * s, r.Min.y + 7.0f * s), ImVec2(r.Min.x + 12.0f * s, r.Min.y + hh - 7.0f * s), accentColor, 1.0f * s);
    ImGui::PushFont(fontSmallBold());
    dl->AddText(ImVec2(r.Min.x + 18.0f * s, std::floor(r.Min.y + (hh - ImGui::GetFontSize()) * 0.5f)), IM_COL32(196, 203, 216, 255), title);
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
    dl->AddRectFilled(ImVec2(std::floor(x), std::floor(cy - 3.0f * s)), ImVec2(std::floor(x) + 10.0f * s, std::floor(cy + 3.0f * s)), color, 1.5f * s);
    ImGui::PopFont();
}

void PlotFrame(ImDrawList* dl, const ImRect& r) { dl->AddRectFilled(r.Min, r.Max, col::plotBg, 4.0f * dpi()); }

void PlotFrameBorder(ImDrawList* dl, const ImRect& r) {
    const float s = dpi();
    // Inner shadow at the top + a faint light catch under the bottom edge: reads as recessed glass.
    dl->AddRectFilledMultiColor(ImVec2(r.Min.x + 1.0f, r.Min.y + 1.0f), ImVec2(r.Max.x - 1.0f, std::min(r.Max.y, r.Min.y + 12.0f * s)),
                                IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
    dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 255), 4.0f * s);
    dl->AddLine(ImVec2(r.Min.x + 3.0f * s, r.Max.y + 0.5f), ImVec2(r.Max.x - 3.0f * s, r.Max.y + 0.5f), IM_COL32(255, 255, 255, 22));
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
