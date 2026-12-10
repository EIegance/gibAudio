// GibAudio - entry point: Win32 window + Direct3D 11 + Dear ImGui.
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
#include "ui/App.h"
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
    switch (msg) {
    case WM_SIZE:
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
    bool live = false;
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
        if (HWND other = FindWindowW(L"GibAudioWindow", nullptr)) {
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
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"GibAudioWindow";
    RegisterClassExW(&wc);

    const UINT dpi = GetDpiForSystem();
    g_dpiScale = dpi / 96.0f;
    const int w = (int)((float)winW * g_dpiScale), h = (int)((float)winH * g_dpiScale);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"GibAudio", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                                nullptr, nullptr, inst, nullptr);
    g_dpiScale = GetDpiForWindow(hwnd) / 96.0f;
    BOOL dark = TRUE;   // dark title bar
    using DwmSetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto f = (DwmSetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute")) f(hwnd, 20 /*USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    if (!createDevice(hwnd)) {
        MessageBoxW(hwnd, L"Could not create a Direct3D 11 device.", L"GibAudio", MB_ICONERROR);
        return 1;
    }
    if (selftest.empty()) {
        ShowWindow(hwnd, snapshot.empty() ? showCmd : SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    gib::ui::loadFonts(g_dpiScale);
    gib::ui::applyTheme(g_dpiScale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev.Get(), g_ctx.Get());

    gib::ui::App app;
    app.init(opt);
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
            QueryPerformanceCounter(&last);
            continue;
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
