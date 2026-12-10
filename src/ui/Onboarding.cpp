// gibAudio - first-run setup wizard: what do you want (mic effects, + playback EQ, or
// just try it), which mic (live level bars), which output, then ONE elevated run of
// gibAudioApoSetup ("setup" command) for everything, then a starting sound, a
// two-second room measurement (sets the gate) and the AI Denoise switch. Shown until finished or skipped; Settings can rerun it.
#include "dsp/EqImport.h"
#include "ui/App.h"
#include "ui/Textures.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <imgui.h>
#include <imgui_internal.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }

enum ObStep { kObGoal = 0, kObLook, kObMic, kObOutput, kObInstall, kObStarting, kObTune, kObDone, kObSteps };
const char* const kStepNames[kObSteps] = {"Goal", "Look", "Mic", "Playback", "Install", "Start", "Sound", "Done"};

// The styles offered in setup: two dark, two light (Settings lists them all).
// First dark one is the default. Swap entries here as better styles land.
struct ObTheme {
    int style;
    bool light;
};
constexpr ObTheme kObThemes[] = {{6, false} /* Vintage Rack */, {1, false} /* Graphite Pro */,
                                 {3, true} /* Matte Cream */, {5, true} /* Daylight */};
const wchar_t kEapoConfig[] = L"C:\\Program Files\\EqualizerAPO\\config\\config.txt";

std::wstring exeDir() {
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return n ? fs::path(std::wstring(buf, n)).parent_path().wstring() : std::wstring();
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

bool isVirtual(const std::string& name) {
    for (const char* k : {"VAIO", "Voicemeeter", "VoiceMeeter", "CABLE", "Virtual", "Stereo Mix"})
        if (name.find(k) != std::string::npos) return true;
    return false;
}

// Runs the setup tool without elevation (dry run) and returns its exit code and output.
App::ObDry runSetupCapture(const std::wstring& args) {
    App::ObDry r;
    const std::wstring exe = exeDir() + L"\\gibAudioApoSetup.exe";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(rd);
        CloseHandle(wr);
        r.text = "Could not start gibAudioApoSetup.exe (it should be next to gibAudio.exe).";
        return r;
    }
    CloseHandle(wr);
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n) r.text.append(buf, n);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    r.code = (int)code;
    return r;
}

// "... already holds {GUID} (Name). Refusing ..." -> "Name" (or the GUID)
std::string replacedName(const std::string& text, size_t at) {
    const size_t g = text.find('{', at);
    if (g == std::string::npos) return "another effect";
    const size_t ge = text.find('}', g);
    const size_t p = text.find(" (", ge);
    const size_t pe = p == std::string::npos ? p : text.find(')', p);
    if (p != std::string::npos && pe != std::string::npos && p == ge + 1) return text.substr(p + 2, pe - p - 2);
    return text.substr(g, ge - g + 1);
}

} // namespace

// ====================================================================================

void App::obEnterStep(int step) {
    if (obStep_ == kObMic && step != kObMic) {
        // which input is the voice on? (a mono mic on a stereo interface shows up on one side)
        const float l = obProbe_.energy(obMic_, 0), r = obProbe_.energy(obMic_, 1);
        obChannel_ = l > 4.0f * r && l > 0.002f ? (int)ChannelMode::MonoLeft
                   : r > 4.0f * l && r > 0.002f ? (int)ChannelMode::MonoRight
                   : l > 0.002f || r > 0.002f   ? (int)ChannelMode::MonoSum
                                                : -1;
        obProbe_.close();
    }
    obStep_ = step;
    obT0_ = time_;
    // Device lists (also when a step is entered directly). The default device wins unless
    // it's virtual (Voicemeeter etc. is often the Windows default): then the first real one.
    const bool loadMics = step == kObMic || (step >= kObOutput && obMics_.empty());
    if (loadMics) {
        obMics_ = listAudioDevices(true);
        std::stable_sort(obMics_.begin(), obMics_.end(), [](const AudioDevice& a, const AudioDevice& b) { return !isVirtual(a.name) && isVirtual(b.name); });
        if (obMic_ < 0 || obMic_ >= (int)obMics_.size()) {
            obMic_ = 0;   // first real device (sorted first)
            const std::wstring def = defaultCaptureId();
            for (int i = 0; i < (int)obMics_.size(); ++i)
                if (obMics_[(size_t)i].id == def && !isVirtual(obMics_[(size_t)i].name)) obMic_ = i;
        }
    }
    if (step == kObMic) {
        std::vector<std::wstring> ids;
        for (auto& d : obMics_) ids.push_back(d.id);
        obProbe_.open(ids);
    }
    if (step == kObOutput || (step >= kObInstall && obGoal_ == 1 && obOuts_.empty())) {
        obOuts_ = listPlaybackEndpoints();
        std::stable_sort(obOuts_.begin(), obOuts_.end(), [](const PlaybackEndpoint& a, const PlaybackEndpoint& b) { return !isVirtual(a.name) && isVirtual(b.name); });
        if (obOut_ < 0 || obOut_ >= (int)obOuts_.size()) {
            obOut_ = 0;
            const std::wstring def = endpointGuid(defaultRenderId());
            for (int i = 0; i < (int)obOuts_.size(); ++i)
                if (obOuts_[(size_t)i].guid == def && !isVirtual(obOuts_[(size_t)i].name)) obOut_ = i;
        }
    }
    if (step == kObInstall) {
        // Dry run (no elevation): what will change, and does a slot hold someone else's effect?
        obDryDone_ = false;
        obDryRes_ = {};
        std::wstring args = L"setup --dry-run";
        if (obMic_ >= 0 && obMic_ < (int)obMics_.size()) args += L" --mic \"" + endpointGuid(obMics_[(size_t)obMic_].id) + L"\"";
        if (obGoal_ == 1 && obOut_ >= 0 && obOut_ < (int)obOuts_.size()) args += L" --playback \"" + obOuts_[(size_t)obOut_].guid + L"\"";
        obDry_ = std::async(std::launch::async, [args] {
            ObDry first = runSetupCapture(args);
            ObDry res;
            // second pass with the flags the first one asked for, so the plan shows everything
            std::wstring a2 = args;
            std::string section;
            size_t pos = 0;
            for (size_t ln = 0; ln < first.text.size(); ln = pos + 1) {
                pos = first.text.find('\n', ln);
                if (pos == std::string::npos) pos = first.text.size();
                const std::string line = first.text.substr(ln, pos - ln);
                if (line.rfind("=== ", 0) == 0) section = line;
                if (const size_t h = line.find("already holds "); h != std::string::npos) {
                    const bool mic = section.find("mic") != std::string::npos;
                    (mic ? res.micReplaces : res.pbReplaces) = replacedName(line, h);
                    a2 += mic ? L" --mic-force" : L" --playback-force";
                }
                if (line.find("unsigned APO will not load") != std::string::npos) res.needUnsigned = true;
            }
            if (res.needUnsigned) a2 += L" --allow-unsigned";
            const ObDry second = a2 == args ? first : runSetupCapture(a2);
            res.code = second.code;
            res.text = second.text;
            size_t n = 0;
            for (size_t f = 0; (f = res.text.find("endpoint registry already configured", f)) != std::string::npos; ++f) ++n;
            const size_t secs = (res.text.find("=== mic ===") != std::string::npos ? 1u : 0u) +
                                (res.text.find("=== playback ===") != std::string::npos ? 1u : 0u);
            res.allConfigured = secs > 0 && n == secs && !res.needUnsigned && res.code == 0;
            return res;
        });
    }
    if (step == kObStarting) obStartedAt_ = time_;
    if (step == kObTune) {
        obQuietState_ = 0;
        if (obChannel_ >= 0 && obChannel_ != p.input.channelMode) {
            beginAction();
            p.input.channelMode = obChannel_;
            commit();
            endAction("Setup: input channel");
        }
    }
}

// Install finished (or "try without installing"): point the app at the chosen devices.
void App::obApplyDevices(bool installed) {
    refreshDevices();
    if (obMic_ >= 0 && obMic_ < (int)obMics_.size()) {
        inId_ = obMics_[(size_t)obMic_].id;
        if (installed) {
            apoMode_ = true;
            apoGuid_ = endpointGuid(inId_);
            useDemo_ = false;
        } else {
            apoMode_ = false;
            useDemo_ = false;
            outId_.clear();   // SEND TO: none (visualize only)
        }
        restartEngine();
    }
    if (obGoal_ == 1 && obOut_ >= 0 && obOut_ < (int)obOuts_.size()) {
        pbScanT_ = -1e9;
        pbSelectDevice(obOuts_[(size_t)obOut_].guid);
        if (obImportEq_ && obOuts_[(size_t)obOut_].eapo) {
            EqImportResult res;
            std::string err;
            if (importEqFile(kEapoConfig, res, &err)) pbApply(res.params, "", false, "Setup: copy Equalizer APO EQ");
        }
    }
    markDirty();
}

void App::onboardingModal() {
    if (openOnboarding_) {
        ImGui::OpenPopup("##onboarding");
        openOnboarding_ = false;
        obEnterStep(obStep_);
    }
    const float s = S();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 size(std::min(820.0f * s, vp->WorkSize.x - 40.0f * s), std::min(600.0f * s, vp->WorkSize.y - 40.0f * s));
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, toVec4(col::modal));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f * s, 22.0f * s));
    const bool open = ImGui::BeginPopupModal("##onboarding", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!open) {
        if (obProbe_.isOpen()) obProbe_.close();
        return;
    }
    obProbe_.pump(ImGui::GetIO().DeltaTime);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float innerW = ImGui::GetContentRegionAvail().x;
    const ImU32 ac = col::accent;
    setAccent(ac);
    bool close = false;

    // ---- step dots
    {
        const bool skipOut = obGoal_ != 1, skipInstall = obGoal_ == 2;
        float x = ImGui::GetCursorScreenPos().x;
        const float y = ImGui::GetCursorScreenPos().y + 6.0f * s;
        ImGui::PushFont(fontSmallBold());
        int shownIdx = 0;
        for (int i = 0; i < kObSteps; ++i) {
            if (i == kObStarting || (i == kObOutput && skipOut) || ((i == kObInstall) && skipInstall)) continue;
            const bool cur = i == obStep_ || (obStep_ == kObStarting && i == kObInstall), done = i < obStep_;
            const ImU32 c = cur ? ac : done ? withAlpha(ac, 150) : col::textFaint;
            dl->AddCircleFilled(ImVec2(x + 5.0f * s, y + 6.0f * s), 5.0f * s, cur || done ? c : withAlpha(c, 60));
            char t[32];
            std::snprintf(t, sizeof(t), "%d %s", ++shownIdx, kStepNames[i]);
            dl->AddText(ImVec2(x + 15.0f * s, y - 1.0f * s), cur ? col::text : col::textFaint, t);
            x += 15.0f * s + ImGui::CalcTextSize(t).x + 18.0f * s;
        }
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(innerW, 26.0f * s));
    }
    auto title = [&](const char* t, const char* sub) {
        ImGui::PushFont(fontTitle());
        ImGui::TextUnformatted(t);
        ImGui::PopFont();
        if (sub) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
            ImGui::TextColored(toVec4(col::textDim), "%s", sub);
            ImGui::PopTextWrapPos();
        }
        ImGui::Dummy(ImVec2(0, 8.0f * s));
    };
    auto wrapText = [&](ImU32 c, const char* t) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        ImGui::TextColored(toVec4(c), "%s", t);
        ImGui::PopTextWrapPos();
    };
    // a big selectable card; returns true when clicked
    auto card = [&](const char* id, bool sel, float w, float h, const char* head, const char* body, const char* badge) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
        const bool hov = ImGui::IsItemHovered();
        const ImVec2 b(a.x + w, a.y + h);
        dl->AddRectFilled(a, b, sel ? withAlpha(ac, 36) : hov ? col::panel3 : col::panel2, uiRound(7.0f * s));
        dl->AddRect(a, b, sel ? ac : col::border, uiRound(7.0f * s), 0, sel ? 2.0f * s : 1.0f);
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(a.x + 14.0f * s, a.y + 12.0f * s), sel ? ac : col::text, head);
        const float hw = ImGui::CalcTextSize(head).x;
        ImGui::PopFont();
        if (badge) {
            ImGui::PushFont(fontTiny());
            dl->AddText(ImVec2(a.x + 14.0f * s + hw + 10.0f * s, a.y + 15.0f * s), ac, badge);
            ImGui::PopFont();
        }
        ImGui::PushFont(fontSmall());
        dl->PushClipRect(a, ImVec2(b.x, b.y - 8.0f * s), true);
        dl->AddText(nullptr, 0.0f, ImVec2(a.x + 14.0f * s, a.y + 36.0f * s), col::textDim, body, nullptr, w - 28.0f * s);
        dl->PopClipRect();
        ImGui::PopFont();
        if (sel) DrawIcon(dl, Icon::Check, ImVec2(b.x - 18.0f * s, a.y + 18.0f * s), 15.0f * s, ac);
        return clicked;
    };

    const float bodyH = size.y - 2 * 22.0f * s - 26.0f * s - ImGui::GetFrameHeight() - 26.0f * s;
    ImGui::BeginChild("##obbody", ImVec2(innerW, bodyH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    int next = -1;           // step to go to when "Next" is pressed
    bool nextOk = true;      // Next enabled
    const char* nextLabel = "Next";
    int back = -1;

    switch (obStep_) {
    case kObGoal: {
        title("Welcome to gibAudio", "Let's get your mic sounding great. This takes about a minute. What do you want gibAudio to do?");
        const float w = innerW, h = 72.0f * s;
        if (card("##g0", obGoal_ == 0, w, h, "Make my mic sound better", "Noise removal, a noise gate, EQ and compression on your microphone, for every app at once: Discord, OBS, games, calls.", "RECOMMENDED")) obGoal_ = 0;
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        if (card("##g1", obGoal_ == 1, w, h, "Mic + an EQ on my headphones or speakers", "Everything above, plus a playback EQ on what you hear (replaces Peace / Equalizer APO; it can copy your current EQ).", nullptr)) obGoal_ = 1;
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        if (card("##g2", obGoal_ == 2, w, h, "Just try it first", "Nothing is installed. gibAudio processes your mic inside this window only, so you can hear what it does before installing.", nullptr)) obGoal_ = 2;
        next = kObLook;
        break;
    }
    case kObLook: {
        title("Pick a look", "Click one to use it. You can change it any time in Settings, which has a few more.");
        // a row of thumbnails, then a big preview of the hovered (or chosen) one
        constexpr int n = (int)(sizeof(kObThemes) / sizeof(kObThemes[0]));
        const float gapX = 10.0f * s, tw = std::floor((innerW - gapX * (n - 1)) / n);
        ImVec2 isz;
        resourceImage(kResLookPreview + kObThemes[0].style, &isz);
        const float aspect = isz.x > 0 ? isz.y / isz.x : 0.59f;
        const float thumbH = std::floor((tw - 12.0f * s) * aspect), cardH = thumbH + 44.0f * s;
        const ImVec2 o = ImGui::GetCursorScreenPos();
        int hovered = -1;
        for (int k = 0; k < n; ++k) {
            const ObTheme& t = kObThemes[k];
            const ImVec2 a(o.x + k * (tw + gapX), o.y + 16.0f * s), b(a.x + tw, a.y + cardH);
            if (k == 0 || kObThemes[k - 1].light != t.light) {
                ImGui::PushFont(fontTiny());
                dl->AddText(ImVec2(a.x, o.y), col::textFaint, t.light ? "LIGHT" : "DARK");
                ImGui::PopFont();
            }
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(k);
            if (ImGui::InvisibleButton("##look", ImVec2(tw, cardH)) && uiStyle() != t.style) {
                setUiStyle(t.style);
                markDirty();
            }
            ImGui::PopID();
            const bool sel = uiStyle() == t.style, hov = ImGui::IsItemHovered();
            if (hov) hovered = k;
            dl->AddRectFilled(a, b, sel ? withAlpha(ac, 36) : hov ? col::panel3 : col::panel2, uiRound(7.0f * s));
            dl->AddRect(a, b, sel ? ac : hov ? col::textFaint : col::border, uiRound(7.0f * s), 0, sel ? 2.0f * s : 1.0f);
            const ImVec2 ia(a.x + 6.0f * s, a.y + 6.0f * s), ib(b.x - 6.0f * s, a.y + 6.0f * s + thumbH);
            if (ImTextureID tex = resourceImage(kResLookPreview + t.style)) dl->AddImageRounded(tex, ia, ib, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, uiRound(4.0f * s));
            ImGui::PushFont(fontBold());
            dl->AddText(ImVec2(a.x + 10.0f * s, ib.y + 10.0f * s), sel ? ac : col::text, uiStyleName(t.style));
            const float nw = ImGui::CalcTextSize(uiStyleName(t.style)).x;
            ImGui::PopFont();
            if (t.style == kDefaultUiStyle) {
                ImGui::PushFont(fontTiny());
                dl->AddText(ImVec2(a.x + 18.0f * s + nw, ib.y + 13.0f * s), ac, "DEFAULT");
                ImGui::PopFont();
            }
            if (sel) DrawIcon(dl, Icon::Check, ImVec2(b.x - 16.0f * s, ib.y + 18.0f * s), 13.0f * s, ac);
        }
        // big preview
        int show = hovered;
        if (show < 0)
            for (int k = 0; k < n; ++k)
                if (kObThemes[k].style == uiStyle()) show = k;
        if (show < 0) show = 0;
        const int st = kObThemes[show].style;
        const float py = o.y + 16.0f * s + cardH + 16.0f * s;
        const float ph = std::max(60.0f * s, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - py - 4.0f * s);
        const float pw = std::min(innerW * 0.62f, ph / aspect);
        const ImVec2 prevA(o.x, py), prevB(o.x + pw, py + pw * aspect);
        if (ImTextureID tex = resourceImage(kResLookPreview + st)) {
            dl->AddRectFilled(ImVec2(prevA.x + 3 * s, prevA.y + 4 * s), ImVec2(prevB.x + 3 * s, prevB.y + 4 * s), shade(60), uiRound(6.0f * s));
            dl->AddImageRounded(tex, prevA, prevB, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, uiRound(6.0f * s));
            dl->AddRect(prevA, prevB, col::border, uiRound(6.0f * s));
        }
        ImGui::SetCursorScreenPos(ImVec2(prevB.x + 20.0f * s, py));
        ImGui::BeginGroup();
        ImGui::PushFont(fontTitle());
        ImGui::TextUnformatted(uiStyleName(st));
        ImGui::PopFont();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (o.x + innerW - ImGui::GetCursorScreenPos().x));   // local coordinates
        ImGui::TextColored(toVec4(col::textDim), "%s", uiStyleDescription(st));
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        ImGui::TextColored(toVec4(col::textFaint), "%s", kObThemes[show].light ? "Light style" : "Dark style");
        if (hovered >= 0 && st != uiStyle()) ImGui::TextColored(toVec4(ac), "Click to use it.");
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(o.x, prevB.y));
        ImGui::Dummy(ImVec2(innerW, 1.0f));
        back = kObGoal;
        next = kObMic;
        break;
    }
    case kObMic: {
        title("Which one is your mic?", "Say something: the bar that moves is your microphone. Click it to choose it.");
        ImGui::BeginChild("##mics", ImVec2(innerW, bodyH - 110.0f * s), ImGuiChildFlags_None);
        int loudest = -1;
        float loudestE = 0.004f;
        for (int i = 0; i < (int)obMics_.size(); ++i) {
            const float e = std::max(obProbe_.energy(i, 0), obProbe_.energy(i, 1));
            if (e > loudestE) loudestE = e, loudest = i;
        }
        bool virtHeader = false;
        for (int i = 0; i < (int)obMics_.size(); ++i) {
            const AudioDevice& d = obMics_[(size_t)i];
            if (isVirtual(d.name) && !virtHeader) {
                virtHeader = true;
                ImGui::Dummy(ImVec2(0, 4.0f * s));
                ImGui::PushFont(fontTiny());
                ImGui::TextColored(toVec4(col::textFaint), "VIRTUAL DEVICES (Voicemeeter, cables, Stereo Mix): usually not your mic");
                ImGui::PopFont();
            }
            ImGui::PushID(i);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x, h = 44.0f * s;
            if (ImGui::InvisibleButton("##mic", ImVec2(w, h))) obMic_ = i;
            const bool sel = i == obMic_, hov = ImGui::IsItemHovered();
            dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), sel ? withAlpha(ac, 36) : hov ? col::panel3 : col::panel2, uiRound(6.0f * s));
            dl->AddRect(a, ImVec2(a.x + w, a.y + h), sel ? ac : col::border, uiRound(6.0f * s), 0, sel ? 2.0f * s : 1.0f);
            ImGui::PushFont(fontBold());
            dl->PushClipRect(a, ImVec2(a.x + w * 0.52f, a.y + h), true);
            dl->AddText(ImVec2(a.x + 14.0f * s, a.y + 7.0f * s), sel ? ac : col::text, d.name.c_str());
            dl->PopClipRect();
            ImGui::PopFont();
            ImGui::PushFont(fontSmall());
            const bool hasApo = !apoGuidFor(d.id).empty();
            const char* tag = !obProbe_.opened(i) ? "can't open this device" : i == loudest ? "picking up sound" : hasApo ? "gibAudio installed" : "";
            dl->AddText(ImVec2(a.x + 14.0f * s, a.y + 25.0f * s), i == loudest ? col::open : col::textFaint, tag);
            ImGui::PopFont();
            // level bars, L and R
            const float mx = a.x + w * 0.55f, mw = w * 0.45f - 16.0f * s;
            for (int c = 0; c < 2; ++c) {
                const float db = obProbe_.levelDb(i, c);
                const float t = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
                const float y0 = a.y + 12.0f * s + c * 12.0f * s;
                dl->AddRectFilled(ImVec2(mx, y0), ImVec2(mx + mw, y0 + 8.0f * s), col::well, 2.0f * s);
                if (t > 0) dl->AddRectFilled(ImVec2(mx, y0), ImVec2(mx + mw * t, y0 + 8.0f * s), db > -6.0f ? col::warm : col::open, 2.0f * s);
                ImGui::PushFont(fontTiny());
                dl->AddText(ImVec2(mx - 12.0f * s, y0 - 2.0f * s), col::textFaint, c ? "R" : "L");
                ImGui::PopFont();
            }
            ImGui::PopID();
            ImGui::Dummy(ImVec2(0, 2.0f * s));
        }
        if (obMics_.empty()) wrapText(col::warm, "No recording devices found. Plug in your mic and press Back, then Next.");
        ImGui::EndChild();
        if (obMic_ >= 0 && obMic_ < (int)obMics_.size()) {
            const float l = obProbe_.energy(obMic_, 0), r = obProbe_.energy(obMic_, 1);
            ImGui::Dummy(ImVec2(0, 6.0f * s));
            if (l > 4.0f * r && l > 0.002f) wrapText(col::textDim, "Your voice is on the LEFT input (input 1) only. gibAudio will use just that side, so you're not half as loud.");
            else if (r > 4.0f * l && r > 0.002f) wrapText(col::textDim, "Your voice is on the RIGHT input (input 2) only. gibAudio will use just that side.");
            else if (isVirtual(obMics_[(size_t)obMic_].name)) wrapText(col::warm, "That looks like a virtual device. gibAudio works best on the real mic; pick it unless you know you want this one.");
            else wrapText(col::textFaint, "Tip: in Discord, OBS and games, keep choosing this same mic. gibAudio processes it inside Windows.");
        }
        back = kObLook;
        next = obGoal_ == 1 ? kObOutput : obGoal_ == 2 ? kObTune : kObInstall;
        nextOk = obMic_ >= 0 && obMic_ < (int)obMics_.size();
        if (obGoal_ == 2) nextLabel = "Try it";
        break;
    }
    case kObOutput: {
        title("What do you listen on?", "Pick your headphones or speakers for the playback EQ.");
        ImGui::BeginChild("##outs", ImVec2(innerW, bodyH - 120.0f * s), ImGuiChildFlags_None);
        bool virtHeader = false;
        for (int i = 0; i < (int)obOuts_.size(); ++i) {
            const PlaybackEndpoint& d = obOuts_[(size_t)i];
            if (isVirtual(d.name) && !virtHeader) {
                virtHeader = true;
                ImGui::Dummy(ImVec2(0, 4.0f * s));
                ImGui::PushFont(fontTiny());
                ImGui::TextColored(toVec4(col::textFaint), "VIRTUAL DEVICES");
                ImGui::PopFont();
            }
            ImGui::PushID(i);
            const char* badge = !d.gibSlot.empty() ? "GIBAUDIO INSTALLED" : d.eapo ? "EQUALIZER APO" : nullptr;
            const float w = ImGui::GetContentRegionAvail().x;
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##out", ImVec2(w, 38.0f * s))) obOut_ = i;
            const bool sel = i == obOut_, hov = ImGui::IsItemHovered();
            dl->AddRectFilled(a, ImVec2(a.x + w, a.y + 38.0f * s), sel ? withAlpha(ac, 36) : hov ? col::panel3 : col::panel2, uiRound(6.0f * s));
            dl->AddRect(a, ImVec2(a.x + w, a.y + 38.0f * s), sel ? ac : col::border, uiRound(6.0f * s), 0, sel ? 2.0f * s : 1.0f);
            ImGui::PushFont(fontBold());
            dl->AddText(ImVec2(a.x + 14.0f * s, a.y + 10.0f * s), sel ? ac : col::text, d.name.c_str());
            const float nw = ImGui::CalcTextSize(d.name.c_str()).x;
            ImGui::PopFont();
            if (badge) {
                ImGui::PushFont(fontTiny());
                dl->AddText(ImVec2(a.x + 24.0f * s + nw, a.y + 13.0f * s), d.eapo ? col::warm : ac, badge);
                ImGui::PopFont();
            }
            ImGui::PopID();
            ImGui::Dummy(ImVec2(0, 2.0f * s));
        }
        ImGui::EndChild();
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        if (obOut_ >= 0 && obOut_ < (int)obOuts_.size() && obOuts_[(size_t)obOut_].eapo) {
            wrapText(col::textDim, "Equalizer APO (Peace) is on this device. Setup moves it aside here (backed up: removing gibAudio brings it back), so your EQ isn't applied twice.");
            const bool haveCfg = GetFileAttributesW(kEapoConfig) != INVALID_FILE_ATTRIBUTES;
            if (haveCfg) {
                int32_t imp = obImportEq_ ? 1 : 0;
                if (Toggle("Copy my current Peace / Equalizer APO EQ", &imp, "Reads Equalizer APO's config.txt (and what it includes) and recreates it in gibAudio. Changes nothing there.", 380.0f * s))
                    obImportEq_ = imp != 0;
            }
        } else {
            wrapText(col::textFaint, "You can change the EQ any time on the PLAYBACK page.");
        }
        back = kObMic;
        next = kObInstall;
        nextOk = obOut_ >= 0 && obOut_ < (int)obOuts_.size();
        break;
    }
    case kObInstall: {
        title("Ready to install", "gibAudio runs inside Windows' audio engine, so installing needs administrator rights once. Here's exactly what happens:");
        if (!obDryDone_ && obDry_.valid() && obDry_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            obDryRes_ = obDry_.get();
            obDryDone_ = true;
        }
        if (!obDryDone_) {
            ImGui::TextColored(toVec4(col::textDim), "Checking your devices...");
            nextOk = false;
        } else {
            auto bullet = [&](ImU32 c, const std::string& t) {
                const ImVec2 a = ImGui::GetCursorScreenPos();
                dl->AddCircleFilled(ImVec2(a.x + 5.0f * s, a.y + ImGui::GetFontSize() * 0.55f), 3.0f * s, c);
                ImGui::SetCursorScreenPos(ImVec2(a.x + 16.0f * s, a.y));
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW - 16.0f * s);
                ImGui::TextUnformatted(t.c_str());
                ImGui::PopTextWrapPos();
                ImGui::Dummy(ImVec2(0, 3.0f * s));
            };
            const std::string mic = obMic_ >= 0 && obMic_ < (int)obMics_.size() ? obMics_[(size_t)obMic_].name : "your mic";
            bullet(ac, "Add gibAudio to " + mic + ". Every app that records from it gets the processed voice.");
            if (!obDryRes_.micReplaces.empty())
                bullet(col::warm, "That mic already has another effect (" + obDryRes_.micReplaces + "). gibAudio takes its place; it's backed up, and removing gibAudio puts it back.");
            if (obGoal_ == 1 && obOut_ >= 0 && obOut_ < (int)obOuts_.size()) {
                const PlaybackEndpoint& o = obOuts_[(size_t)obOut_];
                bullet(ac, "Add the playback EQ to " + o.name + ".");
                if (!obDryRes_.pbReplaces.empty())
                    bullet(col::warm, (o.eapo ? std::string("Equalizer APO") : obDryRes_.pbReplaces) +
                                          " is moved aside on that device (backed up; removing gibAudio brings it back).");
                if (obImportEq_ && o.eapo && GetFileAttributesW(kEapoConfig) != INVALID_FILE_ATTRIBUTES) bullet(ac, "Copy your current Peace / Equalizer APO EQ.");
            }
            if (obDryRes_.needUnsigned)
                bullet(col::warm, "Allow unsigned audio effects in Windows. gibAudio is open source but not code-signed yet, and Windows' audio "
                                  "engine only loads unsigned effects with this setting on.");
            bullet(col::textDim, "Windows audio restarts once: about a second of silence.");
            if (obDryRes_.code != 0) {
                ImGui::Dummy(ImVec2(0, 4.0f * s));
                wrapText(col::closed, "The setup check found a problem (details below). You can go back and pick another device.");
                nextOk = false;
            }
            if (!obError_.empty()) {
                ImGui::Dummy(ImVec2(0, 4.0f * s));
                wrapText(col::closed, obError_.c_str());
            }
            ImGui::Dummy(ImVec2(0, 6.0f * s));
            if (ImGui::CollapsingHeader("Technical details")) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, toVec4(col::well));
                ImGui::BeginChild("##dry", ImVec2(innerW, 150.0f * s), ImGuiChildFlags_Borders);
                ImGui::PushFont(fontSmall());
                ImGui::TextUnformatted(obDryRes_.text.c_str());
                ImGui::PopFont();
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }
        }
        if (obProc_) {
            nextOk = false;
            nextLabel = "Installing...";
            if (WaitForSingleObject((HANDLE)obProc_, 0) == WAIT_OBJECT_0) {
                DWORD code = 1;
                GetExitCodeProcess((HANDLE)obProc_, &code);
                CloseHandle((HANDLE)obProc_);
                obProc_ = nullptr;
                if (code == 0) {
                    obApplyDevices(true);
                    obEnterStep(kObStarting);
                } else {
                    obError_ = "Installing failed (code " + std::to_string(code) + "). The log is at " +
                               std::string(fs::path(obLog_).string()) + ". Nothing was left half-done: Windows keeps the old settings when a step fails.";
                }
            }
        } else if (obDryDone_ && obDryRes_.allConfigured) {
            nextLabel = "Continue";   // already installed everywhere: no UAC needed
        } else {
            nextLabel = "Install (needs administrator)";
        }
        back = obGoal_ == 1 ? kObOutput : kObMic;
        next = kObStarting;
        break;
    }
    case kObStarting: {
        const bool live = apo_.processing();
        title(live ? "gibAudio is running" : "Starting...", live ? "Your mic is now processed inside Windows." : "Waiting for Windows' audio engine to load gibAudio.");
        const float t = (float)std::min(1.0, (time_ - obStartedAt_) / 8.0);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(a, ImVec2(a.x + innerW, a.y + 6.0f * s), col::well, 3.0f * s);
        dl->AddRectFilled(a, ImVec2(a.x + innerW * (live ? 1.0f : t), a.y + 6.0f * s), live ? col::open : ac, 3.0f * s);
        ImGui::Dummy(ImVec2(innerW, 16.0f * s));
        if (live) obEnterStep(kObTune);
        else if (time_ - obStartedAt_ > 12.0) {
            wrapText(col::warm, "Windows hasn't loaded gibAudio on this mic yet. Usually a sign-out or restart fixes it. You can finish setup anyway; "
                                "the status bar shows when it's live.");
            next = kObTune;
        } else nextOk = false;
        break;
    }
    case kObTune: {
        title("Pick a starting sound", "You can change everything later. Then measure your room so the noise gate fits it.");
        const auto& list = presets_.list(kCatChain);
        std::vector<int> picks;
        for (const char* want : {"Natural Clean", "Voice Chat Clarity", "Streamer Punch", "Warm Podcast", "Noisy Room Mechanical Keyboard", "Broadcast Radio Host"})
            for (int i = 0; i < (int)list.size(); ++i)
                if (!list[(size_t)i].user && list[(size_t)i].name == want) picks.push_back(i);
        const float cw = std::floor((innerW - 2 * 8.0f * s) / 3.0f), ch = 92.0f * s;
        for (int k = 0; k < (int)picks.size(); ++k) {
            if (k % 3) ImGui::SameLine(0, 8.0f * s);
            const Preset& pr = list[(size_t)picks[(size_t)k]];
            ImGui::PushID(k);
            const bool sel = !sel_.user[kCatChain] && pr.name == sel_.name[kCatChain];
            std::string blurb = pr.description;
            if (const size_t dot = blurb.find(". "); dot != std::string::npos) blurb.resize(dot + 1);
            if (card("##pre", sel, cw, ch, pr.name.c_str(), blurb.c_str(), nullptr)) {
                loadPreset(kCatChain, picks[(size_t)k]);
                if (obChannel_ >= 0) p.input.channelMode = obChannel_;
                if (obQuietState_ == 2) {   // keep the measured gate threshold
                    p.gate.thresholdDb = obMeasuredThr_;
                    p.gate.enabled = 1;
                }
                commit();
            }
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0, 14.0f * s));
        ImGui::PushFont(fontBold());
        ImGui::TextUnformatted("Measure your room");
        ImGui::PopFont();
        if (obQuietState_ == 0) {
            if (obQuietFailed_)
                wrapText(col::closed, "That didn't work: no audio came from the mic. Check it's plugged in (and not muted), then try again.");
            wrapText(col::textDim, "Click, then stay quiet for a few seconds (keep your usual background noise: fans, PC, AC).");
            ImGui::Dummy(ImVec2(0, 4.0f * s));
            if (TextButton("Measure (stay quiet)", Icon::Learn, nullptr, 220.0f * s, true)) {
                obQuietState_ = 1;
                obQuietT0_ = time_;
                obQuietHist_ = shared_->history.written.load(std::memory_order_relaxed);
                obQuietFailed_ = false;
            }
        } else if (obQuietState_ == 1) {
            const float prog = std::clamp((float)((time_ - obQuietT0_) / 2.5), 0.0f, 1.0f);
            wrapText(col::text, "Shh... measuring.");
            const ImVec2 a = ImGui::GetCursorScreenPos();
            dl->AddRectFilled(a, ImVec2(a.x + 300.0f * s, a.y + 6.0f * s), col::well, 3.0f * s);
            dl->AddRectFilled(a, ImVec2(a.x + 300.0f * s * prog, a.y + 6.0f * s), ac, 3.0f * s);
            ImGui::Dummy(ImVec2(300.0f * s, 10.0f * s));
            if (time_ - obQuietT0_ > 2.5 && shared_->history.written.load(std::memory_order_relaxed) == obQuietHist_) {
                // no audio reached the engine (mic not connected, muted, audio service restarting)
                obQuietState_ = 0;
                obQuietFailed_ = true;
            } else if (time_ - obQuietT0_ > 2.5) {
                // loudest background level the gate saw while quiet -> OPEN 6 dB above it
                float noise = -120.0f;
                const int n = std::min(histCount(), (int)(entriesPerSecond() * 2.0f));
                for (int i = histCount() - n; i < histCount(); ++i) noise = std::max(noise, histAt(i).gateDetDb);
                beginAction();
                obMeasuredThr_ = std::clamp(noise + 6.0f, -80.0f, -10.0f);
                p.gate.thresholdDb = obMeasuredThr_;
                p.gate.enabled = 1;
                commit();
                endAction("Setup: room measurement");
                obQuietState_ = 2;
            }
        } else {
            char t[200];
            std::snprintf(t, sizeof(t), "Done: the gate opens at %.0f dB. Talk normally: the IN meter should jump well above that.",
                          obMeasuredThr_);
            wrapText(col::open, t);
            ImGui::Dummy(ImVec2(0, 2.0f * s));
            if (TextButton("Measure again", Icon::Learn, nullptr, 0.0f)) obQuietState_ = 0;
        }
        ImGui::Dummy(ImVec2(0, 14.0f * s));
        ImGui::PushFont(fontBold());
        ImGui::TextUnformatted("Remove background noise");
        ImGui::PopFont();
        wrapText(col::textDim, "AI Denoise removes keyboard, fan, traffic and TV noise while you talk. It adds about 30 ms of delay "
                               "and rests between phrases. You can switch it on or off later in its module.");
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        int32_t aiOn = p.ai.enabled;
        if (Toggle("AI Denoise", &aiOn, nullptr, 220.0f * s)) {
            beginAction();
            p.ai.enabled = aiOn;
            commit();
            endAction(p.ai.enabled ? "Setup: AI Denoise on" : "Setup: AI Denoise off");
        }
        back = -1;
        next = kObDone;
        nextLabel = "Next";
        break;
    }
    case kObDone: {
        const std::string mic = obMic_ >= 0 && obMic_ < (int)obMics_.size() ? obMics_[(size_t)obMic_].name : "your mic";
        title("You're all set", nullptr);
        if (obGoal_ == 2) {
            wrapText(col::text, ("gibAudio is processing " + mic + " inside this window. Press LISTEN-free: the meters and graphs show what it does. "
                                 "To use it in Discord, OBS or games, run setup again from Settings and install it (one click).")
                                    .c_str());
        } else {
            wrapText(col::text, ("Every app that records from " + mic + " now gets your processed voice. In Discord, OBS and games keep choosing "
                                 "that same mic: nothing else to set up.")
                                    .c_str());
            ImGui::Dummy(ImVec2(0, 6.0f * s));
            wrapText(col::textDim, "gibAudio doesn't need to stay open: the effect runs inside Windows. Open it to tweak the sound, "
                                   "or press LISTEN (bottom bar) to hear yourself.");
            if (obGoal_ == 1) {
                ImGui::Dummy(ImVec2(0, 6.0f * s));
                wrapText(col::textDim, "Your playback EQ lives on the PLAYBACK page (top left).");
            }
        }
        ImGui::Dummy(ImVec2(0, 12.0f * s));
        int32_t st = startupEnabled() ? 1 : 0;
        if (Toggle("Start gibAudio with Windows (in the tray)", &st, "Only for quick access: the effect works without the app running.", 380.0f * s)) {
            setStartupEnabled(st != 0);
            startHidden_ = 1;
        }
        next = -2;   // finish
        nextLabel = "Finish";
        break;
    }
    default: break;
    }
    ImGui::EndChild();

    // ---- footer: skip | back | next
    const float footY = size.y - 22.0f * s - ImGui::GetFrameHeight();
    if (obStep_ != kObDone && obStep_ != kObStarting) {
        ImGui::PushStyleColor(ImGuiCol_Text, toVec4(col::textFaint));
        ImGui::SetCursorPos(ImVec2(26.0f * s, footY));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Skip setup");
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsItemClicked()) close = true;
        Tip("Close this. You can run it again from Settings (gear icon, top right).");
    }
    const float nw = std::max(140.0f * s, ImGui::CalcTextSize(nextLabel).x + 40.0f * s), bw = 100.0f * s;
    float x = size.x - 26.0f * s - nw;
    if (back >= 0) {
        ImGui::SetCursorPos(ImVec2(x - bw - 8.0f * s, footY));
        if (TextButton("Back", Icon::Prev, nullptr, bw)) {
            obError_.clear();
            obEnterStep(back);
        }
    }
    ImGui::SetCursorPos(ImVec2(x, footY));
    ImGui::BeginDisabled(!nextOk);
    if (TextButton(nextLabel, Icon::None, nullptr, nw, true) || (nextOk && ImGui::IsKeyPressed(ImGuiKey_Enter, false))) {
        if (next == -2) close = true;
        else if (obStep_ == kObInstall) {
            obError_.clear();
            if (obDryRes_.allConfigured) {
                obApplyDevices(true);
                obEnterStep(kObStarting);
            } else {
                // one elevated run for everything
                std::wstring args = L"setup";
                args += L" --mic \"" + endpointGuid(obMics_[(size_t)obMic_].id) + L"\"";
                if (!obDryRes_.micReplaces.empty()) args += L" --mic-force";
                if (obGoal_ == 1) {
                    args += L" --playback \"" + obOuts_[(size_t)obOut_].guid + L"\"";
                    if (!obDryRes_.pbReplaces.empty()) args += L" --playback-force";
                }
                if (obDryRes_.needUnsigned) args += L" --allow-unsigned";
                wchar_t tmp[MAX_PATH];
                GetTempPathW(MAX_PATH, tmp);
                obLog_ = std::wstring(tmp) + L"gibAudioSetup.log";
                args += L" --log \"" + obLog_ + L"\"";
                const std::wstring exe = exeDir() + L"\\gibAudioApoSetup.exe";
                SHELLEXECUTEINFOW sei{};
                sei.cbSize = sizeof(sei);
                sei.fMask = SEE_MASK_NOCLOSEPROCESS;
                sei.lpVerb = L"runas";
                sei.lpFile = exe.c_str();
                sei.lpParameters = args.c_str();
                sei.nShow = SW_HIDE;
                if (ShellExecuteExW(&sei) && sei.hProcess) obProc_ = sei.hProcess;
                else obError_ = "Windows didn't allow it (the administrator prompt was cancelled). Press Install to try again.";
            }
        } else if (obStep_ == kObMic && obGoal_ == 2) {
            obEnterStep(kObTune);   // leaves the mic step first (closes the probe)
            obApplyDevices(false);
        } else if (next >= 0) {
            obEnterStep(next);
        }
    }
    ImGui::EndDisabled();
    (void)wp;

    if (close) {
        obProbe_.close();
        onboarded_ = true;
        markDirty();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace gib::ui
