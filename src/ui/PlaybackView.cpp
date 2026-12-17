// gibAudio - the PLAYBACK page: a parametric EQ on an output device (headphones,
// speakers), run by the gibAudio APO inside audiodg.exe. A Peace / Equalizer APO
// replacement: same filter types, imports .peace files and Equalizer APO configs.
#include "dsp/EqImport.h"
#include "engine/ParamsIO.h"
#include "ui/App.h"
#include "ui/Layouts.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <imgui.h>
#include <imgui_internal.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace gib::ui {

namespace {

float S() { return ImGui::GetFontSize() / 15.0f; }

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring toWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring exeDir() {
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return n ? fs::path(std::wstring(buf, n)).parent_path().wstring() : std::wstring();
}

std::wstring userPresetDir(const wchar_t* sub = L"playback") {
    PWSTR base = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) dir = std::wstring(base) + L"\\gibAudio\\presets\\" + sub;
    CoTaskMemFree(base);
    return dir;
}

std::string readText(const std::wstring& path) {
    std::ifstream f(fs::path(path), std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const char* const kTypeLabels[] = {"Peak", "Low shelf", "High shelf", "Low pass", "High pass", "Band pass", "Notch", "All pass"};
constexpr int kTypes = (int)PbType::Count;

bool hasGain(int type) {
    return type == (int)PbType::Peak || type == (int)PbType::LowShelf || type == (int)PbType::HighShelf;
}
bool isShelf(int type) { return type == (int)PbType::LowShelf || type == (int)PbType::HighShelf; }

std::string channelLabel(int32_t mask) {
    if (mask == 0) return "All";
    std::string s;
    for (int c = 0; c < kPbMaxCh; ++c)
        if (mask & (1 << c)) s += std::string(s.empty() ? "" : "+") + pbChannelName(c);
    return s;
}

std::string bandSummary(const PbBand& b) {
    char buf[96];
    const std::string f = formatFreq(b.freqHz);
    if (hasGain(b.type)) std::snprintf(buf, sizeof(buf), "%s %s %+.1f dB", kTypeLabels[b.type], f.c_str(), b.gainDb);
    else std::snprintf(buf, sizeof(buf), "%s %s", kTypeLabels[b.type], f.c_str());
    return buf;
}

void sectionTitle(ImDrawList* dl, ImVec2 pos, const char* text) {
    ImGui::PushFont(fontSmallBold());
    dl->AddText(pos, col::textDim, text);
    ImGui::PopFont();
}

} // namespace

// ====================================================================================
// STATE: devices, link, presets, setup tool
// ====================================================================================

void App::pbScanPresets() {
    pbPresets_.clear();
    pbModes_.clear();
    std::vector<PbPreset>* into = &pbPresets_;
    auto scan = [&](const std::wstring& dir, bool user) {
        std::error_code ec;
        if (dir.empty() || !fs::is_directory(dir, ec)) return;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_regular_file() || e.path().extension() != L".ini") continue;
            PbPreset pr;
            pr.path = e.path().wstring();
            pr.text = readText(pr.path);
            pr.user = user;
            const auto kv = parseKeyValues(pr.text);
            auto it = kv.find("preset.name");
            pr.name = it != kv.end() && !it->second.empty() ? it->second : toUtf8(e.path().stem().wstring());
            if (auto d = kv.find("preset.description"); d != kv.end()) pr.description = d->second;
            into->push_back(std::move(pr));
        }
    };
    scan(exeDir() + L"\\presets\\playback", false);
    scan(userPresetDir(), true);
    into = &pbModes_;
    scan(exeDir() + L"\\presets\\playback-modes", false);
    scan(userPresetDir(L"playback-modes"), true);
    for (auto* list : {&pbPresets_, &pbModes_})
        std::sort(list->begin(), list->end(), [](const PbPreset& a, const PbPreset& b) {
            if (a.user != b.user) return !a.user;
            const auto order = [](const PbPreset& p) {   // factory modes: "order = n" sorts them
                const auto kv = parseKeyValues(p.text);
                const auto it = kv.find("preset.order");
                return it != kv.end() ? std::atoi(it->second.c_str()) : 1000;
            };
            const int oa = order(a), ob = order(b);
            if (oa != ob) return oa < ob;
            return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
        });
}

void App::pbApplyMode(const PbPreset* m) {
    beginAction();
    if (!m) {
        pb.mode.enabled = 0;
    } else {
        PlaybackParams q = pb;
        q.mode = PbMode{};
        std::string err;
        if (!deserializePlayback(m->text, q, &err)) {
            notify("Mode " + m->name + ": " + err);
            endAction(nullptr);
            return;
        }
        pb.mode = q.mode;
        pb.mode.enabled = 1;
        pbModeName_ = m->name;
    }
    pbBand = 0;
    endAction(m ? ("Mode: " + m->name).c_str() : "Mode off");
}

void App::pbSelectDevice(const std::wstring& guid) {
    const std::wstring g = guid.empty() ? std::wstring() : endpointGuid(guid);
    if (g == pbGuid_) return;
    closeGesture();
    pbLink_.flush();
    pbGuid_ = g;
    pbLink_.setTarget(g);
    if (!g.empty()) {
        // What this device runs now: the live APO's params, else its saved file.
        PlaybackParams q = defaultPlaybackParams();
        bool have = false;
        if (pbLink_.connect(g)) {
            uint32_t seq = 0;
            have = pbLink_.state()->params.readIfChanged(q, seq);
        }
        if (!have) have = loadPlaybackFile(playbackParamsPath(g), q);
        if (have) pb = q;
    }
    pbBand = std::clamp(pbBand, 0, std::max(0, pb.numBands - 1));
    // Switching devices isn't an edit: no undo step may carry the old device's EQ over.
    history_.rewrite([&](EditState& s) { s.pb = pb; });
    base_.pb = prev_.pb = pb;
    markDirty();
}

void App::pbApply(const PlaybackParams& q, const std::string& presetName, bool user, const char* label) {
    beginAction();
    const int32_t keepEnabled = pb.enabled;
    const PbMode keepMode = pb.mode;   // base presets/imports never touch the mode layer
    pb = q;
    pb.enabled = keepEnabled;
    pb.mode = keepMode;
    pbPresetName_ = presetName;
    pbPresetUser_ = user;
    pbBand = 0;
    endAction(label);
}

bool App::pbRunSetup(const std::wstring& args, const char* what) {
    if (pbSetupProc_) return false;
    const std::wstring exe = exeDir() + L"\\gibAudioApoSetup.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        notify("gibAudioApoSetup.exe is missing next to gibAudio.exe.");
        return false;
    }
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    pbSetupLog_ = std::wstring(tmp) + L"gibAudioSetup.log";
    const std::wstring params = args + L" --log \"" + pbSetupLog_ + L"\"";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        notify("Setup was cancelled (it needs administrator rights).");
        return false;
    }
    pbSetupProc_ = sei.hProcess;
    pbSetupWhat_ = what;
    return true;
}

void App::pbTick() {
    if (time_ - pbScanT_ > (page == 1 ? 3.0 : 20.0)) {
        pbScanT_ = time_;
        pbDevs_ = listPlaybackEndpoints();
        if (pbGuid_.empty())   // first run: a device that already has gibAudio, else the first one
            for (const auto& d : pbDevs_)
                if (!d.gibSlot.empty()) {
                    pbSelectDevice(d.guid);
                    break;
                }
    }
    if (!pbGuid_.empty()) {
        if (!pbLink_.connected() && time_ - pbRetryT_ > 1.0) {
            pbRetryT_ = time_;
            pbLink_.connect(pbGuid_);
        }
        pbLink_.publish(pb);
    }
    if (std::memcmp(&pb, &pbSaved_, sizeof(pb)) != 0) {
        pbSaved_ = pb;
        markDirty();
    }
    if (pbSetupProc_ && WaitForSingleObject((HANDLE)pbSetupProc_, 0) == WAIT_OBJECT_0) {
        DWORD code = 1;
        GetExitCodeProcess((HANDLE)pbSetupProc_, &code);
        CloseHandle((HANDLE)pbSetupProc_);
        pbSetupProc_ = nullptr;
        pbScanT_ = -1e9;   // rescan the devices now
        pbLink_.disconnect();
        if (code != 0) notify(pbSetupWhat_ + " failed (code " + std::to_string(code) + "). Log: " + toUtf8(pbSetupLog_), 15.0);
        else if (micRemoveGuid_.empty()) notify(pbSetupWhat_ + " done. Restart the app that is playing if you don't hear the EQ yet.");
        else notify("gibAudio is off your mic now. Apps that were recording (Discord) may need to rejoin or restart.");
        if (!micRemoveGuid_.empty()) {
            refreshDevices();
            bool still = false;
            for (const auto& e : apoEps_) still |= e.guid == micRemoveGuid_;
            if (!still && apoMode_ && apoGuid_ == micRemoveGuid_) {   // back to the plain mic
                apoMode_ = false;
                apoGuid_.clear();
                restartEngine();
                markDirty();
            }
            micRemoveGuid_.clear();
        }
    }
}

// ====================================================================================
// THE PAGE
// ====================================================================================

// MODE bar: the layer on top of the base (Off, Gaming, Music, ...) and which layer to edit.
void modeBarUi(App& a, ImDrawList* dl, const ImRect& bar) {
    const float s = S();
    PlaybackParams& pb = a.pb;
    const ImRect r = Panel(dl, bar, "MODE  ·  ON TOP OF YOUR BASE EQ");
    ImGui::PushID("modebar");
    float x = r.Min.x;
    const float h = ImGui::GetFrameHeight();
    // right side first: EDIT BASE | MODE, save
    const float segW = std::floor(150.0f * s), saveW = h;
    const float rx = r.Max.x - segW - saveW - 6.0f * s;
    auto chip = [&](const char* label, bool sel, const char* tip) {
        ImGui::PushFont(fontSmallBold());
        const float w = ImGui::CalcTextSize(label).x + 22.0f * s;
        ImGui::PopFont();
        if (x + w > rx - 60.0f * s) return false;   // out of room (the rest stay in the menu)
        const ImVec2 p0(x, r.Min.y);
        ImGui::SetCursorScreenPos(p0);
        const bool clicked = ImGui::InvisibleButton(label, ImVec2(w, h));
        const bool hov = ImGui::IsItemHovered();
        if (hov && tip && *tip) ImGui::SetTooltip("%s", tip);
        const ImU32 ac = col::accent;
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), sel ? ac : hov ? col::fieldHover : col::field, uiRound(h * 0.5f));
        if (!sel) dl->AddRect(p0, ImVec2(p0.x + w, p0.y + h), col::border, uiRound(h * 0.5f));
        ImGui::PushFont(fontSmallBold());
        dl->AddText(ImVec2(p0.x + 11.0f * s, p0.y + (h - ImGui::GetFontSize()) * 0.5f), sel ? col::onAccent : col::text, label);
        ImGui::PopFont();
        x += w + 5.0f * s;
        return clicked;
    };
    const bool on = pb.mode.enabled != 0;
    if (chip("Off", !on, "Just your base EQ.")) a.pbApplyMode(nullptr);
    bool known = false;
    for (const auto& m : a.pbModes_) {
        const bool sel = on && m.name == a.pbModeName_;
        known |= sel;
        if (chip(m.name.c_str(), sel, m.description.c_str())) a.pbApplyMode(&m);
    }
    if (on && !known) chip(a.pbModeName_.empty() ? "Custom" : a.pbModeName_.c_str(), true, "Your own mode settings.");

    ImGui::SetCursorScreenPos(ImVec2(rx, r.Min.y));
    static const char* const kLayers[] = {"EDIT BASE", "EDIT MODE"};
    if (Segmented("##layer", &a.pbLayer, kLayers, 2, segW)) a.pbBand = 0;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Which layer the graph, the band chips and the BAND panel edit.\nBase = your headphones' correction; Mode = the layer on top.");
    ImGui::SetCursorScreenPos(ImVec2(r.Max.x - saveW, r.Min.y));
    if (IconButton("##savemode", Icon::Save, "Save the mode layer as one of your modes")) {
        std::snprintf(a.pbSaveName_, sizeof(a.pbSaveName_), "%s", a.pbModeName_.c_str());
        ImGui::OpenPopup("Save mode");
    }
    ImGui::SetNextWindowSize(ImVec2(380.0f * s, 0));
    if (ImGui::BeginPopupModal("Save mode", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Name");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", a.pbSaveName_, sizeof(a.pbSaveName_), ImGuiInputTextFlags_EnterReturnsTrue);
        std::string name = a.pbSaveName_;
        for (char& c : name)
            if (std::strchr("<>:\"/\\|?*", c)) c = '_';
        ImGui::Spacing();
        ImGui::BeginDisabled(name.empty());
        if (TextButton("Save", Icon::Save, nullptr, 0.0f, true) || (enter && !name.empty())) {
            const std::wstring dir = userPresetDir(L"playback-modes");
            std::error_code ec;
            fs::create_directories(dir, ec);
            PlaybackParams q = pb;
            q.mode.enabled = 1;
            std::ofstream f(fs::path(dir) / (toWide(name) + L".ini"), std::ios::binary | std::ios::trunc);
            f << "preset.name = " << a.pbSaveName_ << "\npreset.description = \n" << serializePlayback(q, kPbModeLayer);
            f.close();
            a.pbScanPresets();
            a.pbModeName_ = a.pbSaveName_;
            a.notify(f ? "Saved mode " + std::string(a.pbSaveName_) + "." : std::string("Couldn't save the mode."));
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (TextButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

namespace {
int g_pbView = 0;   // which channel the response graph draws: 0 both, 1 left, 2 right (page v2)
}

// The response graph with its band handles, for both playback pages. Returns the plot rect.
ImRect Layouts::pbResponsePlot(App& a, ImDrawList* dl, const ImRect& plotPanel, const char* title) {
    const float s = S();
    const ImU32 ac = col::accent;
    PlaybackParams& pb = a.pb;
    PbLink& link = a.pbLink_;
    const bool modeLayer = a.pbLayer == 1;
    PbBand* bands = modeLayer ? pb.mode.bands : pb.bands;
    int32_t& nBands = modeLayer ? pb.mode.numBands : pb.numBands;
    const int maxBands = modeLayer ? kPbModeBands : kPbBands;
    auto bcol = [&](int i, int alpha = 255) { return bandColor(i + (modeLayer ? 6 : 0), alpha); };
    const double fs = link.state() && link.state()->sampleRate.load() ? (double)link.state()->sampleRate.load() : 48000.0;
    const ImRect r = Panel(dl, plotPanel, title);
    float maxAbs = 12.0f;
    for (int i = 0; i < pb.numBands; ++i)
        if (pb.bands[i].on && hasGain(pb.bands[i].type)) maxAbs = std::max(maxAbs, std::fabs(pb.bands[i].gainDb) + 3.0f);
    for (int i = 0; i < pb.mode.numBands && pb.mode.enabled; ++i)
        if (pb.mode.bands[i].on && hasGain(pb.mode.bands[i].type)) maxAbs = std::max(maxAbs, std::fabs(pb.mode.bands[i].gainDb) + 3.0f);
    maxAbs = std::fabs(pb.preampDb) + maxAbs > 24.0f ? 30.0f : maxAbs > 12.0f ? 24.0f : 12.0f;
    const FreqAxis fx{r.Min.x, r.Max.x};
    const DbAxis ax{r.Min.y + 10.0f * s, r.Max.y - 18.0f * s, -maxAbs, maxAbs};

    ImGui::SetCursorScreenPos(r.Min);
    ImGui::InvisibleButton("##pbplot", r.GetSize(), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();

    PlotFrame(dl, r, PlotKind::Screen);
    dl->PushClipRect(r.Min, r.Max, true);
    drawFreqGrid(dl, fx, r.Min.y, r.Max.y, true);
    const float step = maxAbs > 12.0f ? 6.0f : 3.0f;
    ImGui::PushFont(fontTiny());
    for (float d = -maxAbs; d <= maxAbs + 0.01f; d += step) {
        const float y = std::floor(ax.toY(d)) + 0.5f;
        dl->AddLine(ImVec2(r.Min.x, y), ImVec2(r.Max.x, y), d == 0.0f ? col::gridStrong : col::grid);
        char t[16];
        std::snprintf(t, sizeof(t), "%+.0f", d);
        dl->AddText(ImVec2(r.Max.x - ImGui::CalcTextSize(t).x - 4.0f * s, y - ImGui::GetFontSize() - 1.0f), col::textFaint, t);
    }
    ImGui::PopFont();

    // the selected band's own curve, filled
    static std::vector<ImVec2> pts, ptsR;
    const float stepX = 2.0f;
    if (nBands > 0 && a.pbBand < nBands && bands[a.pbBand].on) {
        const PbBand& b = bands[a.pbBand];
        const BiquadCoeffs c = pbBandCoeffs(b, fs);
        const float y0 = ax.toY(0.0f);
        const ImDrawListFlags fl = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        float px = r.Min.x, py = std::clamp(ax.toY((float)design::magnitudeDb(c, fs, fx.toFreq(px))), r.Min.y, r.Max.y);
        for (float x = r.Min.x + stepX; x <= r.Max.x; x += stepX) {
            const float y = std::clamp(ax.toY((float)design::magnitudeDb(c, fs, fx.toFreq(x))), r.Min.y, r.Max.y);
            dl->AddQuadFilled(ImVec2(px, y0), ImVec2(px, py), ImVec2(x, y), ImVec2(x, y0), bcol(a.pbBand, 40));
            px = x;
            py = y;
        }
        dl->Flags = fl;
    }
    // total response per channel
    pts.clear();
    ptsR.clear();
    bool differ = false;
    for (float x = r.Min.x; x <= r.Max.x; x += stepX) {
        const double f = fx.toFreq(x);
        const float l = pb.enabled ? PlaybackChain::responseDb(pb, fs, f, 0) : 0.0f;
        const float rr = pb.enabled ? PlaybackChain::responseDb(pb, fs, f, 1) : 0.0f;
        differ |= std::fabs(l - rr) > 0.05f;
        pts.emplace_back(x, std::clamp(ax.toY(l), r.Min.y - 4, r.Max.y + 4));
        ptsR.emplace_back(x, std::clamp(ax.toY(rr), r.Min.y - 4, r.Max.y + 4));
    }
    auto dist = [](ImU32 x, ImU32 y) {
        int d = 0;
        for (int sh = 0; sh < 24; sh += 8) d += std::abs((int)((x >> sh) & 255) - (int)((y >> sh) & 255));
        return d;
    };
    const ImU32 colR = dist(ac, col::warm) > 150 ? mixCol(ac, col::warm, 0.8f) : bandColor(5);
    if (pb.enabled && pb.mode.enabled) {   // the base alone, for reference
        static std::vector<ImVec2> ptsB;
        ptsB.clear();
        for (float x = r.Min.x; x <= r.Max.x; x += stepX)
            ptsB.emplace_back(x, std::clamp(ax.toY(PlaybackChain::responseDb(pb, fs, fx.toFreq(x), 0, kPbBase)), r.Min.y - 4, r.Max.y + 4));
        dl->AddPolyline(ptsB.data(), (int)ptsB.size(), withAlpha(col::textDim, 150), 0, 1.3f * s);
    }
    if (differ && g_pbView != 1) dl->AddPolyline(ptsR.data(), (int)ptsR.size(), withAlpha(colR, 230), 0, 2.0f * s);
    if (!differ || g_pbView != 2) dl->AddPolyline(pts.data(), (int)pts.size(), pb.enabled ? ac : withAlpha(col::textDim, 160), 0, 2.2f * s);

    // band handles
    int hot = -1;
    float hotD = 12.0f * s;
    auto handlePos = [&](const PbBand& b) {
        return ImVec2(fx.toX(b.freqHz), ax.toY(hasGain(b.type) ? std::clamp(b.gainDb, -maxAbs, maxAbs) : 0.0f));
    };
    for (int i = 0; i < nBands; ++i) {
        const ImVec2 hp = handlePos(bands[i]);
        const float d = std::hypot(io.MousePos.x - hp.x, io.MousePos.y - hp.y);
        if (d < hotD) hotD = d, hot = i;
    }
    static int dragging = -1;
    if (!act) dragging = -1;
    if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (hot >= 0) {
            a.pbBand = hot;
            dragging = hot;
        } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && nBands < maxBands) {
            PbBand nb;
            nb.on = 1;
            nb.type = (int32_t)PbType::Peak;
            nb.freqHz = std::clamp(fx.toFreq(io.MousePos.x), 20.0f, 20000.0f);
            nb.gainDb = std::round(ax.toDb(io.MousePos.y) * 10.0f) / 10.0f;
            nb.q = 1.0f;
            bands[nBands] = nb;
            a.pbBand = nBands++;
            if (modeLayer) pb.mode.enabled = 1;
            dragging = a.pbBand;
        }
    }
    if (dragging >= 0 && dragging < nBands && act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        PbBand& b = bands[dragging];
        const float fine = io.KeyShift ? 0.2f : 1.0f;
        const float nx = fx.toX(b.freqHz) + io.MouseDelta.x * fine;
        b.freqHz = std::clamp(std::round(fx.toFreq(nx)), 10.0f, 22000.0f);
        if (hasGain(b.type)) b.gainDb = std::clamp(b.gainDb - io.MouseDelta.y * fine * (2 * maxAbs) / (ax.y1 - ax.y0), -30.0f, 30.0f);
    }
    if (hov && io.MouseWheel != 0.0f && (hot >= 0 || dragging >= 0)) {
        PbBand& b = bands[dragging >= 0 ? dragging : hot];
        a.pbBand = dragging >= 0 ? dragging : hot;
        if (isShelf(b.type) && b.slopeDb > 0.0f) b.slopeDb = std::clamp(b.slopeDb * std::pow(1.12f, io.MouseWheel), 0.1f, 24.0f);
        else b.q = std::clamp(b.q * std::pow(1.12f, io.MouseWheel), 0.1f, 30.0f);
    }
    for (int i = 0; i < nBands; ++i) {
        const PbBand& b = bands[i];
        const ImVec2 hp = handlePos(b);
        const bool sel = i == a.pbBand;
        const float rad = (sel ? 8.5f : 7.0f) * s;
        const ImU32 c = bcol(i, b.on ? 255 : 90);
        dl->AddCircleFilled(hp, rad, b.on ? withAlpha(c, sel ? 255 : 200) : col::plotBg);
        dl->AddCircle(hp, rad, sel || i == hot ? col::white : withAlpha(c, 255), 0, (sel ? 2.0f : 1.4f) * s);
        char n[4];
        std::snprintf(n, sizeof(n), "%d", i + 1);
        ImGui::PushFont(fontTiny());
        const ImVec2 ts = ImGui::CalcTextSize(n);
        dl->AddText(ImVec2(hp.x - ts.x * 0.5f, hp.y - ts.y * 0.5f), b.on ? col::onAccent : c, n);
        ImGui::PopFont();
    }
    if (hov && hot >= 0 && dragging < 0) {
        const PbBand& b = bands[hot];
        ImGui::SetTooltip("%d: %s  Q %.2f  (%s)\nDrag: frequency/gain  ·  wheel: %s  ·  Shift: fine", hot + 1, bandSummary(b).c_str(), b.q,
                          channelLabel(b.channelMask).c_str(), isShelf(b.type) && b.slopeDb > 0 ? "slope" : "width (Q)");
    } else if (hov && hot < 0 && dragging < 0) {
        ImGui::SetTooltip("%s  ·  %+.1f dB\nDouble-click to add a band here", formatFreq(fx.toFreq(io.MousePos.x)).c_str(), ax.toDb(io.MousePos.y));
    }
    // legend
    float lx = r.Min.x + 10.0f * s;
    const float ly = r.Min.y + 8.0f * s;
    ImGui::PushFont(fontSmall());
    auto legend = [&](ImU32 c, const char* t) {
        dl->AddLine(ImVec2(lx, ly + 7.0f * s), ImVec2(lx + 14.0f * s, ly + 7.0f * s), c, 2.0f * s);
        dl->AddText(ImVec2(lx + 19.0f * s, ly), col::textDim, t);
        lx += 19.0f * s + ImGui::CalcTextSize(t).x + 14.0f * s;
    };
    if (pb.enabled && pb.mode.enabled) legend(withAlpha(col::textDim, 150), "base only");
    if (!pb.enabled) legend(withAlpha(col::textDim, 160), "EQ off: flat");
    else if (differ) {
        legend(ac, "left");
        legend(colR, "right");
    } else legend(ac, "left = right");
    ImGui::PopFont();
    dl->PopClipRect();
    PlotFrameBorder(dl, r, PlotKind::Screen);
    return r;
}

// Import file / From Equalizer APO / Save as preset / Flat, in the two bottom rows of r.
void Layouts::pbPresetButtons(App& a, const ImRect& r) {
    const float s = S();
    const float btnH = ImGui::GetFrameHeight();
    PlaybackParams& pb = a.pb;
    const float bw = std::floor((r.GetWidth() - 6.0f * s) * 0.5f);
    float y = r.Max.y - 2 * btnH - 6.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x, y));
    if (TextButton("Import file...", Icon::None, "Load a Peace preset (.peace) or an Equalizer APO config (.txt).", bw)) {
        wchar_t file[MAX_PATH * 2] = L"";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = (HWND)ImGui::GetMainViewport()->PlatformHandleRaw;
        ofn.lpstrFilter = L"Peace / Equalizer APO (*.peace;*.txt)\0*.peace;*.txt\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH * 2;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            EqImportResult res;
            std::string err;
            if (importEqFile(file, res, &err)) {
                a.pbApply(res.params, res.name, false, ("Import " + res.name).c_str());
                a.pbPresetName_.clear();
                a.notify(res.warnings.empty() ? "Imported " + res.name + "."
                                              : "Imported " + res.name + " (" + std::to_string(res.warnings.size()) + " note(s): " + res.warnings[0] + ")",
                         12.0);
            } else {
                a.notify("Import failed: " + err, 12.0);
            }
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x + bw + 6.0f * s, y));
    const std::wstring eapoCfg = L"C:\\Program Files\\EqualizerAPO\\config\\config.txt";
    const bool haveEapo = GetFileAttributesW(eapoCfg.c_str()) != INVALID_FILE_ATTRIBUTES;
    ImGui::BeginDisabled(!haveEapo);
    if (TextButton("From Equalizer APO", Icon::None,
                   haveEapo ? "Copy what Equalizer APO / Peace is applying right now (reads its config.txt; changes nothing there)."
                            : "Equalizer APO isn't installed.",
                   bw)) {
        EqImportResult res;
        std::string err;
        if (importEqFile(eapoCfg, res, &err)) {
            a.pbApply(res.params, "", false, "Import from Equalizer APO");
            a.notify(res.warnings.empty() ? std::string("Copied the current Equalizer APO settings.")
                                          : "Copied the current Equalizer APO settings (" + res.warnings[0] + ")",
                     12.0);
        } else {
            a.notify("Import failed: " + err, 12.0);
        }
    }
    ImGui::EndDisabled();
    y += btnH + 6.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x, y));
    if (TextButton("Save as preset...", Icon::Save, "Save the current EQ as one of your presets.", bw)) {
        std::snprintf(a.pbSaveName_, sizeof(a.pbSaveName_), "%s", a.pbPresetName_.c_str());
        ImGui::OpenPopup("Save playback preset");
    }
    ImGui::SetCursorScreenPos(ImVec2(r.Min.x + bw + 6.0f * s, y));
    if (TextButton("Flat", Icon::Reset, "Remove every band and gain (keeps the device).", bw)) {
        PlaybackParams q = defaultPlaybackParams();
        a.pbApply(q, "", false, "Playback: flat");
    }

    ImGui::SetNextWindowSize(ImVec2(380.0f * s, 0));
    if (ImGui::BeginPopupModal("Save playback preset", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Name");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", a.pbSaveName_, sizeof(a.pbSaveName_), ImGuiInputTextFlags_EnterReturnsTrue);
        std::string name = a.pbSaveName_;
        for (char& c : name)
            if (std::strchr("<>:\"/\\|?*", c)) c = '_';
        ImGui::Spacing();
        ImGui::BeginDisabled(name.empty());
        if (TextButton("Save", Icon::Save, nullptr, 0.0f, true) || (enter && !name.empty())) {
            const std::wstring dir = userPresetDir();
            std::error_code ec;
            fs::create_directories(dir, ec);
            std::ofstream f(fs::path(dir) / (toWide(name) + L".ini"), std::ios::binary | std::ios::trunc);
            f << "preset.name = " << a.pbSaveName_ << "\npreset.description = \n" << serializePlayback(pb, kPbBase);
            f.close();
            a.pbScanPresets();
            a.pbPresetName_ = a.pbSaveName_;
            a.pbPresetUser_ = true;
            a.notify(f ? "Saved preset " + std::string(a.pbSaveName_) + "." : std::string("Couldn't save the preset."));
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (TextButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void playbackPage(App& a, const ImRect& area) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const ImU32 ac = col::accent;
    setAccent(ac);
    PlaybackParams& pb = a.pb;
    PbLink& link = a.pbLink_;
    const PlaybackEndpoint* dev = nullptr;
    for (const auto& d : a.pbDevs_)
        if (d.guid == a.pbGuid_) dev = &d;

    const float sideW = std::floor(310.0f * s);
    const ImRect side(area.Min, ImVec2(area.Min.x + sideW, area.Max.y));
    const ImRect main(ImVec2(side.Max.x + gap, area.Min.y), area.Max);

    // ---------------------------------------------------------------- left: device
    const float devH = std::floor(206.0f * s);
    {
        ImGui::PushID("dev");
        const ImRect r = Panel(dl, ImRect(side.Min, ImVec2(side.Max.x, side.Min.y + devH)), "OUTPUT DEVICE");
        const float w = r.GetWidth();
        ImGui::SetCursorScreenPos(r.Min);
        const std::string preview = dev ? dev->name : a.pbGuid_.empty() ? std::string("Choose a device...") : std::string("(not connected)");
        if (ComboBegin("##pbdev", preview.c_str(), w)) {
            for (const auto& d : a.pbDevs_) {
                std::string label = d.name;
                if (!d.gibSlot.empty()) label += "   [gibAudio]";
                else if (d.eapo) label += "   [Equalizer APO]";
                if (ImGui::Selectable(label.c_str(), d.guid == a.pbGuid_)) a.pbSelectDevice(d.guid);
            }
            ImGui::EndCombo();
        }
        float y = ImGui::GetItemRectMax().y + 10.0f * s;
        auto line = [&](ImU32 c, const char* text) {
            ImGui::PushFont(fontSmall());
            ImGui::PushStyleColor(ImGuiCol_Text, toVec4(c));
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, y));
            ImGui::PushTextWrapPos(r.Max.x);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::PopFont();
            y = ImGui::GetItemRectMax().y + 4.0f * s;
        };
        const bool busy = a.pbSetupProc_ != nullptr;
        if (!dev) {
            line(col::textDim, "Pick the headphones or speakers to EQ. The EQ runs inside Windows, so every app you hear goes through it.");
        } else if (!dev->gibSlot.empty()) {
            if (link.processing()) {
                char buf[160];
                const PlaybackShared* st = link.state();
                std::snprintf(buf, sizeof(buf), "Active: %u Hz, %u ch, %.2f %% CPU", st->sampleRate.load(), st->channels.load(), st->loadPct.load());
                line(col::open, buf);
            } else {
                line(col::textDim, link.connected() ? "Installed. Idle: nothing is playing on this device."
                                                    : "Installed. Starts with the next sound on this device.");
            }
            if (dev->eapo) line(col::warm, "Equalizer APO is also on this device. Turn it off there (Device Selector) or both EQs apply.");
            y += 4.0f * s;
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, y));
            ImGui::BeginDisabled(busy);
            if (TextButton("Remove from this device", Icon::Minus, "Uninstalls the gibAudio APO from this output and restores what was there before (asks for administrator rights).")) {
                a.pbRunSetup(L"uninstall \"" + dev->guid + L"\"", "Removing gibAudio");
            }
            ImGui::EndDisabled();
        } else {
            line(col::textDim, "gibAudio isn't installed on this device yet. Until it is, the EQ here is only saved, not heard.");
            if (dev->eapo) line(col::warm, "Equalizer APO (Peace) is installed here. Installing moves it aside on this device (backed up) so the EQ isn't applied twice; Remove puts it back exactly. Tip: press From Equalizer APO first to bring your current Peace EQ over.");
            y += 4.0f * s;
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, y));
            ImGui::BeginDisabled(busy);
            if (TextButton(busy ? "Working..." : "Install on this device", Icon::Plus,
                           "Installs the gibAudio APO on this output (asks for administrator rights). Audio on it restarts briefly.", 0.0f, true))
                a.pbRunSetup(L"install \"" + dev->guid + L"\"" + (dev->eapo ? L" --force" : L""), "Installing gibAudio");
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- left: presets
    {
        ImGui::PushID("presets");
        const ImRect r = Panel(dl, ImRect(ImVec2(side.Min.x, side.Min.y + devH + gap), side.Max), "PRESETS");
        const float btnH = ImGui::GetFrameHeight();
        const float listH = r.GetHeight() - 2 * (btnH + 6.0f * s) - 6.0f * s;
        ImGui::SetCursorScreenPos(r.Min);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, toVec4(col::well));
        ImGui::BeginChild("##pblist", ImVec2(r.GetWidth(), std::max(listH, 40.0f * s)), ImGuiChildFlags_Borders);
        bool userHeader = false;
        for (int i = 0; i < (int)a.pbPresets_.size(); ++i) {
            const auto& pr = a.pbPresets_[(size_t)i];
            if (pr.user && !userHeader) {
                userHeader = true;
                ImGui::PushFont(fontTiny());
                ImGui::TextColored(toVec4(col::textFaint), "YOUR PRESETS");
                ImGui::PopFont();
            }
            ImGui::PushID(i);
            const bool sel = pr.name == a.pbPresetName_ && pr.user == a.pbPresetUser_;
            if (ImGui::Selectable(pr.name.c_str(), sel)) {
                PlaybackParams q = defaultPlaybackParams();
                std::string err;
                if (deserializePlayback(pr.text, q, &err)) a.pbApply(q, pr.name, pr.user, ("Playback preset: " + pr.name).c_str());
                else a.notify("Preset " + pr.name + ": " + err);
            }
            if (!pr.description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", pr.description.c_str());
            ImGui::PopID();
        }
        if (a.pbPresets_.empty()) ImGui::TextColored(toVec4(col::textFaint), "No playback presets found.");
        ImGui::EndChild();
        ImGui::PopStyleColor();

        Layouts::pbPresetButtons(a, r);
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- main: response plot
    const float ctrlH = std::floor(PanelHeaderH() + KnobSize().y + 14.0f * s);
    const float chipH = std::floor(30.0f * s);
    const float modeH = std::floor(PanelHeaderH() + ImGui::GetFrameHeight() + 6.0f * s);
    const ImRect modeBar(main.Min, ImVec2(main.Max.x, main.Min.y + modeH));
    const ImRect plotPanel(ImVec2(main.Min.x, modeBar.Max.y + gap), ImVec2(main.Max.x, main.Max.y - ctrlH - chipH - 2 * gap));
    // which layer the graph handles, chips and BAND panel edit
    const bool modeLayer = a.pbLayer == 1;
    PbBand* bands = modeLayer ? pb.mode.bands : pb.bands;
    int32_t& nBands = modeLayer ? pb.mode.numBands : pb.numBands;
    const int maxBands = modeLayer ? kPbModeBands : kPbBands;
    auto bcol = [&](int i, int alpha = 255) { return bandColor(i + (modeLayer ? 6 : 0), alpha); };
    a.pbBand = std::clamp(a.pbBand, 0, std::max(0, nBands - 1));
    modeBarUi(a, dl, modeBar);
    g_pbView = 0;
    Layouts::pbResponsePlot(a, dl, plotPanel, "FREQUENCY RESPONSE  ·  LEFT AND RIGHT");

    // ---------------------------------------------------------------- band chips
    {
        float x = main.Min.x;
        const float y = plotPanel.Max.y + gap;
        const float cw = std::floor(42.0f * s);
        for (int i = 0; i < nBands; ++i) {
            const PbBand& b = bands[i];
            const ImRect cr(ImVec2(x, y), ImVec2(x + cw, y + chipH));
            ImGui::SetCursorScreenPos(cr.Min);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##chip", cr.GetSize())) a.pbBand = i;
            const bool h = ImGui::IsItemHovered();
            if (h) ImGui::SetTooltip("%d: %s", i + 1, bandSummary(b).c_str());
            ImGui::PopID();
            const bool sel = i == a.pbBand;
            const ImU32 c = bcol(i);
            dl->AddRectFilled(cr.Min, cr.Max, sel ? withAlpha(c, 70) : h ? col::fieldHover : col::field, uiRound(5.0f * s));
            dl->AddRect(cr.Min, cr.Max, sel ? c : withAlpha(c, b.on ? 140 : 50), uiRound(5.0f * s), 0, sel ? 1.6f * s : 1.0f);
            dl->AddRectFilled(ImVec2(cr.Min.x + 7.0f * s, cr.GetCenter().y - 3.0f * s), ImVec2(cr.Min.x + 13.0f * s, cr.GetCenter().y + 3.0f * s),
                              b.on ? c : withAlpha(c, 60), 3.0f * s);
            char n[4];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            ImGui::PushFont(fontSmallBold());
            dl->AddText(ImVec2(cr.Min.x + 18.0f * s, cr.GetCenter().y - ImGui::GetFontSize() * 0.5f), b.on ? col::text : col::textFaint, n);
            ImGui::PopFont();
            x += cw + 4.0f * s;
        }
        if (nBands < maxBands) {
            ImGui::SetCursorScreenPos(ImVec2(x, y + (chipH - ImGui::GetFrameHeight()) * 0.5f));
            if (TextButton("Add band", Icon::Plus, "Add a band (or double-click the graph where you want it).")) {
                PbBand nb;
                nb.on = 1;
                nb.q = 1.0f;
                bands[nBands] = nb;
                a.pbBand = nBands++;
                if (modeLayer) pb.mode.enabled = 1;
            }
            x = ImGui::GetItemRectMax().x + 10.0f * s;
        }
        // right side: live output meters + clip guard
        const PlaybackShared* st = link.processing() ? link.state() : nullptr;
        const float mw = std::floor(150.0f * s);
        float mx = main.Max.x - 2 * mw - 110.0f * s;
        if (mx > x) {
            ImGui::PushFont(fontTiny());
            for (int c = 0; c < 2; ++c) {
                const float db = st ? st->peakOutDb[c].load() : -120.0f;
                dl->AddText(ImVec2(mx, y + chipH * 0.5f - ImGui::GetFontSize() * 0.5f), col::textDim, c ? "R" : "L");
                ImGui::SetCursorScreenPos(ImVec2(mx + 10.0f * s, y + chipH * 0.5f - 4.0f * s));
                HMeter(db, db, ImVec2(mw - 18.0f * s, 8.0f * s));
                mx += mw;
            }
            const float g = st ? st->guardDb.load() : 0.0f;
            char t[48];
            std::snprintf(t, sizeof(t), g < -0.05f ? "GUARD %.1f dB" : "GUARD  -", g);
            dl->AddText(ImVec2(mx + 4.0f * s, y + chipH * 0.5f - ImGui::GetFontSize() * 0.5f), g < -0.05f ? col::warm : col::textFaint, t);
            ImGui::PopFont();
        }
    }

    // ---------------------------------------------------------------- controls: band | output
    const float cy0 = main.Max.y - ctrlH;
    const ImVec2 ks = KnobSize();
    const float bandW = std::floor(std::max(ks.x * 3.0f + 250.0f * s, main.GetWidth() * 0.52f));
    {
        ImGui::PushID("band");
        char title[48];
        if (nBands > 0) std::snprintf(title, sizeof(title), modeLayer ? "MODE BAND %d" : "BAND %d", std::clamp(a.pbBand, 0, nBands - 1) + 1);
        else std::snprintf(title, sizeof(title), "BAND");
        const ImU32 bc = nBands > 0 ? bcol(std::clamp(a.pbBand, 0, nBands - 1)) : ac;
        const ImRect r = Panel(dl, ImRect(ImVec2(main.Min.x, cy0), ImVec2(main.Min.x + bandW, main.Max.y)), title, bc);
        if (nBands == 0) {
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, r.Min.y + 8.0f * s));
            ImGui::TextColored(toVec4(col::textDim), "No bands yet. Load a preset, import from Peace / Equalizer APO,\nor double-click the graph to add one.");
        } else {
            a.pbBand = std::clamp(a.pbBand, 0, nBands - 1);
            PbBand& b = bands[a.pbBand];
            setAccent(bc);
            const float colW = 150.0f * s;
            ImGui::SetCursorScreenPos(r.Min);
            PowerButton("##on", &b.on, 0.0f, bc);
            ImGui::SameLine(0, 8.0f * s);
            int type = std::clamp((int)b.type, 0, kTypes - 1);
            if (ComboBegin("##type", kTypeLabels[type], colW - ImGui::GetFrameHeight() - 8.0f * s)) {
                for (int t = 0; t < kTypes; ++t)
                    if (ImGui::Selectable(kTypeLabels[t], t == type)) b.type = t;
                ImGui::EndCombo();
            }
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x, ImGui::GetItemRectMax().y + 6.0f * s));
            const std::string chPrev = channelLabel(b.channelMask);
            ImGui::PushFont(fontSmall());
            ImGui::TextColored(toVec4(col::textDim), "Channel");
            ImGui::PopFont();
            ImGui::SameLine(0, 6.0f * s);
            if (ComboBegin("##ch", chPrev.c_str(), colW - ImGui::GetItemRectSize().x - 6.0f * s)) {
                if (ImGui::Selectable("All", b.channelMask == 0)) b.channelMask = 0;
                for (int c = 0; c < kPbMaxCh; ++c)
                    if (ImGui::Selectable(pbChannelName(c), b.channelMask == (1 << c))) b.channelMask = 1 << c;
                ImGui::EndCombo();
            }
            if (isShelf(b.type)) {
                ImGui::SetCursorScreenPos(ImVec2(r.Min.x, ImGui::GetItemRectMax().y + 6.0f * s));
                int mode = b.slopeDb > 0.0f ? 1 : 0;
                const char* const ml[] = {"Q", "Slope"};
                if (Segmented("##shape", &mode, ml, 2, colW)) {
                    if (mode == 1 && b.slopeDb <= 0.0f) b.slopeDb = 12.0f;
                    if (mode == 0) b.slopeDb = 0.0f;
                }
                Tip("Shelf shape: by Q (resonance), or by slope in dB per octave like Equalizer APO's 'LSC 12 dB'.");
            }
            ImGui::SetCursorScreenPos(ImVec2(r.Max.x - 36.0f * s, r.Min.y));
            IconButtonStyle del;
            del.framed = false;
            if (IconButton("##del", Icon::Minus, "Delete this band", del)) {
                for (int i = a.pbBand; i + 1 < nBands; ++i) bands[i] = bands[i + 1];
                bands[--nBands] = PbBand{};
                a.pbBand = std::max(0, a.pbBand - 1);
            } else {
                float kx = r.Min.x + colW + 18.0f * s;
                auto knobAt = [&](auto&& fn) {
                    ImGui::SetCursorScreenPos(ImVec2(kx, r.Min.y));
                    fn();
                    kx += ks.x + 6.0f * s;
                };
                KnobStyle k;
                k.color = bc;
                k.tip = "Center (or corner) frequency.";
                knobAt([&] { Knob("##f", "FREQ", &b.freqHz, 10.0f, 22000.0f, 1000.0f, Unit::Hz, Scale::Log, k); });
                k.tip = "Boost (+) or cut (-) at this frequency.";
                ImGui::BeginDisabled(!hasGain(b.type));
                knobAt([&] { Knob("##g", "GAIN", &b.gainDb, -30.0f, 30.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
                ImGui::EndDisabled();
                if (isShelf(b.type) && b.slopeDb > 0.0f) {
                    k.tip = "Shelf slope in dB per octave.";
                    knobAt([&] { Knob("##sl", "SLOPE", &b.slopeDb, 0.1f, 24.0f, 12.0f, Unit::Db, Scale::Log, k); });
                } else {
                    k.tip = "Width: low Q = broad, high Q = narrow.";
                    knobAt([&] { Knob("##q", "Q", &b.q, 0.1f, 30.0f, 0.7071f, Unit::Q, Scale::Log, k); });
                }
            }
            setAccent(ac);
        }
        ImGui::PopID();
    }
    if (modeLayer) {   // the mode's gain and enhancements
        ImGui::PushID("enh");
        EnhanceParams& e = pb.mode.enhance;
        const ImRect r = Panel(dl, ImRect(ImVec2(main.Min.x + bandW + gap, cy0), main.Max), "ENHANCE  ·  ZERO LATENCY");
        KnobStyle k;
        k.diameter = 34.0f;
        const int n = 10;
        k.width = std::min(64.0f, (r.GetWidth() / s - 4.0f * (n - 1)) / n);
        const ImVec2 kz = KnobSize(k);
        float kx = r.Min.x;
        bool ch = false;
        auto knobAt = [&](auto&& fn) {
            ImGui::SetCursorScreenPos(ImVec2(kx, r.Min.y + std::max(0.0f, (r.GetHeight() - kz.y) * 0.5f)));
            ch |= fn();
            kx += kz.x + 4.0f * s;
        };
        k.tip = "Gain of the mode layer, added to the preamp while the mode is on (lower it when the mode boosts).";
        knobAt([&] { return Knob("##mgain", "GAIN", &pb.mode.gainDb, -18.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
        const EnhanceParams old = e;
        k.tip = "Virtual speakers: sound comes from in front of you instead of inside your head (a head model, no added latency).";
        knobAt([&] { return Knob("##spk", "SPEAKERS", &e.spkAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Where the virtual speakers stand: narrow (20 deg) to wide (60 deg).";
        knobAt([&] { return Knob("##ang", "ANGLE", &e.spkAngleDeg, 20.0f, 60.0f, 30.0f, Unit::Degrees, Scale::Linear, k); });
        k.tip = "Room reflections around the virtual speakers: more space and depth.";
        knobAt([&] { return Knob("##room", "ROOM", &e.spkRoom, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Footsteps and detail: lifts quiet cues in the focus range, more the quieter they are (up to +9 dB).";
        knobAt([&] { return Knob("##det", "DETAIL", &e.detailAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Center of the detail lift: 1.5 kHz (body of steps) to 5 kHz (crisp cues).";
        knobAt([&] { return Knob("##foc", "FOCUS", &e.detailFocusHz, 1500.0f, 5000.0f, 3000.0f, Unit::Hz, Scale::Log, k); });
        k.tip = "The low thump of footsteps (around 150 Hz), lifted when quiet.";
        knobAt([&] { return Knob("##thump", "THUMP", &e.detailThump, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Blast taming: explosions and gunfire are turned down instantly so they don't drown out the next cue.";
        knobAt([&] { return Knob("##blast", "BLAST", &e.blastTaming, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Leveler (like Windows' Loudness Equalization): quiet parts up, loud parts down. Great at night.";
        knobAt([&] { return Knob("##lev", "LEVELER", &e.levelAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
        k.tip = "Stereo width: 0% mono, 100% unchanged, 200% extra wide.";
        knobAt([&] { return Knob("##width", "WIDTH", &e.width, 0.0f, 2.0f, 1.0f, Unit::Percent, Scale::Linear, k); });
        if (ch && std::memcmp(&old, &e, sizeof(e)) != 0) {
            e.enabled = 1;          // touching a knob turns the enhancements on
            pb.mode.enabled = 1;    // ... and the mode
        }
        ImGui::PopID();
    } else {
        ImGui::PushID("out");
        const ImRect r = Panel(dl, ImRect(ImVec2(main.Min.x + bandW + gap, cy0), main.Max), "OUTPUT");
        float kx = r.Min.x;
        KnobStyle k;
        // narrow page (e.g. beside the sidebar rail): slimmer knobs, so the switches stay inside
        const float fit = (r.GetWidth() - 118.0f * s) / 4.0f - 4.0f * s;
        if (fit < ks.x) k.width = std::max(48.0f, fit / s);
        const float kw = KnobSize(k).x;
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
        const float tw = std::max(110.0f * s, r.Max.x - kx - 4.0f * s);
        float ty = r.Min.y;
        auto toggleAt = [&](const char* label, int32_t* v, const char* tip) {
            ImGui::SetCursorScreenPos(ImVec2(kx, ty));
            Toggle(label, v, tip, tw);
            ty += ImGui::GetFrameHeight() + 5.0f * s;
        };
        toggleAt("EQ on", &pb.enabled, "Turn the whole playback EQ on or off (the top-right BYPASS does the same on this page).");
        toggleAt("Swap L/R", &pb.swapLR, "Swap the left and right channels (like Peace's Copy: L=R R=L).");
        toggleAt("Mono", &pb.mono, "Both ears get (L+R)/2.");
        toggleAt("Clip guard", &pb.clipGuard, "Off (default, like Equalizer APO / Peace): nothing changes your level; peaks above 0 dB can clip.\n"
                 "On: turns the whole mix down for a moment whenever a peak would clip. Safe, but on loud, bass-heavy "
                 "music it makes everything quieter and the bass pump. Lowering PREAMP is the cleaner fix.");
        ImGui::PopID();
    }
}

// ====================================================================================
// PLAYBACK PAGE V2 (layout concept 8): the same page, reorganised.
// Device bar on top (device, state, A/B compare, EQ on), a searchable preset library on
// the left, the response graph with a headroom readout, every band at once in a table,
// and a proper output column with L/R meters on the right.
// ====================================================================================

void Layouts::playback2(App& a, const ImRect& area) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = std::floor(8.0f * s);
    const float fh = ImGui::GetFrameHeight();
    const ImU32 ac = col::accent;
    setAccent(ac);
    PlaybackParams& pb = a.pb;
    PbLink& link = a.pbLink_;
    const PlaybackEndpoint* dev = nullptr;
    for (const auto& d : a.pbDevs_)
        if (d.guid == a.pbGuid_) dev = &d;
    const bool busy = a.pbSetupProc_ != nullptr;
    const PlaybackShared* st = link.processing() ? link.state() : nullptr;
    const double rate = link.state() && link.state()->sampleRate.load() ? (double)link.state()->sampleRate.load() : 48000.0;

    // A/B compare: two slots for this session. The other slot starts as a copy.
    static struct {
        PlaybackParams slot[2];
        int cur = 0;
        bool init = false;
        std::wstring guid;
    } ab;
    if (!ab.init || ab.guid != a.pbGuid_) {
        ab.slot[0] = ab.slot[1] = pb;
        ab.cur = 0;
        ab.init = true;
        ab.guid = a.pbGuid_;
    }

    // ---------------------------------------------------------------- device bar
    const float devH = std::floor(44.0f * s);
    const ImRect bar(area.Min, ImVec2(area.Max.x, area.Min.y + devH));
    {
        ImGui::PushID("pb2bar");
        DrawChrome(dl, bar, Chrome::StatusBar);
        const float by = std::floor(bar.GetCenter().y - fh * 0.5f);
        float x = bar.Min.x + 14.0f * s;
        ImGui::PushFont(fontSmallBold());
        dl->AddText(ImVec2(x, std::floor(bar.GetCenter().y - ImGui::GetFontSize() * 0.5f)), col::textDim, "OUTPUT DEVICE");
        x += ImGui::CalcTextSize("OUTPUT DEVICE").x + 10.0f * s;
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(x, by));
        const std::string preview = dev ? dev->name : a.pbGuid_.empty() ? std::string("Choose a device...") : std::string("(not connected)");
        const float comboW = std::floor(std::min(320.0f * s, bar.GetWidth() * 0.26f));
        if (ComboBegin("##pbdev", preview.c_str(), comboW)) {
            for (const auto& d : a.pbDevs_) {
                std::string label = d.name;
                if (!d.gibSlot.empty()) label += "   [gibAudio]";
                else if (d.eapo) label += "   [Equalizer APO]";
                if (ImGui::Selectable(label.c_str(), d.guid == a.pbGuid_)) a.pbSelectDevice(d.guid);
            }
            ImGui::EndCombo();
        }
        x += comboW + 12.0f * s;

        // state pill
        const bool installed = dev && !dev->gibSlot.empty();
        char pill[96];
        ImU32 pc = col::textDim;
        if (!dev) std::snprintf(pill, sizeof(pill), "No device chosen");
        else if (installed && link.processing()) {
            std::snprintf(pill, sizeof(pill), "EQ installed and active");
            pc = col::open;
        } else if (installed) std::snprintf(pill, sizeof(pill), link.connected() ? "Installed  ·  idle" : "Installed  ·  starts with the next sound");
        else {
            std::snprintf(pill, sizeof(pill), "Not installed: saved, not heard");
            pc = col::warm;
        }
        ImGui::PushFont(fontSmall());
        const float pw = ImGui::CalcTextSize(pill).x + 30.0f * s;
        const ImRect pr(ImVec2(x, by + 2.0f * s), ImVec2(x + pw, by + fh - 2.0f * s));
        dl->AddRectFilled(pr.Min, pr.Max, withAlpha(pc, 28), pr.GetHeight() * 0.5f);
        dl->AddRect(pr.Min, pr.Max, withAlpha(pc, 150), pr.GetHeight() * 0.5f);
        dl->AddCircleFilled(ImVec2(pr.Min.x + 12.0f * s, pr.GetCenter().y), 3.5f * s, pc, 12);
        dl->AddText(ImVec2(pr.Min.x + 21.0f * s, std::floor(pr.GetCenter().y - ImGui::GetFontSize() * 0.5f)), pc == col::textDim ? col::text : pc, pill);
        ImGui::PopFont();
        if (ImGui::IsMouseHoveringRect(pr.Min, pr.Max) && ImGui::IsWindowHovered()) {
            if (st)
                ImGui::SetTooltip("Active: %u Hz, %u ch, %.2f %% CPU\nRuns inside Windows: every app you hear goes through it, even with gibAudio closed.%s", st->sampleRate.load(),
                                  st->channels.load(), st->loadPct.load(), dev && dev->eapo ? "\nEqualizer APO is also on this device: turn it off there or both EQs apply." : "");
            else if (!dev) ImGui::SetTooltip("Pick the headphones or speakers to EQ.");
            else if (!installed) ImGui::SetTooltip("gibAudio isn't installed on this device yet. Until it is, the EQ here is only saved, not heard.");
            else ImGui::SetTooltip("Runs inside Windows: every app you hear goes through it, even with gibAudio closed.");
        }
        x += pw + 10.0f * s;
        if (dev) {
            ImGui::SetCursorScreenPos(ImVec2(x, by));
            ImGui::BeginDisabled(busy);
            if (installed) {
                if (TextButton("Remove", Icon::Minus, "Uninstalls the gibAudio APO from this output and restores what was there before (asks for administrator rights)."))
                    a.pbRunSetup(L"uninstall \"" + dev->guid + L"\"", "Removing gibAudio");
            } else if (TextButton(busy ? "Working..." : "Install on this device", Icon::Plus,
                                  dev->eapo ? "Installs the gibAudio APO on this output (asks for administrator rights). Equalizer APO is moved aside on this device (backed up); Remove puts it back."
                                            : "Installs the gibAudio APO on this output (asks for administrator rights). Audio on it restarts briefly.",
                                  0.0f, true)) {
                a.pbRunSetup(L"install \"" + dev->guid + L"\"" + (dev->eapo ? L" --force" : L""), "Installing gibAudio");
            }
            ImGui::EndDisabled();
            if (dev->eapo && installed) {
                ImGui::SameLine(0, 8.0f * s);
                ImGui::PushFont(fontSmall());
                ImGui::TextColored(toVec4(col::warm), "Equalizer APO is also on this device");
                ImGui::PopFont();
            }
        }

        // right: COMPARE A | B, copy, EQ ON
        float rx = bar.Max.x - 12.0f * s;
        const float onW = std::floor(96.0f * s);
        rx -= onW;
        ImGui::SetCursorScreenPos(ImVec2(rx, by));
        if (TextButton(pb.enabled ? "EQ ON" : "EQ OFF", Icon::Power, "Turn the whole playback EQ on or off (the top-right BYPASS does the same on this page).", onW, pb.enabled != 0))
            pb.enabled = !pb.enabled;
        const float cpW = std::floor(64.0f * s);
        rx -= cpW + 14.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(rx, by));
        if (TextButton(ab.cur == 0 ? "A > B" : "B > A", Icon::None, "Copy what you hear now into the other slot.", cpW)) {
            ab.slot[1 - ab.cur] = pb;
            a.notify(ab.cur == 0 ? "Copied A to B." : "Copied B to A.");
        }
        const float segW = std::floor(76.0f * s);
        rx -= segW + 6.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(rx, by));
        static const char* const kAb[] = {"A", "B"};
        int sel = ab.cur;
        if (Segmented("##ab", &sel, kAb, 2, segW)) {
            ab.slot[ab.cur] = pb;
            ab.cur = sel;
            pb = ab.slot[sel];
            a.pbBand = 0;
        }
        Tip("Compare two versions of the EQ. Edits go to the selected slot; both last until you close gibAudio or pick another device.");
        ImGui::PushFont(fontSmallBold());
        const float cw = ImGui::CalcTextSize("COMPARE").x;
        dl->AddText(ImVec2(rx - cw - 8.0f * s, std::floor(bar.GetCenter().y - ImGui::GetFontSize() * 0.5f)), col::textDim, "COMPARE");
        ImGui::PopFont();
        ImGui::PopID();
    }

    const ImRect body(ImVec2(area.Min.x, bar.Max.y + gap), area.Max);
    const float sideW = std::floor(232.0f * s), outW = std::floor(196.0f * s);
    const ImRect side(body.Min, ImVec2(body.Min.x + sideW, body.Max.y));
    const ImRect out(ImVec2(body.Max.x - outW, body.Min.y), body.Max);
    const ImRect main(ImVec2(side.Max.x + gap, body.Min.y), ImVec2(out.Min.x - gap, body.Max.y));

    // which layer the graph and the table edit
    const bool modeLayer = a.pbLayer == 1;
    PbBand* bands = modeLayer ? pb.mode.bands : pb.bands;
    int32_t& nBands = modeLayer ? pb.mode.numBands : pb.numBands;
    const int maxBands = modeLayer ? kPbModeBands : kPbBands;
    auto bcol = [&](int i, int alpha = 255) { return bandColor(i + (modeLayer ? 6 : 0), alpha); };
    a.pbBand = std::clamp(a.pbBand, 0, std::max(0, nBands - 1));

    // ---------------------------------------------------------------- left: preset library
    {
        ImGui::PushID("presets");
        const ImRect r = Panel(dl, side, "PRESETS");
        static char filter[48] = "";
        ImGui::SetCursorScreenPos(r.Min);
        ImGui::SetNextItemWidth(r.GetWidth());
        ImGui::InputTextWithHint("##search", "Search presets", filter, sizeof(filter));
        const float listY = ImGui::GetItemRectMax().y + 6.0f * s;
        const float listH = r.Max.y - 2 * (fh + 6.0f * s) - 6.0f * s - listY;
        auto lower = [](std::string t) {
            for (char& c : t) c = (char)std::tolower((unsigned char)c);
            return t;
        };
        const std::string needle = lower(filter);
        static std::vector<int> counts;   // bands per preset, for the right column
        if (counts.size() != a.pbPresets_.size()) {
            counts.clear();
            for (const auto& pr : a.pbPresets_) {
                PlaybackParams q = defaultPlaybackParams();
                int n = -1;
                if (deserializePlayback(pr.text, q)) {
                    n = 0;
                    for (int i = 0; i < q.numBands; ++i) n += q.bands[i].on != 0;
                }
                counts.push_back(n);
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(r.Min.x, listY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, toVec4(col::well));
        ImGui::BeginChild("##pblist", ImVec2(r.GetWidth(), std::max(listH, 40.0f * s)), ImGuiChildFlags_Borders);
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        auto header = [&](const char* t) {
            ImGui::PushFont(fontTiny());
            ImGui::Dummy(ImVec2(1, 2.0f * s));
            ImGui::TextColored(toVec4(col::textFaint), "%s", t);
            ImGui::PopFont();
        };
        auto row = [&](int i, const char* idSuffix) {
            const auto& pr = a.pbPresets_[(size_t)i];
            const bool sel = pr.name == a.pbPresetName_ && pr.user == a.pbPresetUser_;
            ImGui::PushID(i);
            ImGui::PushID(idSuffix);
            if (ImGui::Selectable(pr.name.c_str(), sel)) {
                PlaybackParams q = defaultPlaybackParams();
                std::string err;
                if (deserializePlayback(pr.text, q, &err)) a.pbApply(q, pr.name, pr.user, ("Playback preset: " + pr.name).c_str());
                else a.notify("Preset " + pr.name + ": " + err);
            }
            if (!pr.description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", pr.description.c_str());
            if (counts[(size_t)i] >= 0) {
                char t[24];
                std::snprintf(t, sizeof(t), "%d band%s", counts[(size_t)i], counts[(size_t)i] == 1 ? "" : "s");
                ImGui::PushFont(fontTiny());
                const ImVec2 ts = ImGui::CalcTextSize(t);
                const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
                cdl->AddRectFilled(ImVec2(mx.x - ts.x - 10.0f * s, mn.y), mx, sel ? 0 : col::well);
                cdl->AddText(ImVec2(mx.x - ts.x - 4.0f * s, std::floor((mn.y + mx.y - ts.y) * 0.5f)), col::textFaint, t);
                ImGui::PopFont();
            }
            ImGui::PopID();
            ImGui::PopID();
        };
        header("IN USE");
        bool any = false;
        for (int i = 0; i < (int)a.pbPresets_.size(); ++i)
            if (a.pbPresets_[(size_t)i].name == a.pbPresetName_ && a.pbPresets_[(size_t)i].user == a.pbPresetUser_) row(i, "use"), any = true;
        if (!any) {
            int nb = 0;
            for (int i = 0; i < pb.numBands; ++i) nb += pb.bands[i].on != 0;
            ImGui::TextColored(toVec4(col::textDim), nb ? "Your own EQ (not saved)" : "Flat (no EQ)");
        }
        for (int pass = 0; pass < 2; ++pass) {   // yours first, then the built-in ones
            bool head = false;
            for (int i = 0; i < (int)a.pbPresets_.size(); ++i) {
                const auto& pr = a.pbPresets_[(size_t)i];
                if (pr.user != (pass == 0)) continue;
                if (!needle.empty() && lower(pr.name).find(needle) == std::string::npos) continue;
                if (!head) header(pass == 0 ? "MY PRESETS" : "BUILT IN"), head = true;
                row(i, "lib");
            }
        }
        if (a.pbPresets_.empty()) ImGui::TextColored(toVec4(col::textFaint), "No playback presets found.");
        ImGui::EndChild();
        ImGui::PopStyleColor();
        pbPresetButtons(a, r);
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- main: mode bar, graph, headroom
    const float modeH = std::floor(PanelHeaderH() + fh + 6.0f * s);
    const float rowH = fh + 5.0f * s;
    const float chipRowH = std::floor(26.0f * s);
    const float tableH = std::floor(PanelHeaderH() + chipRowH + 6.0f * s + 5 * rowH + 10.0f * s + ImGui::GetStyle().ScrollbarSize + 16.0f * s);
    const float headH = fh;
    const ImRect modeBar(main.Min, ImVec2(main.Max.x, main.Min.y + modeH));
    const ImRect tablePanel(ImVec2(main.Min.x, main.Max.y - tableH), main.Max);
    const ImRect plotPanel(ImVec2(main.Min.x, modeBar.Max.y + gap), ImVec2(main.Max.x, tablePanel.Min.y - headH - 2 * gap));
    modeBarUi(a, dl, modeBar);
    static int view = 0;
    g_pbView = view;
    pbResponsePlot(a, dl, plotPanel, "FREQUENCY RESPONSE");
    {
        ImGui::PushID("head");
        const float y = plotPanel.Max.y + gap;
        // headroom: the highest point of what you hear (preamp, trims, both layers) against 0 dB
        float peak = -200.0f;
        for (int i = 0; i < 160; ++i) {
            const double f = 20.0 * std::pow(1000.0, i / 159.0);
            for (int c = 0; c < 2; ++c) peak = std::max(peak, PlaybackChain::responseDb(pb, rate, f, c));
        }
        if (!pb.enabled) peak = 0.0f;
        const float boost = peak - pb.preampDb;
        char t[160];
        ImGui::PushFont(fontSmall());
        const float ty = std::floor(y + (headH - ImGui::GetFontSize()) * 0.5f);
        std::snprintf(t, sizeof(t), "highest boost %+.1f dB   preamp %+.1f dB", boost, pb.preampDb);
        dl->AddText(ImVec2(main.Min.x + 4.0f * s, ty), col::textDim, t);
        float x = main.Min.x + 4.0f * s + ImGui::CalcTextSize(t).x + 16.0f * s;
        const bool clip = peak > 0.05f;
        if (!pb.enabled) std::snprintf(t, sizeof(t), "EQ off");
        else if (clip) std::snprintf(t, sizeof(t), pb.clipGuard ? "%.1f dB over: the clip guard will turn loud parts down" : "%.1f dB over: loud parts can clip (lower PREAMP by that much)", peak);
        else std::snprintf(t, sizeof(t), "%.1f dB headroom, no clipping", -peak);
        dl->AddText(ImVec2(x, ty), !pb.enabled ? col::textFaint : clip ? col::warm : col::open, t);
        x += ImGui::CalcTextSize(t).x + 14.0f * s;
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::BeginDisabled(!pb.enabled || std::fabs(peak + 0.1f) < 0.05f);
        if (TextButton("Auto-set preamp", Icon::Bolt, "Set PREAMP so the highest point of the EQ sits just under 0 dB: as loud as it can be without clipping."))
            pb.preampDb = std::clamp(std::round((pb.preampDb - peak - 0.1f) * 10.0f) / 10.0f, -30.0f, 12.0f);
        ImGui::EndDisabled();
        static const char* const kViews[] = {"L + R", "Left", "Right"};
        const float vw = std::floor(190.0f * s);
        ImGui::SetCursorScreenPos(ImVec2(main.Max.x - vw, y));
        Segmented("##view", &view, kViews, 3, vw);
        Tip("Which channel's curve the graph shows (they only differ with per-channel bands or trims).");
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- band table
    {
        ImGui::PushID("table");
        char title[64];
        std::snprintf(title, sizeof(title), modeLayer ? "MODE BANDS  ·  ALL %d AT ONCE" : "BANDS  ·  ALL %d AT ONCE", (int)nBands);
        const ImRect r = Panel(dl, tablePanel, nBands ? title : modeLayer ? "MODE BANDS" : "BANDS");
        const float labelW = std::floor(66.0f * s), knobsW = std::floor(236.0f * s);
        const float y0 = r.Min.y;
        const float rowY[6] = {y0, y0 + chipRowH + 6.0f * s, y0 + chipRowH + 6.0f * s + rowH, y0 + chipRowH + 6.0f * s + 2 * rowH,
                               y0 + chipRowH + 6.0f * s + 3 * rowH + 10.0f * s, y0 + chipRowH + 6.0f * s + 4 * rowH + 10.0f * s};
        static const char* const kRows[6] = {"BAND", "TYPE", "FREQ", "GAIN", "Q", "CHANNEL"};
        ImGui::PushFont(fontTiny());
        for (int i = 0; i < 6; ++i)
            dl->AddText(ImVec2(r.Min.x + 2.0f * s, std::floor(rowY[i] + ((i ? fh : chipRowH) - ImGui::GetFontSize()) * 0.5f)), col::textDim, kRows[i]);
        ImGui::PopFont();

        const float colW = std::floor(88.0f * s), colGap = std::floor(6.0f * s);
        ImGui::SetCursorScreenPos(ImVec2(r.Min.x + labelW, r.Min.y - 4.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##cols", ImVec2(r.GetWidth() - labelW - knobsW - gap, r.Max.y - r.Min.y + 4.0f * s), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleVar();
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const float scrollX = ImGui::GetScrollX();
        const float cx0 = ImGui::GetWindowPos().x - scrollX + 4.0f * s;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f * s, ImGui::GetStyle().FramePadding.y));
        for (int i = 0; i < nBands; ++i) {
            PbBand& b = bands[i];
            const float x = cx0 + i * (colW + colGap);
            const ImU32 c = bcol(i);
            const bool sel = i == a.pbBand;
            ImGui::PushID(i);
            auto touched = [&] {
                if (ImGui::IsItemActivated()) a.pbBand = i;
            };
            if (sel) {
                cdl->AddRectFilled(ImVec2(x - 3.0f * s, rowY[0] - 3.0f * s), ImVec2(x + colW + 3.0f * s, rowY[5] + fh + 3.0f * s), withAlpha(c, 26), 4.0f * s);
                cdl->AddRect(ImVec2(x - 3.0f * s, rowY[0] - 3.0f * s), ImVec2(x + colW + 3.0f * s, rowY[5] + fh + 3.0f * s), withAlpha(c, 200), 4.0f * s);
            }
            // head: number, on/off
            const ImRect hr(ImVec2(x, rowY[0]), ImVec2(x + colW, rowY[0] + chipRowH));
            ImGui::SetCursorScreenPos(hr.Min);
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##head", hr.GetSize())) a.pbBand = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%d: %s", i + 1, bandSummary(b).c_str());
            cdl->AddRectFilled(hr.Min, hr.Max, sel ? withAlpha(c, 60) : col::field, uiRound(4.0f * s));
            cdl->AddRect(hr.Min, hr.Max, withAlpha(c, b.on ? 220 : 80), uiRound(4.0f * s));
            cdl->AddCircleFilled(ImVec2(hr.Min.x + 11.0f * s, hr.GetCenter().y), 3.5f * s, withAlpha(c, b.on ? 255 : 80), 12);
            char n[8];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            ImGui::PushFont(fontSmallBold());
            cdl->AddText(ImVec2(hr.Min.x + 21.0f * s, std::floor(hr.GetCenter().y - ImGui::GetFontSize() * 0.5f)), b.on ? col::text : col::textFaint, n);
            ImGui::PopFont();
            const float ps = std::floor(18.0f * s);
            ImGui::SetCursorScreenPos(ImVec2(hr.Max.x - ps - 4.0f * s, std::floor(hr.GetCenter().y - ps * 0.5f)));
            PowerButton("##on", &b.on, ps, c);
            touched();
            // type
            int type = std::clamp((int)b.type, 0, kTypes - 1);
            ImGui::SetCursorScreenPos(ImVec2(x, rowY[1]));
            if (ComboBegin("##type", kTypeLabels[type], colW)) {
                a.pbBand = i;
                for (int t = 0; t < kTypes; ++t)
                    if (ImGui::Selectable(kTypeLabels[t], t == type)) b.type = t;
                ImGui::EndCombo();
            }
            // numbers: drag up/down or left/right, double-click (or Ctrl+click) to type
            ImGui::PushStyleColor(ImGuiCol_Text, toVec4(b.on ? mixCol(c, col::white, 0.25f) : col::textDim));
            ImGui::SetCursorScreenPos(ImVec2(x, rowY[2]));
            ImGui::SetNextItemWidth(colW);
            ImGui::DragFloat("##f", &b.freqHz, std::max(0.5f, b.freqHz * 0.006f), 10.0f, 22000.0f, b.freqHz >= 1000.0f ? "%.0f Hz" : "%.1f Hz", ImGuiSliderFlags_AlwaysClamp);
            touched();
            ImGui::SetCursorScreenPos(ImVec2(x, rowY[3]));
            ImGui::SetNextItemWidth(colW);
            ImGui::BeginDisabled(!hasGain(b.type));
            ImGui::DragFloat("##g", &b.gainDb, 0.05f, -30.0f, 30.0f, "%+.1f dB", ImGuiSliderFlags_AlwaysClamp);
            touched();
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(ImVec2(x, rowY[4]));
            ImGui::SetNextItemWidth(colW);
            if (isShelf(b.type) && b.slopeDb > 0.0f) ImGui::DragFloat("##sl", &b.slopeDb, 0.05f, 0.1f, 24.0f, "%.1f dB/oct", ImGuiSliderFlags_AlwaysClamp);
            else ImGui::DragFloat("##q", &b.q, std::max(0.005f, b.q * 0.008f), 0.1f, 30.0f, "Q %.2f", ImGuiSliderFlags_AlwaysClamp);
            touched();
            ImGui::PopStyleColor();
            // gain as a bar from the centre
            {
                const ImRect gb(ImVec2(x, rowY[3] + fh + 3.0f * s), ImVec2(x + colW, rowY[3] + fh + 9.0f * s));
                cdl->AddRectFilled(gb.Min, gb.Max, col::well, 2.0f * s);
                const float mid = std::floor(gb.GetCenter().x);
                const float g = hasGain(b.type) && b.on ? std::clamp(b.gainDb / 12.0f, -1.0f, 1.0f) : 0.0f;
                if (std::fabs(g) > 0.01f) cdl->AddRectFilled(ImVec2(std::min(mid, mid + g * colW * 0.5f), gb.Min.y), ImVec2(std::max(mid, mid + g * colW * 0.5f), gb.Max.y), c, 1.0f * s);
                cdl->AddLine(ImVec2(mid, gb.Min.y - 1.0f), ImVec2(mid, gb.Max.y + 1.0f), col::textFaint);
            }
            // channel
            static const char* const kCh[] = {"All", "L", "R"};
            int ch = b.channelMask == 0 ? 0 : b.channelMask == 1 ? 1 : b.channelMask == 2 ? 2 : -1;
            ImGui::SetCursorScreenPos(ImVec2(x, rowY[5]));
            ImGui::PushFont(fontSmall());
            if (Segmented("##ch", &ch, kCh, 3, colW)) {
                b.channelMask = ch <= 0 ? 0 : 1 << (ch - 1);
                a.pbBand = i;
            }
            ImGui::PopFont();
            if (ch < 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("This band is on: %s", channelLabel(b.channelMask).c_str());
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        {
            const float x = cx0 + nBands * (colW + colGap);
            if (nBands < maxBands) {
                ImGui::SetCursorScreenPos(ImVec2(x, rowY[0]));
                IconButtonStyle add;
                add.size = chipRowH;
                if (IconButton("##add", Icon::Plus, "Add a band (or double-click the graph where you want it).", add)) {
                    PbBand nb;
                    nb.on = 1;
                    nb.q = 1.0f;
                    bands[nBands] = nb;
                    a.pbBand = nBands++;
                    if (modeLayer) pb.mode.enabled = 1;
                }
            }
            if (nBands == 0) {
                ImGui::SetCursorScreenPos(ImVec2(x + chipRowH + 12.0f * s, rowY[0] + 4.0f * s));
                ImGui::TextColored(toVec4(col::textDim), "No bands yet. Load a preset, import from Peace / Equalizer APO, or double-click the graph.");
            }
            ImGui::SetCursorScreenPos(ImVec2(x + chipRowH + 8.0f * s, rowY[5]));   // the scroll extent
            ImGui::Dummy(ImVec2(1, 1));
        }
        ImGui::EndChild();

        // knobs that follow the selected column
        const ImRect kr(ImVec2(r.Max.x - knobsW, r.Min.y), r.Max);
        dl->AddLine(ImVec2(kr.Min.x - gap * 0.5f, kr.Min.y), ImVec2(kr.Min.x - gap * 0.5f, kr.Max.y), col::borderDark);
        if (nBands > 0) {
            PbBand& b = bands[a.pbBand];
            const ImU32 bc = bcol(a.pbBand);
            char t[64];
            std::snprintf(t, sizeof(t), "%s %d  ·  %s", modeLayer ? "MODE BAND" : "BAND", a.pbBand + 1, kTypeLabels[std::clamp((int)b.type, 0, kTypes - 1)]);
            ImGui::PushFont(fontSmallBold());
            dl->AddText(ImVec2(kr.Min.x + 4.0f * s, kr.Min.y + 4.0f * s), bc, t);
            ImGui::PopFont();
            ImGui::SetCursorScreenPos(ImVec2(kr.Max.x - chipRowH, kr.Min.y));
            IconButtonStyle del;
            del.framed = false;
            del.size = chipRowH;
            if (IconButton("##del", Icon::Minus, "Delete this band", del)) {
                for (int i = a.pbBand; i + 1 < nBands; ++i) bands[i] = bands[i + 1];
                bands[--nBands] = PbBand{};
                a.pbBand = std::max(0, a.pbBand - 1);
            } else {
                setAccent(bc);
                KnobStyle k;
                k.color = bc;
                k.width = (knobsW / s - 12.0f) / 3.0f;
                const ImVec2 kz = KnobSize(k);
                float kx = kr.Min.x + 2.0f * s;
                const float ky = kr.Min.y + chipRowH + 8.0f * s;
                auto knobAt = [&](auto&& fn) {
                    ImGui::SetCursorScreenPos(ImVec2(kx, ky));
                    fn();
                    kx += kz.x + 4.0f * s;
                };
                k.tip = "Center (or corner) frequency.";
                knobAt([&] { Knob("##f", "FREQ", &b.freqHz, 10.0f, 22000.0f, 1000.0f, Unit::Hz, Scale::Log, k); });
                k.tip = "Boost (+) or cut (-) at this frequency.";
                ImGui::BeginDisabled(!hasGain(b.type));
                knobAt([&] { Knob("##g", "GAIN", &b.gainDb, -30.0f, 30.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
                ImGui::EndDisabled();
                if (isShelf(b.type) && b.slopeDb > 0.0f) {
                    k.tip = "Shelf slope in dB per octave.";
                    knobAt([&] { Knob("##sl", "SLOPE", &b.slopeDb, 0.1f, 24.0f, 12.0f, Unit::Db, Scale::Log, k); });
                } else {
                    k.tip = "Width: low Q = broad, high Q = narrow.";
                    knobAt([&] { Knob("##q", "Q", &b.q, 0.1f, 30.0f, 0.7071f, Unit::Q, Scale::Log, k); });
                }
                if (isShelf(b.type) && ky + kz.y + fh + 4.0f * s <= kr.Max.y) {
                    ImGui::SetCursorScreenPos(ImVec2(kr.Min.x + 4.0f * s, ky + kz.y + 4.0f * s));
                    int mode = b.slopeDb > 0.0f ? 1 : 0;
                    static const char* const ml[] = {"Q", "Slope"};
                    if (Segmented("##shape", &mode, ml, 2, 120.0f * s)) {
                        if (mode == 1 && b.slopeDb <= 0.0f) b.slopeDb = 12.0f;
                        if (mode == 0) b.slopeDb = 0.0f;
                    }
                    Tip("Shelf shape: by Q (resonance), or by slope in dB per octave like Equalizer APO's 'LSC 12 dB'.");
                }
                setAccent(ac);
            }
        }
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- right: output column
    {
        ImGui::PushID("out");
        const ImRect r = Panel(dl, out, modeLayer ? "OUTPUT  ·  MODE" : "OUTPUT");
        KnobStyle k;
        if (modeLayer) k.diameter = 34.0f;
        k.width = (r.GetWidth() / s - 6.0f) * 0.5f;
        const ImVec2 kz = KnobSize(k);
        const int knobRows = modeLayer ? 5 : 2;
        const float togglesH = modeLayer ? 0.0f : 3 * (fh + 5.0f * s) + 4.0f * s;
        const float knobsH = knobRows * (kz.y + 6.0f * s);
        ImGui::PushFont(fontTiny());
        const float guardH = ImGui::GetFontSize() + 8.0f * s;
        ImGui::PopFont();
        const float meterH = std::clamp(r.GetHeight() - knobsH - togglesH - guardH - 8.0f * s, 90.0f * s, 300.0f * s);
        // L / R meters
        const float mw = std::floor(40.0f * s);
        const float mx0 = std::floor(r.GetCenter().x - mw - 5.0f * s);
        for (int c = 0; c < 2; ++c) {
            const float db = st ? st->peakOutDb[c].load() : -120.0f;
            ImGui::SetCursorScreenPos(ImVec2(mx0 + c * (mw + 10.0f * s), r.Min.y));
            VMeter(c ? "R" : "L", db, db, ImVec2(mw, meterH));
        }
        {
            const float g = st ? st->guardDb.load() : 0.0f;
            char t[48];
            if (!pb.clipGuard) std::snprintf(t, sizeof(t), "clip guard off");
            else if (g < -0.05f) std::snprintf(t, sizeof(t), "clip guard %.1f dB", g);
            else std::snprintf(t, sizeof(t), "clip guard idle  ·  0.0 dB");
            ImGui::PushFont(fontTiny());
            const float tw = ImGui::CalcTextSize(t).x;
            dl->AddText(ImVec2(std::floor(r.GetCenter().x - tw * 0.5f), r.Min.y + meterH + 4.0f * s), g < -0.05f && pb.clipGuard ? col::warm : col::textFaint, t);
            ImGui::PopFont();
        }
        float ky = r.Min.y + meterH + guardH + 4.0f * s;
        int idx = 0;
        bool ch = false;
        auto knobAt = [&](auto&& fn) {
            ImGui::SetCursorScreenPos(ImVec2(r.Min.x + (idx % 2) * (kz.x + 6.0f * s), ky + (idx / 2) * (kz.y + 6.0f * s)));
            ch |= fn();
            ++idx;
        };
        if (modeLayer) {
            EnhanceParams& e = pb.mode.enhance;
            k.tip = "Gain of the mode layer, added to the preamp while the mode is on (lower it when the mode boosts).";
            knobAt([&] { return Knob("##mgain", "GAIN", &pb.mode.gainDb, -18.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            ch = false;
            const EnhanceParams old = e;
            k.tip = "Virtual speakers: sound comes from in front of you instead of inside your head (a head model, no added latency).";
            knobAt([&] { return Knob("##spk", "SPEAKERS", &e.spkAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Where the virtual speakers stand: narrow (20 deg) to wide (60 deg).";
            knobAt([&] { return Knob("##ang", "ANGLE", &e.spkAngleDeg, 20.0f, 60.0f, 30.0f, Unit::Degrees, Scale::Linear, k); });
            k.tip = "Room reflections around the virtual speakers: more space and depth.";
            knobAt([&] { return Knob("##room", "ROOM", &e.spkRoom, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Footsteps and detail: lifts quiet cues in the focus range, more the quieter they are (up to +9 dB).";
            knobAt([&] { return Knob("##det", "DETAIL", &e.detailAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Center of the detail lift: 1.5 kHz (body of steps) to 5 kHz (crisp cues).";
            knobAt([&] { return Knob("##foc", "FOCUS", &e.detailFocusHz, 1500.0f, 5000.0f, 3000.0f, Unit::Hz, Scale::Log, k); });
            k.tip = "The low thump of footsteps (around 150 Hz), lifted when quiet.";
            knobAt([&] { return Knob("##thump", "THUMP", &e.detailThump, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Blast taming: explosions and gunfire are turned down instantly so they don't drown out the next cue.";
            knobAt([&] { return Knob("##blast", "BLAST", &e.blastTaming, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Leveler (like Windows' Loudness Equalization): quiet parts up, loud parts down. Great at night.";
            knobAt([&] { return Knob("##lev", "LEVELER", &e.levelAmount, 0.0f, 1.0f, 0.0f, Unit::Percent, Scale::Linear, k); });
            k.tip = "Stereo width: 0% mono, 100% unchanged, 200% extra wide.";
            knobAt([&] { return Knob("##width", "WIDTH", &e.width, 0.0f, 2.0f, 1.0f, Unit::Percent, Scale::Linear, k); });
            if (ch && std::memcmp(&old, &e, sizeof(e)) != 0) {
                e.enabled = 1;          // touching a knob turns the enhancements on
                pb.mode.enabled = 1;    // ... and the mode
            }
        } else {
            k.tip = "Gain before the EQ. Lower it when bands boost, so loud parts don't clip.";
            knobAt([&] { return Knob("##pre", "PREAMP", &pb.preampDb, -30.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            k.tip = "Left/right balance.";
            knobAt([&] { return Knob("##bal", "BALANCE", &pb.balance, -1.0f, 1.0f, 0.0f, Unit::Bipolar, Scale::Linear, k); });
            k.tip = "Extra gain on the left channel only (matches a quieter earbud).";
            knobAt([&] { return Knob("##lt", "L TRIM", &pb.channelGainDb[0], -12.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            k.tip = "Extra gain on the right channel only.";
            knobAt([&] { return Knob("##rt", "R TRIM", &pb.channelGainDb[1], -12.0f, 12.0f, 0.0f, Unit::DbSigned, Scale::Linear, k); });
            float ty = ky + knobsH + 4.0f * s;
            auto toggleAt = [&](const char* label, int32_t* v, const char* tip) {
                if (ty + fh > r.Max.y + 1.0f) return;
                ImGui::SetCursorScreenPos(ImVec2(r.Min.x, ty));
                Toggle(label, v, tip, r.GetWidth());
                ty += fh + 5.0f * s;
            };
            toggleAt("Clip guard", &pb.clipGuard, "Off (default, like Equalizer APO / Peace): nothing changes your level; peaks above 0 dB can clip.\n"
                 "On: turns the whole mix down for a moment whenever a peak would clip. Safe, but on loud, bass-heavy "
                 "music it makes everything quieter and the bass pump. Lowering PREAMP is the cleaner fix.");
            toggleAt("Swap L/R", &pb.swapLR, "Swap the left and right channels (like Peace's Copy: L=R R=L).");
            toggleAt("Mono", &pb.mono, "Both ears get (L+R)/2.");
        }
        ImGui::PopID();
    }
}

} // namespace gib::ui
