// gibAudio - entry point: Win32 window + Direct3D 11 + Dear ImGui.
//
// Low overhead by design: renders at most 60 fps (30 when unfocused), stops
// rendering entirely while minimized or hidden, and the audio thread stops
// producing visualization data when the UI isn't drawing (heartbeat).
//
// Command line:
//   --demo                 use the synthetic voice instead of a microphone
//   --module <name>        start on input|denoise|gate|eq|comp|color|output
//   --snapshot <file.png>  render ~2 s with demo input, save a PNG, exit (no settings touched)
//   --live                 with --snapshot: use the real default mic instead of the demo
//   --set key=value        override a parameter (see settings.ini keys), repeatable
//   --learn                start a noise-profile capture right away (for screenshots of the Denoise view)
//   --ui-open <what>       with --snapshot: open something first: chainpresets | presets | save | resetall | knobedit
//                          (append -tag to the preset ones for the "By tag" grouping)
//   --size <W>x<H>         initial window size in unscaled pixels (default 1440x880)
//   --selftest <log.txt>   run the undo/redo/reset/preset/value-parsing checks, write a log, exit (code 0 = all passed)
//   --style <n>            UI style index (overrides the saved one)
//   --autostart            started by Windows at sign-in ("Start with Windows"): may start hidden in the tray
#include "ui/App.h"
#include "ui/Logo.h"
#include "ui/Textures.h"
#include "ui/Theme.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <shellapi.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

using Microsoft::WRL::ComPtr;

namespace {

ComPtr<ID3D11Device> g_dev;
ComPtr<ID3D11DeviceContext> g_ctx;
ComPtr<IDXGISwapChain> g_swap;
ComPtr<ID3D11RenderTargetView> g_rtv;
UINT g_resizeW = 0, g_resizeH = 0;
float g_dpiScale = 1.0f;
bool g_dpiChanged = false;

// ---- tray
constexpr UINT WM_TRAY = WM_APP + 1;
enum : UINT { kCmdOpen = 1, kCmdSettings, kCmdBypass, kCmdQuit };
gib::ui::App* g_app = nullptr;
bool g_quitting = false;
bool g_trayOn = false;
UINT g_taskbarCreated = 0;
constexpr UINT_PTR kTrayRetryTimer = 1;
NOTIFYICONDATAW g_nid{};
HICON g_iconBig = nullptr, g_iconSmall = nullptr;

// App icon drawn in code (teal tile with level bars) until the real logo lands.
HICON makeAppIcon(int size) {
    BITMAPV5HEADER bh{};
    bh.bV5Size = sizeof(bh);
    bh.bV5Width = size;
    bh.bV5Height = -size;
    bh.bV5Planes = 1;
    bh.bV5BitCount = 32;
    bh.bV5Compression = BI_BITFIELDS;
    bh.bV5RedMask = 0x00FF0000;
    bh.bV5GreenMask = 0x0000FF00;
    bh.bV5BlueMask = 0x000000FF;
    bh.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bh), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color) return LoadIcon(nullptr, IDI_APPLICATION);
    auto* px = static_cast<uint32_t*>(bits);
    const float n = (float)size, rad = n * 0.22f;
    const bool tiny = size < 28;
    const int lines = tiny ? gib::ui::kLogoLinesSmall : gib::ui::kLogoLines;
    const float hw = std::max(0.6f / n, gib::ui::logoLineHalfW(tiny) * 0.86f);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            // coverage of the rounded square, of the waveform lines and of the scanline (4x4 supersampling)
            float cov = 0.0f, bar = 0.0f, scan = 0.0f, barV = 0.0f;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const float fx = (float)x + (sx + 0.5f) / 4.0f, fy = (float)y + (sy + 0.5f) / 4.0f;
                    const float dx = std::max(std::max(rad - fx, fx - (n - rad)), 0.0f);
                    const float dy = std::max(std::max(rad - fy, fy - (n - rad)), 0.0f);
                    if (dx * dx + dy * dy > rad * rad) continue;
                    cov += 1.0f / 16.0f;
                    // the mark sits in the inner 76 % of the tile
                    const float u = (fx / n - 0.12f) / 0.76f, v = (fy / n - 0.12f) / 0.76f;
                    bool hit = false;
                    for (int i = 0; i < lines && !hit; ++i) {
                        const float cx = gib::ui::logoLineX(i, lines), hh = gib::ui::logoLineHalfH(i, tiny);
                        const float ddx = std::fabs(u - cx), ddy = std::max(std::fabs(v - 0.5f) - (hh - hw), 0.0f);
                        if (ddx < hw && ddx * ddx + ddy * ddy < hw * hw) hit = true;
                    }
                    if (hit) {
                        bar += 1.0f / 16.0f;
                        barV += v / 16.0f;
                    } else if (std::fabs(v - 0.5f) < std::max(0.5f / n, 0.015f) && ((u > -0.05f && u < 0.07f) || (u > 0.93f && u < 1.05f))) {
                        scan += 1.0f / 16.0f;
                    }
                }
            const float t = (float)y / n;   // tile: deep graphite-teal gradient
            float r = 22 + (11 - 22) * t, g = 40 + (22 - 40) * t, b = 46 + (27 - 46) * t;
            if (cov > 0.0f) {
                const float kb = bar / cov, ks = scan / cov * 0.55f;
                const float vv = bar > 0.0f ? barV / bar : 0.5f;   // line color: ice at the top -> teal at the foot
                const float lr = 190 + (40 - 190) * vv, lg = 250 + (200 - 250) * vv, lb = 245 + (190 - 245) * vv;
                r += (lr - r) * kb + (40 - r) * ks;
                g += (lg - g) * kb + (200 - g) * ks;
                b += (lb - b) * kb + (190 - b) * ks;
            }
            const uint32_t a = (uint32_t)(cov * 255.0f + 0.5f);
            // premultiplied alpha
            px[y * size + x] = (a << 24) | ((uint32_t)(r * cov) << 16) | ((uint32_t)(g * cov) << 8) | (uint32_t)(b * cov);
        }
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon ? icon : LoadIcon(nullptr, IDI_APPLICATION);
}

void trayAdd(HWND hwnd) {
    g_nid = NOTIFYICONDATAW{};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_iconSmall;
    wcscpy_s(g_nid.szTip, L"gibAudio");
    g_trayOn = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    g_nid.uVersion = NOTIFYICON_VERSION_4;
    if (g_trayOn) Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
}

void trayRemove() {
    if (g_trayOn) Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_trayOn = false;
}

void trayBalloon(const wchar_t* title, const wchar_t* text) {
    if (!g_trayOn) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    wcscpy_s(n.szInfoTitle, title);
    wcscpy_s(n.szInfo, text);
    n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    n.hBalloonIcon = g_iconBig;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void showMainWindow(HWND hwnd) {
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    else ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
}

void hideToTray(HWND hwnd) {
    ShowWindow(hwnd, SW_HIDE);
    if (g_app && !g_app->trayHintShown()) {
        trayBalloon(L"gibAudio", L"Still running in the tray.");
        g_app->setTrayHintShown();
    }
}

void trayMenu(HWND hwnd) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kCmdOpen, L"Open gibAudio");
    AppendMenuW(m, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_app && g_app->bypassed() ? MF_CHECKED : 0), kCmdBypass, L"Bypass (raw mic)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kCmdQuit, L"Quit gibAudio");
    SetMenuDefaultItem(m, kCmdOpen, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);   // so the menu closes when clicking elsewhere
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

void createRTV() {
    ComPtr<ID3D11Texture2D> back;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    g_dev->CreateRenderTargetView(back.Get(), nullptr, &g_rtv);
}

bool createDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                               &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr))   // e.g. remote desktop without a GPU
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                           &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    createRTV();
    return true;
}

bool savePng(const std::wstring& path) {
    ComPtr<ID3D11Texture2D> back;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &staging))) return false;
    g_ctx->CopyResource(staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(g_ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;

    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
              SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
              SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
              SUCCEEDED(frame->SetSize(d.Width, d.Height));
    if (ok) {
        // Swap chain is RGBA; PNG encoders universally accept BGRA, so swizzle.
        std::vector<BYTE> px((size_t)d.Width * d.Height * 4);
        for (UINT y = 0; y < d.Height; ++y)
            for (UINT x = 0; x < d.Width; ++x) {
                const BYTE* src = (const BYTE*)map.pData + y * map.RowPitch + x * 4;
                BYTE* dst = &px[((size_t)y * d.Width + x) * 4];
                dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255;
            }
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(frame->SetPixelFormat(&fmt)) && fmt == GUID_WICPixelFormat32bppBGRA &&
             SUCCEEDED(frame->WritePixels(d.Height, d.Width * 4, (UINT)px.size(), px.data())) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    }
    g_ctx->Unmap(staging.Get(), 0);
    return ok;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    if (g_taskbarCreated && msg == g_taskbarCreated) {   // Explorer restarted: the tray icon is gone
        if (g_trayOn) trayAdd(hwnd);
        return 0;
    }
    switch (msg) {
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
        case WM_LBUTTONDBLCLK: showMainWindow(hwnd); break;
        case WM_CONTEXTMENU: trayMenu(hwnd); break;
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case kCmdOpen: showMainWindow(hwnd); return 0;
        case kCmdSettings:
            showMainWindow(hwnd);
            if (g_app) g_app->openSettings();
            return 0;
        case kCmdBypass:
            if (g_app) g_app->toggleBypass();
            return 0;
        case kCmdQuit:
            g_quitting = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (g_app && g_trayOn && !g_quitting && g_app->closeToTray()) {
            hideToTray(hwnd);
            return 0;
        }
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED && g_app && g_trayOn && g_app->minimizeToTray()) {
            hideToTray(hwnd);
            return 0;
        }
        if (wp != SIZE_MINIMIZED) {
            g_resizeW = LOWORD(lp);
            g_resizeH = HIWORD(lp);
        }
        return 0;
    case WM_DPICHANGED: {
        g_dpiScale = HIWORD(wp) / 96.0f;
        g_dpiChanged = true;
        const RECT* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = {(LONG)(1240 * g_dpiScale), (LONG)(760 * g_dpiScale)};
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;   // no ALT menu beep
        break;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:   // sign-out, shutdown, or an installer asking us to close (Restart Manager)
        if (wp) {
            g_quitting = true;
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_TIMER:
        if (wp == kTrayRetryTimer) {
            if (!g_trayOn) trayAdd(hwnd);
            if (g_trayOn) KillTimer(hwnd, kTrayRetryTimer);
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int moduleFromName(const std::wstring& n) {
    const wchar_t* names[] = {L"input", L"denoise", L"gate", L"eq", L"comp", L"color", L"output"};
    for (int i = 0; i < gib::kNumModules; ++i)
        if (n == names[i]) return i;
    return gib::kModGate;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int showCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    gib::ui::App::Options opt;
    std::wstring snapshot, selftest;
    int winW = 1440, winH = 880;
    bool live = false, autostart = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--demo") opt.demo = true;
        else if (a == L"--module" && i + 1 < argc) opt.module = moduleFromName(argv[++i]);
        else if (a == L"--snapshot" && i + 1 < argc) snapshot = argv[++i];
        else if (a == L"--live") live = true;   // snapshot with the real input device
        else if (a == L"--apo") opt.apo = live = true;   // attach to the installed APO (first mic that has it)
        else if (a == L"--learn") opt.learnAtStart = true;
        else if (a == L"--autostart") autostart = true;
        else if (a == L"--style" && i + 1 < argc) opt.style = _wtoi(argv[++i]);   // UI style index (overrides settings)
        else if (a == L"--size" && i + 1 < argc) {
            const std::wstring sz = argv[++i];
            const auto xpos = sz.find(L'x');
            if (xpos != std::wstring::npos) {
                winW = std::max(640, _wtoi(sz.substr(0, xpos).c_str()));
                winH = std::max(480, _wtoi(sz.substr(xpos + 1).c_str()));
            }
        }
        else if (a == L"--selftest" && i + 1 < argc) selftest = argv[++i];
        else if (a == L"--ui-open" && i + 1 < argc) {
            for (wchar_t ch : std::wstring(argv[++i])) opt.debugOpen += (char)ch;
        }
        else if (a == L"--set" && i + 1 < argc) {   // e.g. --set color.on=1
            const std::wstring kv = argv[++i];
            for (wchar_t ch : kv) opt.overrides += (char)ch;   // keys/values are ASCII
            opt.overrides += '\n';
        }
    }
    LocalFree(argv);
    if (!snapshot.empty()) {
        opt.demo = !live;
        opt.persist = false;
    }
    if (!selftest.empty()) {
        opt.demo = true;
        opt.persist = false;
        opt.overrides.clear();
    }
    const bool headless = !snapshot.empty() || !selftest.empty();

    // Single instance (two hosts fighting over the same mic is never what you want).
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GibAudio.SingleInstance");
    if (!headless && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (autostart) return 0;   // already running: nothing to show at sign-in
        if (HWND other = FindWindowW(L"gibAudioWindow", nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    g_iconBig = makeAppIcon(GetSystemMetrics(SM_CXICON));
    g_iconSmall = makeAppIcon(GetSystemMetrics(SM_CXSMICON));
    wc.hIcon = g_iconBig;
    wc.hIconSm = g_iconSmall;
    wc.lpszClassName = L"gibAudioWindow";
    RegisterClassExW(&wc);

    const UINT dpi = GetDpiForSystem();
    g_dpiScale = dpi / 96.0f;
    const int w = (int)((float)winW * g_dpiScale), h = (int)((float)winH * g_dpiScale);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"gibAudio", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                                nullptr, nullptr, inst, nullptr);
    g_dpiScale = GetDpiForWindow(hwnd) / 96.0f;
    BOOL dark = TRUE;   // dark title bar
    using DwmSetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto f = (DwmSetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute")) f(hwnd, 20 /*USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    if (!createDevice(hwnd)) {
        MessageBoxW(hwnd, L"Could not create a Direct3D 11 device.", L"gibAudio", MB_ICONERROR);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    gib::ui::loadFonts(g_dpiScale);
    gib::ui::applyTheme(g_dpiScale);
    if (opt.style >= 0) gib::ui::setUiStyle(opt.style);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev.Get(), g_ctx.Get());

    gib::ui::App app;
    app.init(opt);
    g_app = &app;
    auto applyTitleBar = [&](bool light) {
        BOOL darkBar = light ? FALSE : TRUE;
        if (HMODULE dwm = GetModuleHandleW(L"dwmapi.dll"))
            if (auto f = (DwmSetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute")) f(hwnd, 20, &darkBar, sizeof(darkBar));
    };
    bool lightBar = gib::ui::uiStyleIsLight(), onTop = false;
    applyTitleBar(lightBar);
    if (!headless) {
        gib::ui::App::refreshStartupPath();
        g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        trayAdd(hwnd);
    }
    if (selftest.empty()) {
        // Started with Windows: stay in the tray. At sign-in the taskbar may not be ready
        // yet; the tray icon is then retried (kTrayRetryTimer) instead of showing the window.
        const bool hidden = autostart && app.startHidden() && !headless;
        if (!headless && !g_trayOn) SetTimer(hwnd, kTrayRetryTimer, 2000, nullptr);
        if (!hidden) {
            ShowWindow(hwnd, !snapshot.empty() ? SW_SHOWNOACTIVATE : autostart ? SW_SHOWMINNOACTIVE : showCmd);
            UpdateWindow(hwnd);
        }
    }
    if (!selftest.empty()) {
        const bool ok = app.selfTest(selftest);
        app.shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        DestroyWindow(hwnd);
        if (mutex) CloseHandle(mutex);
        CoUninitialize();
        return ok ? 0 : 1;
    }

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    LARGE_INTEGER freq, last, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    int frames = 0;
    bool running = true;
    const float bg[4] = {13 / 255.0f, 15 / 255.0f, 19 / 255.0f, 1.0f};

    while (running) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        // Minimized: draw nothing, wake only for messages. The audio thread notices
        // the stale heartbeat and stops producing visualization data.
        if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
            QueryPerformanceCounter(&now);
            app.backgroundTick(std::clamp((float)(now.QuadPart - last.QuadPart) / freq.QuadPart, 0.0f, 1.0f));
            last = now;
            continue;
        }
        // Settings the window shell owns: title bar colour (light styles) and always-on-top.
        if (gib::ui::uiStyleIsLight() != lightBar) applyTitleBar(lightBar = !lightBar);
        if (app.alwaysOnTop() != onTop) {
            onTop = !onTop;
            SetWindowPos(hwnd, onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (g_resizeW) {
            g_rtv.Reset();
            g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            createRTV();
        }
        if (g_dpiChanged) {
            g_dpiChanged = false;
            gib::ui::loadFonts(g_dpiScale);
            gib::ui::applyTheme(g_dpiScale);
            ImGui_ImplDX11_InvalidateDeviceObjects();
        }

        QueryPerformanceCounter(&now);
        const float dt = std::clamp((float)(now.QuadPart - last.QuadPart) / freq.QuadPart, 0.0001f, 0.25f);
        last = now;
        app.heartbeat(GetTickCount64());

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        app.frame(dt);
        ImGui::Render();
        g_ctx->OMSetRenderTargets(1, g_rtv.GetAddressOf(), nullptr);
        g_ctx->ClearRenderTargetView(g_rtv.Get(), bg);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        ++frames;
        if (!snapshot.empty() && frames == 115) {   // ~1.9 s in: mid-sentence
            savePng(snapshot);
            running = false;
        }
        const HRESULT pr = g_swap->Present(0, 0);
        if (pr == DXGI_STATUS_OCCLUDED) Sleep(100);

        // Frame cap: 60 fps focused, 30 fps in the background.
        const bool focused = GetForegroundWindow() == hwnd;
        const double target = focused ? 1.0 / 60.0 : 1.0 / 30.0;
        QueryPerformanceCounter(&now);
        const double spent = (double)(now.QuadPart - last.QuadPart) / freq.QuadPart;
        if (spent < target && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((target - spent) * 1e7);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 100);
        }
    }

    trayRemove();
    g_app = nullptr;
    app.shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (timer) CloseHandle(timer);
    DestroyWindow(hwnd);
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return 0;
}

// ---- embedded images (Textures.h)
ImTextureID gib::ui::resourceImage(int id, ImVec2* size) {
    struct Tex {
        ComPtr<ID3D11ShaderResourceView> srv;
        ImVec2 size;
    };
    static std::map<int, Tex> cache;
    auto it = cache.find(id);
    if (it == cache.end()) {
        Tex t;
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
        HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
        const void* data = h ? LockResource(h) : nullptr;
        const DWORD bytes = r ? SizeofResource(nullptr, r) : 0;
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        UINT w = 0, hgt = 0;
        if (data && g_dev &&
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromMemory((BYTE*)data, bytes)) &&
            SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->GetSize(&w, &hgt))) {
            std::vector<BYTE> px((size_t)w * hgt * 4);
            if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()))) {
                D3D11_TEXTURE2D_DESC d{};
                d.Width = w;
                d.Height = hgt;
                d.MipLevels = d.ArraySize = 1;
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                d.SampleDesc.Count = 1;
                d.Usage = D3D11_USAGE_IMMUTABLE;
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                const D3D11_SUBRESOURCE_DATA init{px.data(), w * 4, 0};
                ComPtr<ID3D11Texture2D> tex;
                if (SUCCEEDED(g_dev->CreateTexture2D(&d, &init, &tex)) && SUCCEEDED(g_dev->CreateShaderResourceView(tex.Get(), nullptr, &t.srv)))
                    t.size = ImVec2((float)w, (float)hgt);
            }
        }
        it = cache.emplace(id, std::move(t)).first;
    }
    if (size) *size = it->second.size;
    return (ImTextureID)it->second.srv.Get();
}
