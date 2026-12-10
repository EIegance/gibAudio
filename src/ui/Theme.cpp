#include "ui/Theme.h"
#include <windows.h>
#include <algorithm>
#include <string>

namespace gib::ui {

namespace {
ImFont* g_tiny = nullptr;
ImFont* g_small = nullptr;
ImFont* g_smallBold = nullptr;
ImFont* g_bold = nullptr;
ImFont* g_title = nullptr;
ImFont* g_big = nullptr;
ImU32 g_accent = col::accent;
} // namespace

ImFont* fontTiny() { return g_tiny; }
ImFont* fontSmall() { return g_small; }
ImFont* fontSmallBold() { return g_smallBold; }
ImFont* fontBold() { return g_bold; }
ImFont* fontTitle() { return g_title; }
ImFont* fontBig() { return g_big; }

ImU32 withAlpha(ImU32 c, int alpha) { return (c & 0x00FFFFFFu) | ((ImU32)std::clamp(alpha, 0, 255) << 24); }

ImU32 mixCol(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int shift) {
        const float x = (float)((a >> shift) & 0xFF), y = (float)((b >> shift) & 0xFF);
        return (ImU32)(x + (y - x) * t + 0.5f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

ImU32 bandColor(int i, int alpha) {
    static const ImU32 base[] = {
        IM_COL32(255, 99, 99, 255),  IM_COL32(255, 168, 64, 255), IM_COL32(240, 220, 80, 255),
        IM_COL32(120, 220, 110, 255), IM_COL32(56, 214, 196, 255), IM_COL32(80, 160, 255, 255),
        IM_COL32(160, 120, 255, 255), IM_COL32(240, 110, 200, 255),
    };
    return withAlpha(base[i & 7], alpha);
}

ImU32 moduleColor(int module, int alpha) {
    static const ImU32 base[] = {
        IM_COL32(110, 158, 255, 255),   // Input: blue
        IM_COL32(170, 140, 255, 255),   // Denoise: violet
        IM_COL32(56, 214, 196, 255),    // Gate: teal
        IM_COL32(242, 204, 82, 255),    // EQ: gold
        IM_COL32(255, 150, 66, 255),    // Compressor: orange
        IM_COL32(255, 98, 140, 255),    // Color: pink-red
        IM_COL32(126, 217, 120, 255),   // Output: green
    };
    if (module < 0 || module >= (int)(sizeof(base) / sizeof(base[0]))) return withAlpha(col::accent, alpha);
    return withAlpha(base[module], alpha);
}

ImVec4 toVec4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

void setAccent(ImU32 c) {
    g_accent = c;
    // Keep stock ImGui widgets (combos, selectables, text selection) on the accent too.
    ImVec4* cl = ImGui::GetStyle().Colors;
    cl[ImGuiCol_Header] = toVec4(withAlpha(c, 50));
    cl[ImGuiCol_HeaderHovered] = toVec4(withAlpha(c, 80));
    cl[ImGuiCol_HeaderActive] = toVec4(withAlpha(c, 110));
    cl[ImGuiCol_CheckMark] = toVec4(c);
    cl[ImGuiCol_SliderGrab] = toVec4(withAlpha(c, 150));
    cl[ImGuiCol_SliderGrabActive] = toVec4(c);
    cl[ImGuiCol_TextSelectedBg] = toVec4(withAlpha(c, 90));
    cl[ImGuiCol_NavCursor] = toVec4(withAlpha(c, 160));
}
ImU32 accent(int alpha) { return withAlpha(g_accent, alpha); }

void applyTheme(float s) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = {10, 10};
    st.FramePadding = {8, 5};
    st.ItemSpacing = {8, 6};
    st.ItemInnerSpacing = {6, 4};
    st.WindowRounding = 0;
    st.ChildRounding = 7;
    st.FrameRounding = 5;
    st.PopupRounding = 7;
    st.GrabRounding = 4;
    st.GrabMinSize = 8;
    st.TabRounding = 4;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 1;
    st.PopupBorderSize = 1;
    st.ScrollbarSize = 10;
    st.ScrollbarRounding = 5;
    st.HoverDelayNormal = 0.45f;
    st.HoverDelayShort = 0.15f;
    st.ScaleAllSizes(s);

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = toVec4(col::text);
    c[ImGuiCol_TextDisabled] = toVec4(col::textDim);
    c[ImGuiCol_WindowBg] = toVec4(col::bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = toVec4(col::rgba(27, 31, 39, 252));
    c[ImGuiCol_Border] = toVec4(col::border);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = toVec4(col::rgba(15, 17, 22));
    c[ImGuiCol_FrameBgHovered] = toVec4(col::rgba(24, 27, 35));
    c[ImGuiCol_FrameBgActive] = toVec4(col::rgba(30, 34, 43));
    c[ImGuiCol_Button] = toVec4(col::panel2);
    c[ImGuiCol_ButtonHovered] = toVec4(col::panel3);
    c[ImGuiCol_ButtonActive] = toVec4(col::rgba(58, 65, 80));
    c[ImGuiCol_Separator] = toVec4(col::border);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = toVec4(col::panel3);
    c[ImGuiCol_ScrollbarGrabHovered] = toVec4(col::rgba(70, 78, 95));
    c[ImGuiCol_ScrollbarGrabActive] = toVec4(col::rgba(90, 99, 118));
    c[ImGuiCol_PlotLines] = toVec4(col::accent);
    c[ImGuiCol_TitleBg] = toVec4(col::bg);
    c[ImGuiCol_TitleBgActive] = toVec4(col::bg);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
    c[ImGuiCol_TableBorderLight] = toVec4(col::border);
    c[ImGuiCol_TableBorderStrong] = toVec4(col::border);
    c[ImGuiCol_TableHeaderBg] = toVec4(col::panel2);
    setAccent(g_accent);
}

bool loadFonts(float s) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    wchar_t winDir[MAX_PATH];
    GetWindowsDirectoryW(winDir, MAX_PATH);
    char dir[MAX_PATH * 2];
    WideCharToMultiByte(CP_UTF8, 0, winDir, -1, dir, sizeof(dir), nullptr, nullptr);
    const std::string fonts = std::string(dir) + "\\Fonts\\";
    auto exists = [](const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; };

    const std::string regular = fonts + "segoeui.ttf", semibold = fonts + "seguisb.ttf";
    if (!exists(regular)) {
        io.Fonts->AddFontDefault();
        g_tiny = g_small = g_smallBold = g_bold = g_title = g_big = io.Fonts->Fonts[0];
        return false;
    }
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    io.Fonts->AddFontFromFileTTF(regular.c_str(), 15.0f * s, &cfg);
    g_small = io.Fonts->AddFontFromFileTTF(regular.c_str(), 12.5f * s, &cfg);
    g_tiny = io.Fonts->AddFontFromFileTTF(regular.c_str(), 11.0f * s, &cfg);
    const std::string& boldPath = exists(semibold) ? semibold : regular;
    g_bold = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 15.0f * s, &cfg);
    g_smallBold = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 12.5f * s, &cfg);
    g_title = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 20.0f * s, &cfg);
    // Large readouts only ever show digits, signs and units.
    static const ImWchar bigRanges[] = {0x20, 0x7E, 0};
    g_big = io.Fonts->AddFontFromFileTTF(boldPath.c_str(), 26.0f * s, &cfg, bigRanges);
    return true;
}

} // namespace gib::ui
