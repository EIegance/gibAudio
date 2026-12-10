#include "ui/App.h"
#include "engine/ParamsIO.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <windows.h>
#include <shlobj.h>
#include <imgui_internal.h>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace gib::ui {

namespace {

std::wstring settingsPath() {
    PWSTR base = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) {
        p = std::wstring(base) + L"\\GibAudio";
        CreateDirectoryW(p.c_str(), nullptr);
        p += L"\\settings.ini";
    }
    CoTaskMemFree(base);
    return p;
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

bool looksVirtual(const std::string& name) {
    for (const char* k : {"VAIO", "Voicemeeter", "VoiceMeeter", "CABLE", "Virtual"})
        if (name.find(k) != std::string::npos) return true;
    return false;
}

void meterBallistics(float newDb, float dt, float& db, float& hold, float& holdT) {
    db = newDb > db ? newDb : std::max(newDb, db - 30.0f * dt);
    holdT += dt;
    if (newDb >= hold || holdT > 1.5f) {
        hold = std::max(newDb, hold - (holdT > 1.5f ? 20.0f * dt : 0.0f));
        if (newDb >= hold) holdT = 0.0f;
    }
}

} // namespace

// ------------------------------------------------------------------ lifecycle

void App::init(const Options& o) {
    opt_ = o;
    module = o.module;
    sharedOwned_ = std::make_unique<SharedState>();
    shared_ = sharedOwned_.get();
    p = defaultVoiceParams();
    useDemo_ = o.demo;
    refreshDevices();
    if (o.persist) load();
    if (!o.overrides.empty()) deserializeParams(o.overrides, p);
    if (o.demo) useDemo_ = true;
    shared_->params.write(p);
    engine_ = std::make_unique<WasapiEngine>(shared_);
    restartEngine();
}

void App::shutdown() {
    if (engine_) engine_->stop();
    if (opt_.persist) save();
}

void App::refreshDevices() {
    inputs_ = listAudioDevices(true);
    outputs_ = listAudioDevices(false);
}

void App::restartEngine() {
    engine_->start(inId_, outId_, useDemo_ ? &demoSrc_ : nullptr);
}

void App::commit() {
    shared_->params.write(p);
    dirty_ = true;
    dirtyAt_ = time_;
}

float App::sampleRate() const {
    const uint32_t fs = shared_->tel.sampleRate.load(std::memory_order_relaxed);
    return fs ? (float)fs : 48000.0f;
}

void App::load() {
    const std::wstring path = settingsPath();
    std::ifstream f(path);
    if (!f) return;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    deserializeParams(text, p);
    const auto kv = parseKeyValues(text);
    if (auto it = kv.find("device.input"); it != kv.end()) inId_ = wide(it->second);
    if (auto it = kv.find("device.output"); it != kv.end()) outId_ = wide(it->second);
    if (auto it = kv.find("device.demo"); it != kv.end()) useDemo_ = it->second == "1";
    if (auto it = kv.find("ui.module"); it != kv.end()) module = std::clamp(std::atoi(it->second.c_str()), 0, kNumModules - 1);
}

void App::save() {
    const std::wstring path = settingsPath();
    if (path.empty()) return;
    std::ofstream f(path, std::ios::trunc);
    f << "# GibAudio settings\n[devices]\n";
    f << "device.input = " << utf8(inId_) << "\n";
    f << "device.output = " << utf8(outId_) << "\n";
    f << "device.demo = " << (useDemo_ ? 1 : 0) << "\n";
    f << "[ui]\nui.module = " << module << "\n";
    f << "[voice]\n" << serializeParams(p);
    dirty_ = false;
}

// ------------------------------------------------------------------ telemetry

void App::pullTelemetry(float dt) {
    status = engine_->status();
    SharedState& s = *shared_;

    // History entries since last frame.
    float inMax = -120.0f, outMax = -120.0f;
    uint32_t n;
    while ((n = s.history.since(histFrom_, pullBuf_.data(), (uint32_t)pullBuf_.size())) > 0) {
        for (uint32_t i = 0; i < n; ++i) {
            hist_[histHead_] = pullBuf_[i];
            histHead_ = (histHead_ + 1) % kHist;
            histCount_ = std::min(histCount_ + 1, kHist);
            inMax = std::max(inMax, pullBuf_[i].inDb);
            outMax = std::max(outMax, pullBuf_[i].outDb);
        }
    }
    meterBallistics(inMax, dt, inDb, inHold, inHoldT_);
    meterBallistics(outMax, dt, outDb, outHold, outHoldT_);
    for (int c = 0; c < 2; ++c) {
        const float pk = s.tel.rawPeak[c].exchange(0.0f, std::memory_order_relaxed);
        const float db = 20.0f * std::log10(std::max(pk, 1e-6f));
        meterBallistics(db, dt, rawDb[c], rawHold[c], rawHoldT_[c]);
        rawEnergy[c] += (pk - rawEnergy[c]) * std::min(1.0f, dt * 0.5f);
    }

    // Spectra (only the visible views use them, but they're cheap).
    if (module == kModEq || module == kModColor) {
        const float fs = sampleRate();
        s.preScope.latest(scopeBuf_.data(), Spectrum::N);
        preSpec.update(scopeBuf_.data(), fs, dt);
        s.postScope.latest(scopeBuf_.data(), Spectrum::N);
        postSpec.update(scopeBuf_.data(), fs, dt);
    }
}

// ------------------------------------------------------------------ frame

void App::frame(float dt) {
    time_ += dt;
    pullTelemetry(dt);
    if (dirty_ && opt_.persist && time_ - dirtyAt_ > 2.0) save();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    const float s = ImGui::GetFontSize() / 15.0f;

    topBar();
    ImGui::Spacing();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float meterW = 64.0f * s;
    ImGui::BeginChild("##inmeter", ImVec2(meterW, avail.y), ImGuiChildFlags_Borders);
    VMeter("IN", inDb, inHold, ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y),
           p.gate.enabled ? p.gate.thresholdDb : -999.0f);
    ImGui::EndChild();
    ImGui::SameLine();

    const float centerW = avail.x - 2 * meterW - 2 * ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginChild("##center", ImVec2(centerW, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse);
    chainStrip();
    ImGui::Spacing();
    ImGui::BeginChild("##module", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse);
    switch (module) {
    case kModInput: inputView(*this); break;
    case kModDenoise: denoiseView(*this); break;
    case kModGate: gateView(*this); break;
    case kModEq: eqView(*this); break;
    case kModComp: compView(*this); break;
    case kModColor: colorView(*this); break;
    case kModOutput: outputView(*this); break;
    default: break;
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##outmeter", ImVec2(meterW, avail.y), ImGuiChildFlags_Borders);
    VMeter("OUT", outDb, outHold, ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y));
    ImGui::EndChild();
    ImGui::End();
}

void App::topBar() {
    const float s = ImGui::GetFontSize() / 15.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Wordmark
    ImGui::PushFont(fontTitle());
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    dl->AddCircleFilled(ImVec2(p0.x + 8 * s, p0.y + ImGui::GetFontSize() * 0.55f), 6 * s, col::accent);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 20 * s, p0.y));
    ImGui::TextColored(toVec4(col::accent), "gib");
    ImGui::SameLine(0, 0);
    ImGui::TextUnformatted("Audio");
    ImGui::PopFont();

    auto combo = [&](const char* id, const char* caption, bool capture) {
        ImGui::SameLine(0, 22 * s);
        ImGui::AlignTextToFramePadding();
        Caption(caption);
        ImGui::SameLine();
        const auto& list = capture ? inputs_ : outputs_;
        std::wstring& cur = capture ? inId_ : outId_;
        std::string preview = capture ? "Default communications mic" : "None (visualize only)";
        if (capture && useDemo_) preview = "Demo signal (synthetic voice)";
        else
            for (const auto& d : list)
                if (d.id == cur) preview = d.name;
        ImGui::SetNextItemWidth(250 * s);
        if (ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) refreshDevices();
            bool changed = false;
            if (capture) {
                if (ImGui::Selectable("Default communications mic", !useDemo_ && cur.empty())) { cur.clear(); useDemo_ = false; changed = true; }
            } else if (ImGui::Selectable("None (visualize only)", cur.empty())) {
                cur.clear();
                changed = true;
            }
            for (const auto& d : list) {
                std::string label = d.name;
                if (!capture && looksVirtual(d.name)) label += "   [virtual input: apps can use it as a mic]";
                if (ImGui::Selectable(label.c_str(), !useDemo_ && d.id == cur)) {
                    cur = d.id;
                    if (capture) useDemo_ = false;
                    changed = true;
                }
            }
            if (capture) {
                ImGui::Separator();
                if (ImGui::Selectable("Demo signal (synthetic voice)", useDemo_)) { useDemo_ = true; changed = true; }
            }
            ImGui::EndCombo();
            if (changed) {
                restartEngine();
                dirty_ = true;
                dirtyAt_ = time_;
            }
        }
    };
    combo("##in", "INPUT", true);
    combo("##out", "SEND TO", false);

    // Status
    ImGui::SameLine(0, 22 * s);
    ImGui::AlignTextToFramePadding();
    const ImVec2 sp = ImGui::GetCursorScreenPos();
    const bool ok = status.running && status.error.empty();
    dl->AddCircleFilled(ImVec2(sp.x + 5 * s, sp.y + ImGui::GetFrameHeight() * 0.5f), 4.5f * s,
                        ok ? col::open : (status.error.empty() ? col::textDim : col::closed));
    ImGui::SetCursorScreenPos(ImVec2(sp.x + 15 * s, sp.y));
    char buf[160];
    if (ok)
        std::snprintf(buf, sizeof(buf), "%.0f kHz  ·  ~%.0f ms", status.sampleRate / 1000.0, status.estLatencyMs);
    else
        std::snprintf(buf, sizeof(buf), "%s", status.error.empty() ? "starting..." : "error");
    ImGui::TextUnformatted(buf);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::Text("Input:  %s (%u ch)", status.captureName.c_str(), status.inChannels);
        ImGui::Text("Output: %s (%u ch)", status.renderName.c_str(), status.outChannels);
        ImGui::Text("Capture period %.2f ms%s", status.capturePeriodMs, status.lowLatencyCapture ? " (low-latency mode)" : "");
        if (status.renderPeriodMs > 0) ImGui::Text("Render period %.2f ms", status.renderPeriodMs);
        ImGui::Text("Estimated end-to-end latency %.1f ms (DSP adds %.2f ms)", status.estLatencyMs,
                    shared_->tel.latencyMs.load());
        ImGui::Text("Underruns %llu   Drift corrections %llu   Glitches %llu", (unsigned long long)status.underruns,
                    (unsigned long long)status.overruns, (unsigned long long)status.glitches);
        if (!status.error.empty()) ImGui::TextColored(toVec4(col::closed), "%s", status.error.c_str());
        ImGui::EndTooltip();
    }

    // Right side: CPU + bypass
    const float total = shared_->tel.totalLoad.load(std::memory_order_relaxed) * 100.0f;
    std::snprintf(buf, sizeof(buf), "DSP %.2f%% CPU", total);
    const float bypassW = ImGui::CalcTextSize("BYPASS").x + 2 * ImGui::GetStyle().FramePadding.x;
    const float right = ImGui::GetWindowContentRegionMax().x + ImGui::GetWindowPos().x;
    const float cpuW = ImGui::CalcTextSize(buf).x;
    ImGui::SameLine();
    ImGui::SetCursorScreenPos(ImVec2(right - bypassW - cpuW - 18 * s, ImGui::GetCursorScreenPos().y));
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(toVec4(col::textDim), "%s", buf);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Measured DSP time as a share of one CPU core.\nWhen the gate is closed, everything after it sleeps.");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, p.bypassAll ? toVec4(IM_COL32(235, 75, 85, 110)) : toVec4(col::panel2));
    if (ImGui::Button("BYPASS")) {
        p.bypassAll = !p.bypassAll;
        commit();
    }
    ImGui::PopStyleColor();

    if (!status.error.empty()) {
        ImGui::TextColored(toVec4(col::closed), "Audio error: %s", status.error.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Retry")) {
            refreshDevices();
            restartEngine();
        }
    }
}

void App::chainStrip() {
    const float s = ImGui::GetFontSize() / 15.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float arrowW = 14 * s;
    const float w = (ImGui::GetContentRegionAvail().x - arrowW * ((float)kNumModules - 1)) / (float)kNumModules;
    const float h = 50 * s;
    static const char* names[kNumModules] = {"INPUT", "DENOISE", "GATE", "EQ", "COMPRESSOR", "COLOR", "OUTPUT"};
    int32_t* power[kNumModules] = {nullptr, &p.denoise.enabled, &p.gate.enabled, &p.eq.enabled, &p.comp.enabled, &p.sat.enabled, nullptr};
    const bool idle = shared_->tel.idle.load(std::memory_order_relaxed) != 0;
    const HistoryEntry last = histCount() ? histAt(histCount() - 1) : HistoryEntry{};

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    for (int m = 0; m < kNumModules; ++m) {
        const ImVec2 pos(origin.x + m * (w + arrowW), origin.y);
        if (m) {
            const float cy = pos.y + h * 0.5f, cx = pos.x - arrowW * 0.5f;
            dl->AddTriangleFilled(ImVec2(cx - 3 * s, cy - 5 * s), ImVec2(cx - 3 * s, cy + 5 * s), ImVec2(cx + 4 * s, cy),
                                  col::border);
        }
        ImGui::SetCursorScreenPos(pos);
        ImGui::PushID(m);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##card", ImVec2(w, h))) module = m;
        const bool hov = ImGui::IsItemHovered();
        const bool sel = module == m;
        const bool on = !power[m] || *power[m];
        const bool sleeping = idle && m >= kModEq && m <= kModColor && on;

        dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), sel ? col::panel2 : (hov ? IM_COL32(26, 30, 37, 255) : col::panel), 6 * s);
        dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), sel ? col::accent : col::border, 6 * s, 0, sel ? 1.5f * s : 1.0f);
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(pos.x + 10 * s, pos.y + 7 * s), on ? col::text : col::textDim, names[m]);
        ImGui::PopFont();

        // Status line
        char info[64] = "";
        ImU32 infoCol = col::textDim;
        switch (m) {
        case kModInput: std::snprintf(info, sizeof(info), "%s", p.input.channelMode == 0 ? "Mono L" : p.input.channelMode == 1 ? "Mono R" : "L+R"); break;
        case kModGate:
            if (on) {
                const bool open = last.flags & 1;
                std::snprintf(info, sizeof(info), "%s", open ? "OPEN" : "CLOSED");
                infoCol = open ? col::open : col::closed;
            }
            break;
        case kModEq: {
            int nb = 0;
            for (auto& b : p.eq.bands) nb += b.enabled;
            std::snprintf(info, sizeof(info), "%d band%s", nb, nb == 1 ? "" : "s");
            break;
        }
        case kModComp:
            if (on) {
                std::snprintf(info, sizeof(info), "GR %.1f dB", last.compGrDb);
                if (last.compGrDb < -0.5f) infoCol = col::warm;
            }
            break;
        case kModColor:
            std::snprintf(info, sizeof(info), "%d band%s · %s", p.sat.numBands, p.sat.numBands == 1 ? "" : "s",
                          p.sat.oversampling == 0 ? "1x" : p.sat.oversampling == 1 ? "2x" : "4x");
            break;
        case kModOutput: std::snprintf(info, sizeof(info), "%+.1f dB", p.output.gainDb); break;
        }
        if (sleeping) {
            std::snprintf(info, sizeof(info), "sleeping");
            infoCol = col::textDim;
        }
        if (!on) std::snprintf(info, sizeof(info), "bypassed");
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(pos.x + 10 * s, pos.y + 28 * s), infoCol, info);
        char cpu[16];
        std::snprintf(cpu, sizeof(cpu), "%.2f%%", shared_->tel.moduleLoad[m].load(std::memory_order_relaxed) * 100.0f);
        const ImVec2 cs = ImGui::CalcTextSize(cpu);
        dl->AddText(ImVec2(pos.x + w - cs.x - 8 * s, pos.y + h - cs.y - 5 * s), IM_COL32(130, 140, 155, 150), cpu);
        ImGui::PopFont();

        if (power[m]) {
            ImGui::SetCursorScreenPos(ImVec2(pos.x + w - 26 * s, pos.y + 6 * s));
            if (PowerButton("pwr", power[m], 18 * s)) commit();
        }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2((float)kNumModules * w + ((float)kNumModules - 1) * arrowW, h));
}

} // namespace gib::ui
