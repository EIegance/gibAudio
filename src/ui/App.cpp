#include "gib_version.h"
#include "ui/Textures.h"
#include "engine/FixCase.h"
#include "ui/App.h"
#include "ui/Layouts.h"
#include "engine/ParamsIO.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace gib::ui {

namespace {

std::wstring settingsPath() {
    PWSTR base = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) {
        p = std::wstring(base) + L"\\gibAudio";
        static const bool fixed = fixNameCase(p);   // a "GibAudio" folder from before the rename
        (void)fixed;
        CreateDirectoryW(p.c_str(), nullptr);
        p += L"\\settings.ini";
    }
    CoTaskMemFree(base);
    return p;
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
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

float S() { return ImGui::GetFontSize() / 15.0f; }

// ---- what the modules are, in words
struct ModuleInfo {
    const char* name;       // chain strip
    const char* title;      // module header
    const char* summary;    // one line
    const char* help;       // "?" tooltip
};
const ModuleInfo kModules[kNumModules] = {
    {"INPUT", "INPUT", "Pick the channel your mic is on and trim its level.",
     "1. Talk and watch the two channel meters: most USB interfaces put the mic on the left channel only.\n"
     "2. Choose that channel (or click \"Use that\" when gibAudio suggests one).\n"
     "3. Set GAIN so loud speech peaks around -12 dB on the IN meter.\n\n"
     "Invert polarity flips the waveform; leave it off unless you mix this mic with another one."},
    {"DENOISE", "DENOISE", "Learns your room's steady noise, then removes it - also underneath your voice and in the tails of words, which a gate can't do.",
     "1. Stay quiet and click LEARN NOISE: 4 seconds of room noise (fans, hiss, hum) are measured.\n"
     "2. REDUCTION sets how far the noise is turned down.\n"
     "3. Noise still audible behind your voice? Raise SENSITIVITY. Voice sounds thin or watery? Lower it.\n"
     "4. RELEASE sets how quickly noise is pulled down again as a word fades.\n\n"
     "Adds ~11 ms delay (QUALITY) or ~5 ms (FAST). Works on steady noise; keyboard clicks are a job for the Gate."},
    {"GATE", "NOISE GATE", "Mutes the mic between phrases. Opens above OPEN, closes below CLOSE after the hold time.",
     "1. Stay quiet, click \"Set from noise floor\" (or drag the OPEN line just above the background noise).\n"
     "2. Talk: the gate should open instantly and stay open between words. If word endings get cut, raise HOLD or RELEASE.\n"
     "3. RANGE is how much the closed gate turns the mic down (-70 dB = silent, -20 dB = just quieter).\n\n"
     "Sidechain HPF makes the gate ignore rumble and desk thumps when deciding to open."},
    {"AI DENOISE", "AI DENOISE", "A neural network removes noise that changes - keyboards, fans, traffic, a TV. Runs only while the gate is open.",
     "1. Switch it on: no learning needed.\n"
     "2. STRENGTH: 100 % removes as much as it can; lower it if your voice starts to sound processed.\n\n"
     "It sits after the gate: between phrases the gate already mutes the room, so the network rests and costs almost no CPU. "
     "Adds a fixed ~30 ms delay while on. Works with or instead of Denoise (Denoise: steady noise, lower delay)."},
    {"EQ", "EQUALIZER", "Shapes the tone. Drag the numbered nodes; the bright curve is the total response.",
     "Drag a node: frequency and gain. Mouse wheel over a node: Q (width). Shift = fine.\n"
     "Double-click empty space: add a band. Double-click a node: turn it on/off. Right-click a node: type and slope.\n\n"
     "Typical voice moves: low cut at 80 Hz, a small dip around 300 Hz against boxiness, a gentle lift at 3-5 kHz for clarity."},
    {"COMPRESSOR", "COMPRESSOR", "Evens out your level: turns loud parts down and (with the Leveler) lifts quiet speech.",
     "Compressor: levels above THRESHOLD are reduced by RATIO. Drag the white point on the gain map.\n"
     "Leveler: speech between FLOOR and TARGET is lifted towards TARGET, by at most MAX BOOST. "
     "Anything below FLOOR is treated as background noise and never boosted. Drag the two handles on the gain map.\n\n"
     "The history shows your level and, in the strip below it, the gain being applied: orange = reduction, blue = boost."},
    {"DRIVE", "DRIVE", "Multiband distortion and saturation: from a little warmth to radio, fuzz and robot voices, per frequency band.",
     "Click the style button to choose from 27 styles in 7 families; the arrows step through them. DRIVE sets how much.\n"
     "TONE tilts the result darker or brighter, BIAS adds even harmonics, DYNAMICS lets your level change the drive, "
     "FEEDBACK adds a tuned ring, BAND MIX blends with the clean band.\n"
     "Split into up to 6 bands (drag the crossover lines, click a band to edit it) to treat lows, mids and highs differently.\n"
     "MODULATION: give a band an LFO or ENV amount and its drive, tone, mix or level moves by itself or with your voice.\n\n"
     "CPU is shown per band and in total. Oversampling removes harshness at high drive and costs CPU and a little latency. "
     "Drive sleeps while the gate is closed."},
    {"OUTPUT", "OUTPUT", "Final level and safety clipper, then on to the device chosen in SEND TO.",
     "Set GAIN so the OUT meter peaks around -6 dB. Soft clip catches anything that would exceed 0 dB.\n\n"
     "To use the processed mic in other apps, set SEND TO (bottom bar) to a virtual cable such as VB-Cable or Voicemeeter, "
     "then pick that cable's output as the microphone in the app."},
};

// "gate.threshold" -> "Gate threshold", "eq.band3.gain" -> "EQ band3 gain"
std::string prettyKey(const std::string& key) {
    static const char* const from[] = {"input.", "denoise.", "gate.", "eq.", "comp.up.", "comp.", "color.", "output."};
    static const char* const to[] = {"Input ", "Denoise ", "Gate ", "EQ ", "Leveler ", "Compressor ", "Drive ", "Output "};
    std::string out = key;
    for (size_t i = 0; i < sizeof(from) / sizeof(from[0]); ++i)
        if (key.compare(0, std::strlen(from[i]), from[i]) == 0) {
            out = std::string(to[i]) + key.substr(std::strlen(from[i]));
            break;
        }
    for (char& ch : out)
        if (ch == '.') ch = ' ';
    if (out == "bypass") out = "Bypass all";
    return out;
}

// Human label for an automatically detected edit ("Gate threshold", "EQ: 3 parameters").
std::string describeChange(const EditState& a, const EditState& b) {
    std::istringstream sa(serializeParams(a.p)), sb(serializeParams(b.p));
    std::string la, lb, first, module;
    int n = 0;
    bool sameModule = true;
    while (std::getline(sa, la) && std::getline(sb, lb)) {
        if (la == lb) continue;
        const std::string key = la.substr(0, la.find(' '));
        const std::string mod = key.substr(0, key.find('.'));
        if (n == 0) first = key, module = mod;
        else if (mod != module) sameModule = false;
        ++n;
    }
    if (n == 0 && std::memcmp(&a.pb, &b.pb, sizeof(a.pb)) != 0) {
        std::istringstream pa(serializePlayback(a.pb)), pbs(serializePlayback(b.pb));
        std::string ka, kb, key;
        int m = 0;
        while (std::getline(pa, ka) && std::getline(pbs, kb))
            if (ka != kb) {
                if (m++ == 0) key = ka.substr(0, ka.find(' '));
            }
        if (m != 1) return "Playback EQ: " + std::to_string(std::max(m, 1)) + " changes";
        if (key.rfind("pb.band", 0) == 0) return "Playback band " + key.substr(7);
        if (key.rfind("pbm.band", 0) == 0) return "Mode band " + key.substr(8);
        if (key.rfind("pbm.", 0) == 0) return "Playback mode";
        return "Playback " + key.substr(3);
    }
    if (n == 0) return "Preset selection";
    if (n == 1) return prettyKey(first);
    char buf[72];
    if (sameModule) {
        std::string m = prettyKey(module + ".");
        while (!m.empty() && m.back() == ' ') m.pop_back();
        std::snprintf(buf, sizeof(buf), "%s: %d parameters", m.c_str(), n);
    } else {
        std::snprintf(buf, sizeof(buf), "%d parameters", n);
    }
    return buf;
}

size_t firstDiff(const VoiceParams& a, const VoiceParams& b) {
    const unsigned char* pa = reinterpret_cast<const unsigned char*>(&a);
    const unsigned char* pb = reinterpret_cast<const unsigned char*>(&b);
    for (size_t i = 0; i < sizeof(VoiceParams); ++i)
        if (pa[i] != pb[i]) return i & ~(size_t)3;   // all fields are 4 bytes
    return sizeof(VoiceParams);
}

void vSeparator(ImDrawList* dl, float x, float y0, float y1) {
    dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), shade(160));
    dl->AddLine(ImVec2(x + 1.0f, y0), ImVec2(x + 1.0f, y1), hl(18));
}

} // namespace

// The one place that knows which modules have a power switch (nullptr = always on).
int32_t* modulePower(VoiceParams& p, int module) {
    switch (module) {
    case kModDenoise: return &p.denoise.enabled;
    case kModGate: return &p.gate.enabled;
    case kModAi: return &p.ai.enabled;
    case kModEq: return &p.eq.enabled;
    case kModComp: return &p.comp.enabled;
    case kModColor: return &p.sat.enabled;
    default: return nullptr;
    }
}
const char* moduleName(int m) { return m >= 0 && m < kNumModules ? kModules[m].name : ""; }
const char* moduleTitle(int m) { return m >= 0 && m < kNumModules ? kModules[m].title : ""; }
const char* moduleSummary(int m) { return m >= 0 && m < kNumModules ? kModules[m].summary : ""; }
const char* moduleHelp(int m) { return m >= 0 && m < kNumModules ? kModules[m].help : ""; }

// ====================================================================================
// AUDIO ENGINE
// Everything that touches WasapiEngine / device enumeration is in this section. The
// rest of the UI only sees `shared()` (params + telemetry), `status`, and the device
// combos. A future "connect to the system-wide APO" mode replaces these functions.
// ====================================================================================

void App::engineInit() {
    sharedOwned_ = std::make_unique<SharedState>();
    shared_ = sharedOwned_.get();
    engine_ = std::make_unique<WasapiEngine>(shared_);
}

void App::engineShutdown() {
    if (engine_) engine_->stop();
    apo_.setMonitor(false);
    if (muted_) apo_.publish(p);   // the mute is ours: never leave it in the APO's file
    apo_.flush();
}

void App::refreshDevices() {
    inputs_ = listAudioDevices(true);
    outputs_ = listAudioDevices(false);
    apoEps_.clear();
    for (auto& e : findApoEndpoints())
        if (e.capture) apoEps_.push_back(e);
}

void App::useShared(SharedState* s) {
    if (s == shared_) return;
    shared_ = s;
    histFrom_ = s->history.written.load(std::memory_order_relaxed);
    s->params.write(engineParams());
    // A noise capture asked of the previous engine (e.g. the APO's section before Windows
    // audio restarted, or the wait placeholder) would never be answered: ask this one.
    if (learnPending_) {
        learnPending_ = s->learnRequest.fetch_add(1) + 1;
        learnT0_ = time_;
    }
}

void App::pushMonitorParams() {
    // Pass-through: no modules, only the monitor volume. The APO already did the work.
    VoiceParams m = defaultVoiceParams();
    m.input.channelMode = (int32_t)ChannelMode::MonoLeft;   // APO output is the same on every channel
    m.denoise.enabled = m.gate.enabled = m.eq.enabled = m.comp.enabled = m.sat.enabled = 0;
    m.output.gainDb = monGainDb_;
    m.output.softClip = 1;
    sharedOwned_->params.write(m);
}

std::wstring App::apoGuidFor(const std::wstring& captureId) const {
    const std::wstring id = captureId.empty() ? defaultCaptureId() : captureId;
    if (id.empty()) return {};
    const std::wstring g = endpointGuid(id);
    for (const auto& e : apoEps_)
        if (e.guid == g) return e.guid;
    return {};
}

void App::notify(const std::string& text, double seconds) {
    notice_ = text;
    noticeUntil_ = time_ + seconds;
}

void App::restartEngine() {
    // Never run the local chain on a mic the APO already processes: Windows hands us
    // the APO's output, so the voice would go through the chain twice. Control the
    // APO instead (LISTEN still lets you hear it on any output).
    if (!apoMode_ && !useDemo_ && !opt_.demo) {
        const std::wstring g = apoGuidFor(inId_);
        if (!g.empty()) {
            apoMode_ = true;
            apoGuid_ = g;
            markDirty();
            notify("This mic already runs gibAudio system-wide (APO), so gibAudio now controls that instead of "
                   "processing it a second time. Use LISTEN to hear yourself.");
        }
    }
    if (apoMode_) {
        engine_->stop();
        apo_.connect(apoGuid_);
        if (monitoring()) {   // the engine's capture stream keeps the APO running
            apo_.setMonitor(false);
            pushMonitorParams();
            engine_->start(L"{0.0.1.00000000}." + apoGuid_, monOutId_, nullptr);
        } else {
            apo_.setMonitor(true);
        }
        apoRetryT_ = 0.0;
        useShared(apo_.connected() ? apo_.state() : sharedApoWait_.get());
        return;
    }
    apo_.setMonitor(false);
    if (muted_) apo_.publish(p);
    apo_.flush();
    apo_.disconnect();
    useShared(sharedOwned_.get());
    engine_->start(inId_, outId_, useDemo_ ? &demoSrc_ : nullptr);
}

// Once per frame in APO mode: (re)attach to the APO's shared state, push params,
// keep the monitor stream drained, and fill `status` from the APO's telemetry.
void App::apoTick() {
    if (!apo_.connected() && time_ >= apoRetryT_) {
        apoRetryT_ = time_ + 1.0f;
        if (!monitoring()) apo_.setMonitor(true);
        if (apo_.connect(apoGuid_)) useShared(apo_.state());
    }
    apo_.publish(engineParams());
    apo_.pump();

    std::string name = "mic";
    for (auto& e : apoEps_)
        if (e.guid == apoGuid_) name = utf8(e.name);
    status = EngineStatus{};
    status.captureName = name;
    status.renderName = "every app that records from this mic";
    if (SharedState* s = apo_.state()) {
        status.running = apo_.processing();
        status.sampleRate = s->tel.sampleRate.load(std::memory_order_relaxed);
        status.inChannels = status.outChannels = s->apoChannels.load(std::memory_order_relaxed);
        if (status.sampleRate)
            status.capturePeriodMs = 1000.0f * (float)s->apoMaxFrames.load(std::memory_order_relaxed) / (float)status.sampleRate;
        status.estLatencyMs = s->tel.latencyMs.load(std::memory_order_relaxed);   // the APO adds only DSP latency
        if (!status.running) status.error = "APO idle: no app is recording from this mic";
    } else {
        status.error = "Waiting for the gibAudio APO (is it installed on this mic?)";
    }
    if (monitoring()) {
        const EngineStatus m = engine_->status();
        status.renderName = m.renderName;
        status.renderPeriodMs = m.renderPeriodMs;
        status.underruns = m.underruns;
        status.overruns = m.overruns;
        status.glitches = m.glitches;
        if (!m.error.empty()) status.error = "Monitor: " + m.error;
        else if (m.running) status.estLatencyMs = m.estLatencyMs;   // what you hear in the headphones
    }
}

float App::sampleRate() const {
    const uint32_t fs = shared_->tel.sampleRate.load(std::memory_order_relaxed);
    return fs ? (float)fs : 48000.0f;
}

void App::pullTelemetry(float dt) {
    if (apoMode_) apoTick();
    else status = engine_->status();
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

    // Spectra: only the views that show them pay for the FFTs.
    if (module == kModEq || module == kModColor || module == kModDenoise || Layouts::wantSpectra(*this)) {
        const float fs = sampleRate();
        s.preScope.latest(scopeBuf_.data(), Spectrum::N);
        preSpec.update(scopeBuf_.data(), fs, dt);
        s.postScope.latest(scopeBuf_.data(), Spectrum::N);
        postSpec.update(scopeBuf_.data(), fs, dt);
    }
}

void App::deviceCombo(const char* id, bool capture, float width) {
    const auto& list = capture ? inputs_ : outputs_;
    std::wstring& cur = capture ? inId_ : outId_;
    std::string preview = capture ? "Default communications mic" : "None (visualize only)";
    if (capture && apoMode_) {
        preview = "System-wide (APO)";
        for (const auto& e : apoEps_)
            if (e.guid == apoGuid_) preview = "System-wide: " + utf8(e.name);
    } else if (capture && useDemo_) preview = "Demo signal (synthetic voice)";
    else
        for (const auto& d : list)
            if (d.id == cur) preview = d.name;
    if (ComboBegin(id, preview.c_str(), width)) {
        if (ImGui::IsWindowAppearing()) refreshDevices();
        bool changed = false;
        if (capture) {
            for (const auto& e : apoEps_) {
                const std::string label = "System-wide: " + utf8(e.name) + "   [gibAudio APO, all apps hear it]";
                if (ImGui::Selectable(label.c_str(), apoMode_ && e.guid == apoGuid_)) {
                    apoMode_ = true;
                    apoGuid_ = e.guid;
                    useDemo_ = false;
                    changed = true;
                }
            }
            if (!apoEps_.empty()) ImGui::Separator();
            if (ImGui::Selectable("Default communications mic", !apoMode_ && !useDemo_ && cur.empty())) {
                cur.clear();
                useDemo_ = false;
                apoMode_ = false;
                changed = true;
            }
        } else if (ImGui::Selectable("None (visualize only)", cur.empty())) {
            cur.clear();
            changed = true;
        }
        for (const auto& d : list) {
            std::string label = d.name;
            if (!capture && looksVirtual(d.name)) label += "   [virtual input: apps can use it as a mic]";
            if (capture && !apoGuidFor(d.id).empty()) label += "   [has the gibAudio APO: opens System-wide]";
            if (ImGui::Selectable(label.c_str(), !apoMode_ && !useDemo_ && d.id == cur)) {
                cur = d.id;
                if (capture) useDemo_ = false, apoMode_ = false;
                changed = true;
            }
        }
        if (capture) {
            ImGui::Separator();
            if (ImGui::Selectable("Demo signal (synthetic voice)", !apoMode_ && useDemo_)) {
                useDemo_ = true;
                apoMode_ = false;
                changed = true;
            }
        }
        ImGui::EndCombo();
        if (changed) {
            restartEngine();
            markDirty();
        }
    }
}

void App::statusBar(float height) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImRect r(p0, ImVec2(p0.x + w, p0.y + height));
    DrawChrome(dl, r, Chrome::StatusBar);
    const float fh = ImGui::GetFrameHeight();
    const float cy = std::floor(p0.y + (height - fh) * 0.5f);
    const float textY = std::floor(p0.y + (height - ImGui::GetFontSize()) * 0.5f);
    float x = p0.x + 12.0f * s;
    setAccent(col::accent);

    // Engine state
    const bool ok = status.running && status.error.empty();
    const ImU32 led = ok ? col::open : (status.error.empty() ? col::textDim : col::closed);
    const ImVec2 lc(x + 5.0f * s, p0.y + height * 0.5f);
    dl->AddCircleFilled(lc, 7.5f * s, withAlpha(led, 45), 20);
    dl->AddCircleFilled(lc, 4.5f * s, led, 16);
    char buf[160];
    if (ok && apoMode_) std::snprintf(buf, sizeof(buf), "APO  ·  %.1f kHz  ·  system-wide", status.sampleRate / 1000.0);
    else if (ok) std::snprintf(buf, sizeof(buf), "%.0f kHz  ·  ~%.0f ms latency", status.sampleRate / 1000.0, status.estLatencyMs);
    else if (apoMode_) std::snprintf(buf, sizeof(buf), "%s", apo_.connected() ? "APO idle" : "APO: waiting");
    else std::snprintf(buf, sizeof(buf), "%s", status.error.empty() ? "starting..." : "audio error");
    ImGui::SetCursorScreenPos(ImVec2(x + 17.0f * s, textY));
    ImGui::TextUnformatted(buf);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::Text("Input:  %s (%u ch)", status.captureName.c_str(), status.inChannels);
        ImGui::Text("Output: %s (%u ch)", status.renderName.c_str(), status.outChannels);
        ImGui::Text("Capture period %.2f ms%s", status.capturePeriodMs, status.lowLatencyCapture ? " (low-latency mode)" : "");
        if (status.renderPeriodMs > 0) ImGui::Text("Render period %.2f ms", status.renderPeriodMs);
        ImGui::Text("Estimated end-to-end latency %.1f ms (DSP adds %.2f ms)", status.estLatencyMs, shared_->tel.latencyMs.load());
        ImGui::Text("Underruns %llu   Drift corrections %llu   Glitches %llu", (unsigned long long)status.underruns,
                    (unsigned long long)status.overruns, (unsigned long long)status.glitches);
        if (!status.error.empty()) ImGui::TextColored(toVec4(col::closed), "%s", status.error.c_str());
        ImGui::EndTooltip();
    }
    x += 17.0f * s + ImGui::CalcTextSize(buf).x + 16.0f * s;
    vSeparator(dl, x, p0.y + 7.0f * s, p0.y + height - 7.0f * s);
    x += 14.0f * s;

    // Devices
    const float right = r.Max.x - 12.0f * s;
    const float total = shared_->tel.totalLoad.load(std::memory_order_relaxed) * 100.0f;
    char cpu[48];
    std::snprintf(cpu, sizeof(cpu), "DSP %.2f %% CPU", total);
    const float cpuW = ImGui::CalcTextSize("DSP 00.00 % CPU").x;
    const float comboW = std::clamp((right - cpuW - 30.0f * s - x - 150.0f * s) * 0.5f, 150.0f * s, 300.0f * s);
    auto caption = [&](const char* t) {
        ImGui::PushFont(fontSmallBold());
        dl->AddText(ImVec2(x, std::floor(p0.y + (height - ImGui::GetFontSize()) * 0.5f)), col::textDim, t);
        x += ImGui::CalcTextSize(t).x + 8.0f * s;
        ImGui::PopFont();
    };
    caption("INPUT");
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    deviceCombo("##in", true, comboW);
    Tip("The microphone to process.");
    x += comboW + 12.0f * s;
    DrawIcon(dl, Icon::Next, ImVec2(x, p0.y + height * 0.5f), 12.0f * s, col::textFaint);
    x += 14.0f * s;
    if (apoMode_) {
        caption("LISTEN");
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        std::string preview = "Off";
        for (const auto& d : outputs_)
            if (d.id == monOutId_) preview = d.name;
        const float monW = comboW * 0.8f;
        if (ComboBegin("##mon", preview.c_str(), monW)) {
            if (ImGui::IsWindowAppearing()) refreshDevices();
            bool changed = false;
            if (ImGui::Selectable("Off", monOutId_.empty())) {
                monOutId_.clear();
                changed = true;
            }
            for (const auto& d : outputs_) {
                if (looksVirtual(d.name)) continue;   // listening goes to real headphones/speakers
                if (ImGui::Selectable(d.name.c_str(), d.id == monOutId_)) {
                    monOutId_ = d.id;
                    changed = true;
                }
            }
            ImGui::EndCombo();
            if (changed) {
                restartEngine();
                markDirty();
            }
        }
        Tip("Hear your processed voice live, exactly as other apps get it.\nUse headphones: speakers will feed back into the mic.\nAdds the usual playback delay (~20 ms) to what you hear, not to what others hear.");
        x += monW + 8.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        ImGui::SetNextItemWidth(76.0f * s);
        ImGui::BeginDisabled(monOutId_.empty());
        if (ImGui::DragFloat("##monvol", &monGainDb_, 0.1f, -30.0f, 12.0f, "%+.1f dB", ImGuiSliderFlags_AlwaysClamp)) {
            pushMonitorParams();
            markDirty();
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            monGainDb_ = 0.0f;
            pushMonitorParams();
            markDirty();
        }
        ImGui::EndDisabled();
        Tip("Listening volume (only affects what you hear). Drag, Ctrl+click to type, right-click for 0 dB.");
        x += 76.0f * s + 14.0f * s;
    } else {
        caption("SEND TO");
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        deviceCombo("##out", false, comboW);
        Tip("Where the processed voice goes: a virtual cable (so other apps can use it as a mic) or your headphones (to listen).");
        x += comboW + 14.0f * s;
    }

    if (!status.error.empty() && apoMode_) {
        dl->PushClipRect(ImVec2(x, r.Min.y), ImVec2(right - cpuW - 16.0f * s, r.Max.y), true);
        dl->AddText(ImVec2(x, textY), col::textDim, status.error.c_str());
        dl->PopClipRect();
    } else if (!status.error.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        if (TextButton("Retry", Icon::Reset, status.error.c_str())) {
            refreshDevices();
            restartEngine();
        }
        x += ImGui::GetItemRectSize().x + 8.0f * s;
        dl->PushClipRect(ImVec2(x, r.Min.y), ImVec2(right - cpuW - 16.0f * s, r.Max.y), true);
        dl->AddText(ImVec2(x, textY), col::closed, status.error.c_str());
        dl->PopClipRect();
    }

    // DSP load
    ImGui::SetCursorScreenPos(ImVec2(right - ImGui::CalcTextSize(cpu).x, textY));
    ImGui::TextColored(toVec4(col::textDim), "%s", cpu);
    Tip("Measured DSP time as a share of one CPU core.\nWhen the gate is closed, everything after it sleeps.", false);

    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(r.GetSize());
}

// ====================================================================================
// LIFECYCLE + SETTINGS
// ====================================================================================

void App::init(const Options& o) {
    opt_ = o;
    if (const auto tag = opt_.debugOpen.find("-tag"); tag != std::string::npos) {   // e.g. --ui-open presets-tag
        opt_.debugOpen.erase(tag);
        groupByTag_ = true;
    }
    module = o.module;
    engineInit();
    p = defaultVoiceParams();
    useDemo_ = o.demo;
    refreshDevices();
    presets_.init();
    pbScanPresets();
    setUiStyle(kDefaultUiStyle);
    if (o.persist) load();
    if (opt_.debugOpen.rfind("playback", 0) == 0) page = 1;
    // First run (or never finished): the setup wizard. --ui-open onboarding[-N] for screenshots.
    if ((o.persist && !onboarded_ && !o.demo) || opt_.debugOpen.rfind("onboarding", 0) == 0) {
        openOnboarding_ = true;
        if (opt_.debugOpen.size() > 11) {
            obStep_ = std::clamp(std::atoi(opt_.debugOpen.c_str() + 11), 0, 7);
            obGoal_ = obStep_ == 3 ? 1 : 0;   // the Playback step only exists for goal 1
        }
    }
    if (opt_.debugOpen == "playback-preset" && !pbPresets_.empty()) {   // screenshots: first playback preset
        PlaybackParams q = defaultPlaybackParams();
        if (deserializePlayback(pbPresets_[0].text, q)) pb = q, pbPresetName_ = pbPresets_[0].name;
        pbBand = 1;
    }
    if (opt_.debugOpen == "playback-mode" && !pbPresets_.empty() && !pbModes_.empty()) {   // screenshots: base + first mode
        PlaybackParams q = defaultPlaybackParams();
        if (deserializePlayback(pbPresets_[0].text, q)) pb = q, pbPresetName_ = pbPresets_[0].name;
        PlaybackParams m = pb;
        if (deserializePlayback(pbModes_[0].text, m)) pb.mode = m.mode, pbModeName_ = pbModes_[0].name;
        pbLayer = 1;
        pbBand = 3;
    }
    pbSaved_ = pb;
    if (o.style >= 0) setUiStyle(o.style);
    if (o.layout >= 0) layout_ = Layouts::valid(o.layout);
    if (o.layout == kLayoutPlayback2) page = 1;   // --layout 8 is about the playback page
    if (!o.overrides.empty()) deserializeParams(o.overrides, p);
    if (o.demo) useDemo_ = true, apoMode_ = false;
    if (o.apo && !apoEps_.empty()) {
        apoMode_ = true;
        apoGuid_ = apoEps_[0].guid;
    }
    if (apoMode_) {   // remembered APO mic: only if gibAudio is still installed there
        bool found = false;
        for (auto& e : apoEps_) found |= e.guid == apoGuid_;
        apoMode_ = found;
    }   // a local mic that has the APO is switched to APO mode by restartEngine()
    shared_->params.write(engineParams());
    base_ = prev_ = current();
    refreshPresetState();
    restartEngine();
    if (o.learnAtStart) startLearn();
}

void App::shutdown() {
    engineShutdown();
    if (opt_.persist) save();
}

void App::commit() {
    shared_->params.write(engineParams());
    markDirty();
}

VoiceParams App::engineParams() const {
    VoiceParams q = p;
    if (muted_) q.output.gainDb = -200.0f;
    return q;
}

void App::setMuted(bool m) {
    muted_ = m;
    shared_->params.write(engineParams());
}

void App::markDirty() {
    dirty_ = true;
    dirtyAt_ = time_;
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
    auto flag = [&](const char* key, int32_t& v) {
        if (auto it = kv.find(key); it != kv.end()) v = it->second == "1";
    };
    flag("app.closetotray", closeToTray_);
    flag("app.minimizetotray", minimizeToTray_);
    flag("app.alwaysontop", alwaysOnTop_);
    flag("app.starthidden", startHidden_);
    flag("app.icon", appIcon_);
    if (appIcon_ < 0 || appIcon_ > (int)std::size(kIconConcepts)) appIcon_ = 0;
    if (auto it = kv.find("app.onboarded"); it != kv.end()) onboarded_ = it->second == "1";
    if (auto it = kv.find("app.trayhint"); it != kv.end()) trayHintShown_ = it->second == "1";
    // ui.style.v 2: saved since Vintage Rack became the default (older files switch to it once)
    if (auto it = kv.find("ui.style"), v = kv.find("ui.style.v"); it != kv.end() && v != kv.end() && std::atoi(v->second.c_str()) >= 2)
        setUiStyle(std::atoi(it->second.c_str()));
    if (auto it = kv.find("device.input"); it != kv.end()) inId_ = wide(it->second);
    if (auto it = kv.find("device.output"); it != kv.end()) outId_ = wide(it->second);
    if (auto it = kv.find("device.demo"); it != kv.end()) useDemo_ = it->second == "1";
    if (auto it = kv.find("monitor.output"); it != kv.end()) monOutId_ = wide(it->second);
    if (auto it = kv.find("monitor.gain"); it != kv.end()) monGainDb_ = std::clamp((float)std::atof(it->second.c_str()), -30.0f, 12.0f);
    if (auto it = kv.find("device.apo"); it != kv.end()) {
        apoGuid_ = wide(it->second);
        apoMode_ = !apoGuid_.empty();
    }
    if (auto it = kv.find("ui.module"); it != kv.end()) module = std::clamp(std::atoi(it->second.c_str()), 0, kNumModules - 1);
    if (auto it = kv.find("ui.presets.bytag"); it != kv.end()) groupByTag_ = it->second == "1";
    if (auto it = kv.find("ui.page"); it != kv.end()) page = std::clamp(std::atoi(it->second.c_str()), 0, 1);
    if (auto it = kv.find("ui.layout"); it != kv.end()) layout_ = Layouts::valid(std::atoi(it->second.c_str()));
    Layouts::load(*this, kv);
    deserializePlayback(text, pb);
    if (auto it = kv.find("pb.preset"); it != kv.end()) pbPresetName_ = it->second;
    if (auto it = kv.find("pb.preset.user"); it != kv.end()) pbPresetUser_ = it->second == "1";
    if (auto it = kv.find("pb.modepreset"); it != kv.end()) pbModeName_ = it->second;
    if (auto it = kv.find("pb.device"); it != kv.end() && !it->second.empty()) pbSelectDevice(wide(it->second));
    for (int c = 0; c < kNumPresetCats; ++c) {
        const std::string key = std::string("ui.preset.") + presetCatName(c);
        const auto name = kv.find(key);
        const auto user = kv.find(key + ".user");
        if (name != kv.end()) sel_.set(c, name->second.c_str(), user != kv.end() && user->second == "1");
    }
}

void App::save() {
    const std::wstring path = settingsPath();
    if (path.empty()) return;
    std::ofstream f(path, std::ios::trunc);
    f << "# gibAudio settings\n[devices]\n";
    f << "device.input = " << utf8(inId_) << "\n";
    f << "device.output = " << utf8(outId_) << "\n";
    f << "device.demo = " << (useDemo_ ? 1 : 0) << "\n";
    f << "device.apo = " << (apoMode_ ? utf8(apoGuid_) : std::string()) << "\n";
    f << "monitor.output = " << utf8(monOutId_) << "\n";
    f << "monitor.gain = " << monGainDb_ << "\n";
    f << "[app]\napp.closetotray = " << closeToTray_ << "\n";
    f << "app.minimizetotray = " << minimizeToTray_ << "\n";
    f << "app.alwaysontop = " << alwaysOnTop_ << "\n";
    f << "app.starthidden = " << startHidden_ << "\n";
    f << "app.icon = " << appIcon_ << "\n";
    f << "app.trayhint = " << (trayHintShown_ ? 1 : 0) << "\n";
    f << "app.onboarded = " << (onboarded_ ? 1 : 0) << "\n";
    f << "[ui]\nui.style = " << uiStyle() << "\n";
    f << "ui.style.v = 2\n";
    f << "ui.module = " << module << "\n";
    f << "ui.presets.bytag = " << (groupByTag_ ? 1 : 0) << "\n";
    f << "ui.layout = " << layout_ << "\n" << Layouts::save(*this);
    for (int c = 0; c < kNumPresetCats; ++c) {
        f << "ui.preset." << presetCatName(c) << " = " << sel_.name[c] << "\n";
        f << "ui.preset." << presetCatName(c) << ".user = " << (int)sel_.user[c] << "\n";
    }
    f << "[playback]\nui.page = " << page << "\n";
    f << "pb.device = " << utf8(pbGuid_) << "\n";
    f << "pb.preset = " << pbPresetName_ << "\n";
    f << "pb.preset.user = " << (pbPresetUser_ ? 1 : 0) << "\n";
    f << "pb.modepreset = " << pbModeName_ << "\n";
    f << serializePlayback(pb);
    f << "[voice]\n" << serializeParams(p);
    dirty_ = false;
}

// ====================================================================================
// UNDO / REDO
//
// Views just change `p` and call commit(). Once per frame we compare the state with
// the previous frame's and group changes into steps:
//   - changes while a mouse button is held (a drag) are one step, closed on release;
//   - a run of mouse-wheel nudges on one parameter is one step, closed after a pause;
//   - anything else (click, typed value, toggle) is a step of its own;
//   - explicit actions (preset load, reset, learn) use beginAction()/endAction().
// ====================================================================================

EditState App::current() const {
    EditState s;
    s.p = p;
    s.sel = sel_;
    s.pb = pb;
    return s;
}

void App::setCurrent(const EditState& s) {
    p = s.p;
    sel_ = s.sel;
    pb = s.pb;
    pbBand = std::clamp(pbBand, 0, std::max(0, pb.numBands - 1));
    eqBand = std::clamp(eqBand, 0, kEqBands - 1);
    satBand = std::clamp(satBand, 0, std::max(0, p.sat.numBands - 1));
    shared_->params.write(engineParams());
    markDirty();
}

void App::undoFrameBegin(bool newClick) {
    if (gestureOpen_ && newClick) closeGesture();   // a click always starts something new
}

void App::undoFrameEnd(bool held, bool wheel) {
    const EditState cur = current();
    if (cur != prev_) {
        size_t field = firstDiff(prev_.p, cur.p);
        if (std::memcmp(&prev_.p, &cur.p, sizeof(cur.p)) == 0) {   // playback page: offset into pb
            const unsigned char* x = reinterpret_cast<const unsigned char*>(&prev_.pb);
            const unsigned char* y = reinterpret_cast<const unsigned char*>(&cur.pb);
            size_t i = 0;
            while (i < sizeof(cur.pb) && x[i] == y[i]) ++i;
            field = sizeof(VoiceParams) + (i & ~(size_t)3);
        }
        const bool wheelNow = wheel && !held;
        if (gestureOpen_ && gestureWheel_ && (!wheelNow || field != gestureField_)) {
            // The wheel run on one parameter ended because something else changed: close it at the previous frame's state.
            if (prev_ != base_) history_.push(base_, describeChange(base_, prev_).c_str());
            base_ = prev_;
        }
        gestureOpen_ = true;
        gestureWheel_ = wheelNow;
        gestureField_ = field;
        gestureChangedAt_ = time_;
        prev_ = cur;
    }
    if (gestureOpen_ && !held && (!gestureWheel_ || time_ - gestureChangedAt_ > 0.6)) closeGesture();
}

void App::closeGesture() {
    gestureOpen_ = false;
    const EditState cur = current();
    if (cur != base_) {
        history_.push(base_, describeChange(base_, cur).c_str());
        base_ = cur;
        refreshPresetState();
    }
    prev_ = cur;
}

void App::beginAction() { closeGesture(); }

void App::endAction(const char* label) {
    const EditState cur = current();
    gestureOpen_ = false;
    if (cur != base_) {
        history_.push(base_, label);
        base_ = cur;
    }
    prev_ = cur;
    eqBand = std::clamp(eqBand, 0, kEqBands - 1);
    satBand = std::clamp(satBand, 0, std::max(0, p.sat.numBands - 1));
    shared_->params.write(engineParams());
    markDirty();
    refreshPresetState();
}

void App::undo() {
    closeGesture();
    EditState cur = current();
    if (!history_.undo(cur)) return;
    setCurrent(cur);
    base_ = prev_ = cur;
    refreshPresetState();
}

void App::redo() {
    closeGesture();
    EditState cur = current();
    if (!history_.redo(cur)) return;
    setCurrent(cur);
    base_ = prev_ = cur;
    refreshPresetState();
}

// ====================================================================================
// EDIT ACTIONS: reset, presets, noise learning
// ====================================================================================

void App::resetModule(int m) {
    if (m < 0 || m >= kNumModules) return;
    beginAction();
    // Denoise keeps its learned noise profile: that's a measurement of the room, not a setting.
    resetModuleToDefault(p, m, true);
    if (const int cat = presetCatForModule(m); cat >= 0) sel_.set(cat, "", false);
    char label[64];
    std::snprintf(label, sizeof(label), "Reset %s", kModules[m].title);
    endAction(label);
}

void App::resetAll() {
    beginAction();
    // Everything back to defaultVoiceParams(), except the two things that describe the
    // user's hardware/room rather than a sound: the input channel and the learned noise profile.
    const int32_t channel = p.input.channelMode;
    const DenoiseParams den = p.denoise;
    p = defaultVoiceParams();
    p.input.channelMode = channel;
    p.denoise.learned = den.learned;
    std::memcpy(p.denoise.floorDb, den.floorDb, sizeof(den.floorDb));
    for (int c = 0; c < kNumPresetCats; ++c) sel_.set(c, "", false);
    endAction("Reset all");
}

void App::loadPreset(int cat, int index) {
    if (cat < 0 || cat >= kNumPresetCats) return;
    const auto& list = presets_.list(cat);
    if (index < 0 || index >= (int)list.size()) return;
    const Preset& pr = list[(size_t)index];
    beginAction();
    PresetLibrary::apply(cat, pr, p);
    sel_.set(cat, pr.name.c_str(), pr.user);
    if (cat == kCatChain)   // a chain preset replaces every module's settings: the module browsers start clean
        for (int c = kCatDenoise; c < kNumPresetCats; ++c) sel_.set(c, "", false);
    char label[72];
    std::snprintf(label, sizeof(label), "Load %s preset \"%s\"", presetCatTitle(cat), pr.name.c_str());
    endAction(label);
}

void App::stepPreset(int cat, int dir) {
    const int n = (int)presets_.list(cat).size();
    if (n == 0) return;
    const int cur = presets_.find(cat, sel_.name[cat], sel_.user[cat] != 0);
    const int next = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
    loadPreset(cat, next);
}

bool App::savePreset(int cat, const std::string& name, const std::string& description, const std::string& tags, std::string* error) {
    if (!presets_.save(cat, name, description, tags, p, error)) return false;
    // Selecting the new preset isn't an edit: keep it out of the undo history.
    sel_.set(cat, name.c_str(), true);
    base_.sel.set(cat, name.c_str(), true);
    prev_.sel.set(cat, name.c_str(), true);
    refreshPresetState();
    markDirty();
    return true;
}

void App::refreshPresetState() {
    for (int c = 0; c < kNumPresetCats; ++c) {
        const int idx = presets_.find(c, sel_.name[c], sel_.user[c] != 0);
        presetIndex_[c] = idx;
        presetModified_[c] = false;
        if (idx < 0) continue;
        VoiceParams t = p;
        PresetLibrary::apply(c, presets_.list(c)[(size_t)idx], t);
        presetModified_[c] = std::memcmp(&t, &p, sizeof(p)) != 0;
    }
}

void App::startLearn() {
    if (learnPending_) return;
    learnPending_ = shared_->learnRequest.fetch_add(1) + 1;
    learnT0_ = time_;
    learnFailed_ = false;
}

// A finished noise capture becomes the new profile (works even if the Denoise view isn't showing).
void App::pollLearn() {
    if (!learnPending_) return;
    if (shared_->tel.learnDone.load(std::memory_order_acquire) != learnPending_) {
        // A capture takes 4 s once audio flows. Nothing after 10 s: no engine is processing
        // this mic (not connected, mic unplugged, audio service restarting). Give up instead
        // of "listening" forever; the button works again.
        if (time_ - learnT0_ > 10.0) {
            learnPending_ = 0;
            learnFailed_ = true;
            notify("Couldn't measure the room: no audio reached gibAudio from the mic. Check that the mic is "
                   "connected and working, then try again.", 8.0);
        }
        return;
    }
    beginAction();
    for (int b = 0; b < kDenoiseBands; ++b) p.denoise.floorDb[b] = shared_->tel.learnedFloorDb[b].load(std::memory_order_relaxed);
    p.denoise.learned = 1;
    p.denoise.enabled = 1;
    learnPending_ = 0;
    endAction("Learn noise profile");
}

float App::learnProgress() const { return learnPending_ ? shared_->tel.learnProgress.load(std::memory_order_relaxed) : 0.0f; }

void App::clearLearnedProfile() {
    beginAction();
    const DenoiseParams d = defaultVoiceParams().denoise;
    p.denoise.learned = 0;
    std::memcpy(p.denoise.floorDb, d.floorDb, sizeof(d.floorDb));
    endAction("Clear noise profile");
}

// ====================================================================================
// FRAME
// ====================================================================================

void App::frame(float dt) {
    time_ += dt;
    ++frameNo_;
    pullTelemetry(dt);
    if (dirty_ && opt_.persist && time_ - dirtyAt_ > 2.0) save();
    ImGuiIO& io = ImGui::GetIO();

    undoFrameBegin(ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
    pbTick();

    pollLearn();

    // Keyboard: Ctrl+Z, Ctrl+Y / Ctrl+Shift+Z (not while typing into a field or dragging).
    if (!io.WantTextInput && !ImGui::IsAnyMouseDown() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) undo();
        else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) ||
                 ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat))
            redo();
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    if (!Layouts::frame(*this, dt)) {   // false: no layout with its own shell is active (Layouts.cpp)
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = 8.0f * s;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 full = ImGui::GetContentRegionAvail();
    const float topH = std::floor(48.0f * s), statusH = std::floor(36.0f * s), chainH = std::floor(60.0f * s);
    const float meterW = std::floor(70.0f * s);

    setAccent(col::accent);
    topBar(topH);

    // ---- middle: IN meter | chain + module | OUT meter
    const float midY = origin.y + topH + gap;
    const float midH = full.y - topH - statusH - 2 * gap;
    if (Layouts::middle(*this, ImRect(ImVec2(origin.x, midY), ImVec2(origin.x + full.x, midY + midH)), dt)) {
        // an experimental layout drew the middle (Settings > LAYOUT)
    } else if (page == 1) {
        playbackPage(*this, ImRect(ImVec2(origin.x, midY), ImVec2(origin.x + full.x, midY + midH)));
    } else {
    auto meterPanel = [&](float x, const char* label, float db, float hold, float marker, ImU32 markerCol) {
        const ImRect r(ImVec2(x, midY), ImVec2(x + meterW, midY + midH));
        DrawChrome(dl, r, Chrome::SidePanel);
        ImGui::SetCursorScreenPos(ImVec2(r.Min.x + 9.0f * s, r.Min.y + 8.0f * s));
        VMeter(label, db, hold, ImVec2(meterW - 18.0f * s, midH - 16.0f * s), marker, markerCol);
    };
    meterPanel(origin.x, "IN", inDb, inHold, p.gate.enabled ? p.gate.thresholdDb : -999.0f, moduleColor(kModGate));
    if (ImGui::IsMouseHoveringRect(ImVec2(origin.x, midY), ImVec2(origin.x + meterW, midY + midH)) && ImGui::IsWindowHovered())
        ImGui::SetTooltip("Level after the Input stage (peak, dBFS).\nThe marker is the gate's OPEN threshold.");
    meterPanel(origin.x + full.x - meterW, "OUT", outDb, outHold, -999.0f, 0);
    if (ImGui::IsMouseHoveringRect(ImVec2(origin.x + full.x - meterW, midY), ImVec2(origin.x + full.x, midY + midH)) && ImGui::IsWindowHovered())
        ImGui::SetTooltip("Final output level (peak, dBFS).\nKeep peaks below 0; around -6 dB is a good target.");

    const float cx = origin.x + meterW + gap, cw = full.x - 2 * (meterW + gap);
    ImGui::SetCursorScreenPos(ImVec2(cx, midY));
    ImGui::BeginChild("##chain", ImVec2(cw, chainH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    chainStrip(chainH);
    ImGui::EndChild();
    modulePanel(ImRect(ImVec2(cx, midY + chainH + gap), ImVec2(cx + cw, midY + midH)));
    }   // page
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + full.y - statusH));
    statusBar(statusH);
    }   // classic shell
    setAccent(col::accent);
    modals();
    ImGui::End();

    undoFrameEnd(ImGui::IsAnyMouseDown(), io.MouseWheel != 0.0f);
}

// The selected module in a frame: accent-colored top edge, header strip, then its view.
void App::modulePanel(const ImRect& mr) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Module panel: accent-colored top edge, header strip, then the view.
    const ImU32 ac = moduleColor(module);
    setAccent(ac);
    const float headH = std::floor(46.0f * s);
    {
        ChromeState cst;
        cst.accent = ac;
        cst.headerH = headH;
        DrawChrome(dl, mr, Chrome::ModuleFrame, cst);
    }

    ImGui::SetCursorScreenPos(ImVec2(mr.Min.x + 12.0f * s, mr.Min.y + 3.0f * s));
    ImGui::BeginChild("##modhead", ImVec2(mr.GetWidth() - 24.0f * s, headH - 3.0f * s), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    moduleHeader(headH - 3.0f * s);
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(mr.Min.x + 12.0f * s, mr.Min.y + headH + 10.0f * s));
    ImGui::BeginChild("##module", ImVec2(mr.GetWidth() - 24.0f * s, mr.GetHeight() - headH - 20.0f * s), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushID(module);
    switch (module) {
    case kModInput: inputView(*this); break;
    case kModDenoise: denoiseView(*this); break;
    case kModAi: aiView(*this); break;
    case kModGate: gateView(*this); break;
    case kModEq: eqView(*this); break;
    case kModComp: compView(*this); break;
    case kModColor: colorView(*this); break;
    case kModOutput: outputView(*this); break;
    default: break;
    }
    ImGui::PopID();
    ImGui::EndChild();
    setAccent(col::accent);
}

// ====================================================================================
// TOP BAR
// ====================================================================================

// The wordmark (assets/logo/wordmark.svg): "gib" in the accent, "Audio" in the text color.
// Pre-rendered masks at the nearest pixel height, drawn 1:1 so it stays crisp. Returns its width.
float App::logo(ImVec2 pos, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    {
        const float want = 26.0f * S();
        int best = 0;
        for (int i = 1; i < (int)std::size(kWordmarkHeights); ++i)
            if (std::fabs(kWordmarkHeights[i] - want) < std::fabs(kWordmarkHeights[best] - want)) best = i;
        ImVec2 sz;
        const ImTextureID gib = resourceImage(kResWordmark + 2 * best, &sz);
        const ImTextureID audio = resourceImage(kResWordmark + 2 * best + 1);
        if (gib && audio) {
            const ImVec2 a(std::floor(pos.x), std::floor(pos.y + (h - sz.y) * 0.5f));
            const ImVec2 b(a.x + sz.x, a.y + sz.y);
            dl->AddImage(gib, a, b, ImVec2(0, 0), ImVec2(1, 1), col::accent);
            dl->AddImage(audio, a, b, ImVec2(0, 0), ImVec2(1, 1), col::text);
            return sz.x;
        }
    }
    ImGui::PushFont(fontTitle());
    const float ty = std::floor(pos.y + (h - ImGui::GetFontSize()) * 0.5f - 1.0f * S());
    const float gw = ImGui::CalcTextSize("gib").x;
    dl->AddText(ImVec2(pos.x, ty), col::accent, "gib");
    dl->AddText(ImVec2(pos.x + gw, ty), col::text, "Audio");
    const float w = gw + ImGui::CalcTextSize("Audio").x;
    ImGui::PopFont();
    return w;
}

void App::topBar(float height) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImRect r(p0, ImVec2(p0.x + w, p0.y + height));
    DrawChrome(dl, r, Chrome::TopBar);

    const float logoW = logo(ImVec2(p0.x + 14.0f * s, p0.y), height);

    const float bs = std::floor(28.0f * s);   // button size in this bar
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, (bs - ImGui::GetFontSize()) * 0.5f));
    const float cy = std::floor(p0.y + (height - bs) * 0.5f);
    float x = std::floor(p0.x + 14.0f * s + logoW + 18.0f * s);
    vSeparator(dl, x, p0.y + 9.0f * s, p0.y + height - 9.0f * s);
    x += 14.0f * s;

    // ---- page: mic chain | playback EQ
    {
        static const char* const kPages[] = {"MIC", "PLAYBACK"};
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        int pg = page;
        if (Segmented("##page", &pg, kPages, 2, 176.0f * s)) {
            page = pg;
            markDirty();
        }
        Tip("MIC: the voice chain on your microphone.\nPLAYBACK: an EQ on your headphones or speakers (replaces Peace / Equalizer APO).");
        x = ImGui::GetItemRectMax().x + 14.0f * s;
        vSeparator(dl, x, p0.y + 9.0f * s, p0.y + height - 9.0f * s);
        x += 14.0f * s;
    }
    char tip[160];
    IconButtonStyle st;
    st.size = bs;
    if (page == 0) {
    // ---- chain presets
    ImGui::PushFont(fontSmallBold());
    dl->AddText(ImVec2(x, std::floor(p0.y + (height - ImGui::GetFontSize()) * 0.5f)), col::textDim, "PRESET");
    x += ImGui::CalcTextSize("PRESET").x + 10.0f * s;
    ImGui::PopFont();
    const float rightBlock = 150.0f * s;                          // help + bypass
    const float editBlock = 2 * bs + 4.0f * s + 44.0f * s + 110.0f * s;   // undo, redo, reset all + separators
    const float nameW = std::clamp(r.Max.x - rightBlock - editBlock - x - 3 * (bs + 4.0f * s) - 30.0f * s, 160.0f * s, 340.0f * s);
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    presetBrowser(kCatChain, nameW);
    x = ImGui::GetItemRectMax().x + 14.0f * s;
    vSeparator(dl, x, p0.y + 9.0f * s, p0.y + height - 9.0f * s);
    x += 14.0f * s;
    }

    // ---- undo / redo / reset all
    st.enabled = history_.canUndo();
    if (st.enabled) std::snprintf(tip, sizeof(tip), "Undo: %s  (Ctrl+Z)\n%d step%s available", history_.undoLabel(), (int)history_.undoCount(),
                                  history_.undoCount() == 1 ? "" : "s");
    else std::snprintf(tip, sizeof(tip), "Undo  (Ctrl+Z)\nNothing to undo yet");
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    if (IconButton("##undo", Icon::Undo, tip, st)) undo();
    x += bs + 4.0f * s;
    st.enabled = history_.canRedo();
    if (st.enabled) std::snprintf(tip, sizeof(tip), "Redo: %s  (Ctrl+Y)", history_.redoLabel());
    else std::snprintf(tip, sizeof(tip), "Redo  (Ctrl+Y or Ctrl+Shift+Z)\nNothing to redo");
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    if (IconButton("##redo", Icon::Redo, tip, st)) redo();
    x += bs + 14.0f * s;
    vSeparator(dl, x, p0.y + 9.0f * s, p0.y + height - 9.0f * s);
    x += 14.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    if (page == 0 && TextButton("Reset all", Icon::Reset, "Reset all modules to their defaults (asks first; can be undone).")) openResetAll_ = true;
    if (opt_.debugOpen == "resetall" && frameNo_ == 10) openResetAll_ = true;
    if (opt_.debugOpen == "knobedit" && frameNo_ == 10) DebugEditKnob("RATIO");

    // ---- right: help, bypass
    const float bypassW = 104.0f * s;
    x = r.Max.x - 12.0f * s - bypassW;
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    {
        ImGui::InvisibleButton("##bypass", ImVec2(bypassW, bs));
        const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        if (ImGui::IsItemClicked()) {
            if (page == 1) pb.enabled = !pb.enabled;
            else {
                p.bypassAll = !p.bypassAll;
                commit();
            }
        }
        const ImRect br(ImVec2(x, cy), ImVec2(x + bypassW, cy + bs));
        const bool on = page == 1 ? pb.enabled == 0 : p.bypassAll != 0;
        dl->AddRectFilled(ImVec2(br.Min.x, br.Min.y + 1.0f), ImVec2(br.Max.x, br.Max.y + 1.5f), shade(90), 5.0f * s);
        if (on) GradRect(dl, br.Min, br.Max, col::dangerHi, col::dangerLo, 5.0f * s);
        else GradRect(dl, br.Min, br.Max, held ? col::btnHeld : hov ? col::btnHover : col::btnHi,
                      col::btnLo, 5.0f * s);
        dl->AddRect(br.Min, br.Max, on ? col::dangerRim : hl(24), 5.0f * s);
        DrawIcon(dl, Icon::Power, ImVec2(std::floor(br.Min.x + 17.0f * s) + 0.5f, std::floor(br.GetCenter().y) + 0.5f), 17.0f * s,
                 on ? col::onDanger : col::textDim);
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(br.Min.x + 31.0f * s, std::floor(br.Min.y + (bs - ImGui::GetFontSize()) * 0.5f)), on ? col::onDanger : col::text, "BYPASS");
        ImGui::PopFont();
        if (page == 1) Tip(on ? "Playback EQ is off: you hear the device unprocessed. Click to turn it back on."
                              : "Turn the playback EQ off to compare.", false);
        else Tip(on ? "Bypassed: your raw mic passes through untouched. Click to process again."
                    : "Bypass the whole chain to compare with your raw mic.", false);
    }
    x -= bs + 10.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(x - bs - 2.0f * s, cy));
    st.framed = false;
    st.enabled = true;
    if (IconButton("##settings", Icon::Gear, "Settings: look, tray, start with Windows", st)) openSettings_ = true;
    if (opt_.debugOpen == "settings" && frameNo_ == 10) openSettings_ = true;
    if (opt_.debugOpen == "ai-on" && frameNo_ == 2) {   // screenshot aid: AI Denoise switched on
        p.ai.enabled = 1;
        commit();
    }
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    IconButton("##help", Icon::Help,
               "gibAudio processes your mic through the chain below, left to right:\n"
               "Input > Denoise > Gate > EQ > Compressor > Drive > Output.\n\n"
               "Click a module to edit it. Its power button turns it on or off.\n\n"
               "Knobs: drag up/down, or use the mouse wheel. Hold Shift for fine steps.\n"
               "Click the value under a knob to type it (1.2k, -3 db, 50%). Enter or clicking away applies, Esc cancels.\n"
               "Double-click a knob, or right-click > Reset, to restore its default.\n\n"
               "Ctrl+Z undo  ·  Ctrl+Y or Ctrl+Shift+Z redo\n\n"
               "Presets: the top bar loads whole chains; each module has its own presets in its header.",
               st);

    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(r.GetSize());
}

// ====================================================================================
// PRESET BROWSER:  [<] [ name            v ] [>] [save]
// ====================================================================================

void App::presetBrowser(int cat, float nameWidth) {
    const float s = S();
    const float h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& list = presets_.list(cat);
    const bool any = !list.empty();
    ImGui::PushID(cat);
    ImGui::BeginGroup();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    IconButtonStyle st;
    st.size = h;
    st.enabled = any;
    if (IconButton("##prev", Icon::Prev, any ? "Previous preset" : "No presets installed yet", st)) stepPreset(cat, -1);

    // Name display
    const ImVec2 np(p0.x + h + 4.0f * s, p0.y);
    ImGui::SetCursorScreenPos(np);
    const bool clicked = ImGui::InvisibleButton("##name", ImVec2(nameWidth, h));
    const bool hov = ImGui::IsItemHovered();
    const ImRect nr(np, ImVec2(np.x + nameWidth, np.y + h));
    PlotFrame(dl, nr);
    PlotFrameBorder(dl, nr);
    if (hov) dl->AddRect(nr.Min, nr.Max, accent(190), 4.0f * s);
    const int idx = presetIndex_[cat] < (int)list.size() ? presetIndex_[cat] : -1;
    const char* name = sel_.name[cat];
    const bool has = name[0] != '\0';
    const bool isUser = has && sel_.user[cat];
    float tx = nr.Min.x + 10.0f * s;
    const float ty = std::floor(nr.Min.y + (h - ImGui::GetFontSize()) * 0.5f);
    float textRight = nr.Max.x - 22.0f * s;
    if (isUser) {
        ImGui::PushFont(fontTiny());
        const ImVec2 bsz = ImGui::CalcTextSize("USER");
        const ImRect badge(ImVec2(textRight - bsz.x - 10.0f * s, nr.GetCenter().y - 8.0f * s), ImVec2(textRight, nr.GetCenter().y + 8.0f * s));
        dl->AddRectFilled(badge.Min, badge.Max, accent(40), 3.0f * s);
        dl->AddText(ImVec2(badge.Min.x + 5.0f * s, std::floor(badge.GetCenter().y - bsz.y * 0.5f)), accent(), "USER");
        ImGui::PopFont();
        textRight = badge.Min.x - 6.0f * s;
    }
    dl->PushClipRect(ImVec2(tx, nr.Min.y), ImVec2(textRight, nr.Max.y), true);
    if (has) {
        dl->AddText(ImVec2(tx, ty), col::white, name);
        tx += ImGui::CalcTextSize(name).x;
        if (presetModified_[cat] || idx < 0) dl->AddText(ImVec2(tx + 5.0f * s, ty), col::textDim, idx < 0 ? "(missing)" : "(edited)");
    } else {
        dl->AddText(ImVec2(tx, ty), col::textDim, any ? "Choose a preset..." : "No presets yet");
    }
    dl->PopClipRect();
    DrawIcon(dl, Icon::ChevronDown, ImVec2(nr.Max.x - 12.0f * s, std::floor(nr.GetCenter().y) + 0.5f), 13.0f * s, hov ? col::white : col::textDim);
    if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(340.0f * s);
        if (has && idx >= 0) {
            ImGui::PushFont(fontBold());
            ImGui::TextUnformatted(name);
            ImGui::PopFont();
            if (!list[(size_t)idx].description.empty()) ImGui::TextUnformatted(list[(size_t)idx].description.c_str());
            if (presetModified_[cat]) ImGui::TextColored(toVec4(col::textDim), "You changed settings since loading it.");
        }
        ImGui::TextColored(toVec4(col::textDim), cat == kCatChain ? "Click to browse presets for the whole chain." : "Click to browse this module's presets.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    const bool debugOpen = frameNo_ == 10 && ((opt_.debugOpen == "chainpresets" && cat == kCatChain) || (opt_.debugOpen == "presets" && cat != kCatChain));
    if (clicked || debugOpen) {
        presets_.rescan();   // pick up files added while the app is running
        refreshPresetState();
        presetFilter_[0] = '\0';
        ImGui::OpenPopup("##presets");
    }
    ImGui::SetNextWindowPos(ImVec2(nr.Min.x, nr.Max.y + 4.0f * s));
    presetPopup(cat, std::max(nameWidth, 400.0f * s));

    ImGui::SetCursorScreenPos(ImVec2(nr.Max.x + 4.0f * s, p0.y));
    if (IconButton("##next", Icon::Next, any ? "Next preset" : "No presets installed yet", st)) stepPreset(cat, +1);
    ImGui::SetCursorScreenPos(ImVec2(nr.Max.x + 8.0f * s + h, p0.y));
    st.enabled = true;
    char tip[160];
    std::snprintf(tip, sizeof(tip), cat == kCatChain ? "Save the whole chain as a preset..." : "Save this module's settings as a %s preset...", presetCatTitle(cat));
    const bool debugSave = frameNo_ == 10 && opt_.debugOpen == "save" && cat == kCatChain;
    if (IconButton("##save", Icon::Save, tip, st) || debugSave) {
        saveCat_ = cat;
        openSave_ = true;
        std::snprintf(saveName_, sizeof(saveName_), "%s", isUser ? name : "");
        saveDesc_[0] = saveTags_[0] = '\0';
        if (isUser && idx >= 0) {
            std::snprintf(saveDesc_, sizeof(saveDesc_), "%s", list[(size_t)idx].description.c_str());
            std::snprintf(saveTags_, sizeof(saveTags_), "%s", list[(size_t)idx].tags.c_str());
        }
        saveError_.clear();
    }
    ImGui::EndGroup();
    ImGui::PopID();
}

void App::presetPopup(int cat, float width) {
    const float s = S();
    ImGui::SetNextWindowSize(ImVec2(width, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * s, 10.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, 5.0f * s));
    if (!ImGui::BeginPopup("##presets")) {
        ImGui::PopStyleVar(2);
        return;
    }
    const auto& list = presets_.list(cat);
    char title[64];
    std::snprintf(title, sizeof(title), "%s PRESETS", presetCatTitle(cat));
    for (char* ch = title; *ch; ++ch) *ch = (char)std::toupper((unsigned char)*ch);
    Caption(title);
    const char* modes[] = {"A-Z", "By tag"};
    int mode = groupByTag_ ? 1 : 0;
    const float segW = 120.0f * s;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - segW - 8.0f * s);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##filter", "Search by name or tag...", presetFilter_, sizeof(presetFilter_));
    ImGui::SameLine(0, 8.0f * s);
    if (Segmented("grp", &mode, modes, 2, segW)) {
        groupByTag_ = mode == 1;
        markDirty();
    }

    auto lower = [](std::string t) {
        for (char& ch : t) ch = (char)std::tolower((unsigned char)ch);
        return t;
    };
    auto firstTag = [&](const Preset& pr) {
        std::string t = pr.tags.substr(0, pr.tags.find(','));
        const auto a = t.find_first_not_of(" \t"), b = t.find_last_not_of(" \t");
        t = a == std::string::npos ? std::string("other") : lower(t.substr(a, b - a + 1));
        return t;
    };
    const std::string filter = lower(presetFilter_);
    auto matches = [&](const Preset& pr) { return filter.empty() || lower(pr.name).find(filter) != std::string::npos || lower(pr.tags).find(filter) != std::string::npos; };

    // Sections: factory / user, or one per first tag.
    std::vector<std::string> groups;
    if (groupByTag_) {
        for (const auto& pr : list)
            if (matches(pr) && std::find(groups.begin(), groups.end(), firstTag(pr)) == groups.end()) groups.push_back(firstTag(pr));
        std::sort(groups.begin(), groups.end());
    } else {
        groups = {"factory", "your presets"};
    }

    int hovered = -1, pick = -1;
    int menuAction = 0, menuIndex = -1;   // right-click menu on a user preset: 1 rename, 2 delete
    const float rowH = ImGui::GetFontSize() + 9.0f * s;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, toVec4(col::well));
    ImGui::BeginChild("##list", ImVec2(0, 12.0f * rowH), ImGuiChildFlags_Borders);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    int shown = 0;
    for (size_t g = 0; g < groups.size(); ++g) {
        bool headerDone = false;
        for (int i = 0; i < (int)list.size(); ++i) {
            const Preset& pr = list[(size_t)i];
            if (!matches(pr)) continue;
            if (groupByTag_ ? firstTag(pr) != groups[g] : pr.user != (g == 1)) continue;
            if (!headerDone) {
                headerDone = true;
                if (shown) ImGui::Dummy(ImVec2(0, 3.0f * s));
                std::string hd = groups[g];
                for (char& ch : hd) ch = (char)std::toupper((unsigned char)ch);
                ImGui::PushFont(fontSmallBold());
                ImGui::TextColored(toVec4(accent()), "%s", hd.c_str());
                ImGui::PopFont();
            }
            ++shown;
            ImGui::PushID(i);
            const bool selected = i == presetIndex_[cat];
            const ImVec2 rp = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", selected, ImGuiSelectableFlags_NoAutoClosePopups, ImVec2(0, rowH - 4.0f * s))) pick = i;
            if (ImGui::IsItemHovered()) hovered = i;
            if (pr.user) {
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Right-click to rename or delete");
                if (ImGui::BeginPopupContextItem("##rowmenu")) {
                    if (ImGui::IsWindowAppearing()) {
                        std::snprintf(renameBuf_, sizeof(renameBuf_), "%s", pr.name.c_str());
                        confirmDelete_ = false;
                    }
                    ImGui::PushFont(fontSmallBold());
                    ImGui::TextColored(toVec4(col::textDim), "RENAME");
                    ImGui::PopFont();
                    ImGui::SetNextItemWidth(220.0f * s);
                    if (ImGui::InputText("##rename", renameBuf_, sizeof(renameBuf_), ImGuiInputTextFlags_EnterReturnsTrue) && renameBuf_[0]) {
                        menuAction = 1;
                        menuIndex = i;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::TextColored(toVec4(col::textFaint), "Enter to apply");
                    ImGui::Separator();
                    if (!confirmDelete_) {
                        if (ImGui::Selectable("Delete...", false, ImGuiSelectableFlags_NoAutoClosePopups)) confirmDelete_ = true;
                    } else {
                        ImGui::TextColored(toVec4(col::warm), "Move \"%s\" to the Recycle Bin?", pr.name.c_str());
                        if (ImGui::Selectable("Yes, delete it")) {
                            menuAction = 2;
                            menuIndex = i;
                        }
                        if (ImGui::Selectable("No, keep it")) confirmDelete_ = false;
                    }
                    ImGui::Separator();
                    if (ImGui::Selectable("Show in folder")) {
                        const std::wstring args = L"/select,\"" + pr.path + L"\"";
                        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
                    }
                    ImGui::EndPopup();
                }
            }
            const float rw = ImGui::GetItemRectSize().x;
            const float ty = std::floor(rp.y + (rowH - 4.0f * s - ImGui::GetFontSize()) * 0.5f);
            float right = rp.x + rw - 6.0f * s;
            ImGui::PushFont(fontTiny());
            const char* badge = pr.user ? "USER" : "FACTORY";
            const ImVec2 bsz = ImGui::CalcTextSize(badge);
            dl->AddText(ImVec2(right - bsz.x, std::floor(rp.y + (rowH - 4.0f * s - bsz.y) * 0.5f)), pr.user ? accent() : col::textFaint, badge);
            right -= bsz.x + 10.0f * s;
            ImGui::PopFont();
            dl->PushClipRect(ImVec2(rp.x, rp.y), ImVec2(right, rp.y + rowH), true);
            dl->AddText(ImVec2(rp.x + 8.0f * s, ty), selected ? col::white : col::text, pr.name.c_str());
            if (!pr.tags.empty()) {
                const float nameW = ImGui::CalcTextSize(pr.name.c_str()).x;
                ImGui::PushFont(fontSmall());
                dl->AddText(ImVec2(rp.x + 8.0f * s + nameW + 12.0f * s, ty + 2.0f * s), col::textFaint, pr.tags.c_str());
                ImGui::PopFont();
            }
            dl->PopClipRect();
            ImGui::PopID();
        }
    }
    if (menuAction != 0 && menuIndex >= 0 && menuIndex < (int)list.size()) {
        const std::string oldName = list[(size_t)menuIndex].name;
        const bool wasSelected = sel_.user[cat] && oldName == sel_.name[cat];
        std::string err;
        const bool ok = menuAction == 1 ? presets_.rename(cat, menuIndex, renameBuf_, &err) : presets_.remove(cat, menuIndex, &err);
        if (!ok) notify(err);
        else if (menuAction == 1) {
            notify("Renamed \"" + oldName + "\" to \"" + renameBuf_ + "\".", 5.0);
            if (wasSelected) sel_.set(cat, renameBuf_, true);
        } else {
            notify("Moved \"" + oldName + "\" to the Recycle Bin.", 6.0);
        }
        refreshPresetState();
        hovered = pick = -1;   // indices changed with the rescan
    }
    if (shown == 0) {
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        if (list.empty()) {
            ImGui::TextColored(toVec4(col::textDim), "No %s presets found yet.", presetCatTitle(cat));
            ImGui::Dummy(ImVec2(0, 4.0f * s));
            ImGui::TextColored(toVec4(col::textFaint),
                               "Factory presets live in the \"presets\" folder next to gibAudio.exe. Your own are created with \"Save as...\" below.");
        } else {
            ImGui::TextColored(toVec4(col::textDim), "Nothing matches \"%s\".", presetFilter_);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Description of the hovered (or current) preset.
    const int show = hovered >= 0 ? hovered : (presetIndex_[cat] < (int)list.size() ? presetIndex_[cat] : -1);
    ImGui::BeginChild("##desc", ImVec2(0, ImGui::GetFontSize() * 4.4f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
    if (show >= 0) {
        const Preset& pr = list[(size_t)show];
        ImGui::PushFont(fontBold());
        ImGui::TextUnformatted(pr.name.c_str());
        ImGui::PopFont();
        if (!pr.author.empty()) {
            ImGui::SameLine();
            ImGui::PushFont(fontSmall());
            ImGui::TextColored(toVec4(col::textFaint), " by %s", pr.author.c_str());
            ImGui::PopFont();
        }
        ImGui::PushFont(fontSmall());
        ImGui::TextColored(toVec4(col::textDim), "%s", pr.description.empty() ? "No description." : pr.description.c_str());
        ImGui::PopFont();
    } else {
        ImGui::PushFont(fontSmall());
        ImGui::TextColored(toVec4(col::textFaint), "%s",
                           cat == kCatChain
                               ? "Hover a preset to read what it does. A chain preset sets every module except Input and keeps your learned noise profile."
                               : "Hover a preset to read what it does. A module preset only changes this module.");
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();

    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 1.0f * s));
    if (TextButton("Save current as...", Icon::Save, "Stores the current settings as one of your presets.")) {
        saveCat_ = cat;
        openSave_ = true;
        saveName_[0] = saveDesc_[0] = saveTags_[0] = '\0';
        saveError_.clear();
        ImGui::CloseCurrentPopup();
    }
    int nUser = 0;
    for (const auto& pr : list) nUser += pr.user ? 1 : 0;
    char count[64];
    std::snprintf(count, sizeof(count), "%d factory  ·  %d yours", (int)list.size() - nUser, nUser);
    ImGui::SameLine();
    ImGui::PushFont(fontSmall());
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(count).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(toVec4(col::textFaint), "%s", count);
    ImGui::PopFont();

    if (pick >= 0) {
        loadPreset(cat, pick);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
}

// ====================================================================================
// MODALS: save preset, reset all
// ====================================================================================

void App::modals() {
    const float s = S();
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 16.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, toVec4(col::modal));

    // ---- Save preset
    if (openSave_) {
        openSave_ = false;
        ImGui::OpenPopup("##savepreset");
    }
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(460.0f * s, 0));
    if (ImGui::BeginPopupModal("##savepreset", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        const int cat = std::clamp(saveCat_, 0, kNumPresetCats - 1);
        setAccent(cat == kCatChain ? col::accent : moduleColor(module));
        ImGui::PushFont(fontTitle());
        ImGui::Text("Save %s preset", presetCatTitle(cat));
        ImGui::PopFont();
        ImGui::PushFont(fontSmall());
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        ImGui::TextColored(toVec4(col::textDim), "%s",
                           cat == kCatChain ? "Stores every module except Input. Your learned noise profile is not part of a preset."
                                            : "Stores only this module's settings.");
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        bool enter = false;
        Caption("NAME");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        enter |= ImGui::InputTextWithHint("##name", "e.g. Late night stream", saveName_, sizeof(saveName_), ImGuiInputTextFlags_EnterReturnsTrue);
        Caption("DESCRIPTION");
        ImGui::SetNextItemWidth(-1);
        enter |= ImGui::InputTextWithHint("##desc", "What it's for, in a sentence (shown in the browser)", saveDesc_, sizeof(saveDesc_),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
        Caption("TAGS");
        ImGui::SetNextItemWidth(-1);
        enter |= ImGui::InputTextWithHint("##tags", "comma separated, e.g. streaming, deep voice", saveTags_, sizeof(saveTags_),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        const bool exists = saveName_[0] && presets_.find(cat, saveName_, true) >= 0 && presets_.list(cat)[(size_t)presets_.find(cat, saveName_, true)].user;
        ImGui::PushFont(fontSmall());
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        if (!saveError_.empty()) ImGui::TextColored(toVec4(col::closed), "%s", saveError_.c_str());
        else if (exists) ImGui::TextColored(toVec4(col::warm), "You already have a preset with this name: saving replaces it.");
        else ImGui::TextColored(toVec4(col::textFaint), "Saved to %%APPDATA%%\\gibAudio\\presets\\%s\\", presetCatName(cat));
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        const float bw = 110.0f * s;
        ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 2 * bw - 8.0f * s);
        if (TextButton("Cancel", Icon::None, nullptr, bw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::SameLine(0, 8.0f * s);
        ImGui::BeginDisabled(saveName_[0] == '\0');
        if (TextButton(exists ? "Replace" : "Save", Icon::Save, nullptr, bw, true) || (enter && saveName_[0])) {
            if (savePreset(cat, saveName_, saveDesc_, saveTags_, &saveError_)) ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    // ---- Reset all
    if (openResetAll_) {
        openResetAll_ = false;
        ImGui::OpenPopup("##resetall");
    }
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(430.0f * s, 0));
    if (ImGui::BeginPopupModal("##resetall", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        setAccent(col::closed);
        ImGui::PushFont(fontTitle());
        ImGui::TextUnformatted("Reset everything?");
        ImGui::PopFont();
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        ImGui::TextColored(toVec4(col::textDim), "%s",
                           "All modules go back to their default settings. Your input channel and learned noise profile are kept.\n\n"
                           "You can bring everything back with Undo (Ctrl+Z).");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 8.0f * s));
        const float bw = 120.0f * s;
        ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 2 * bw - 8.0f * s);
        if (TextButton("Cancel", Icon::None, nullptr, bw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::SameLine(0, 8.0f * s);
        if (TextButton("Reset all", Icon::Reset, nullptr, bw, true)) {
            resetAll();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    settingsModal();
    onboardingModal();
    setAccent(col::accent);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

// ====================================================================================
// SETTINGS:  look (UI style) | window & tray | startup
// ====================================================================================

namespace {
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"gibAudio";

std::wstring startupCommand() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return std::wstring(L"\"") + exe + L"\" --autostart";
}
std::wstring readRunValue() {
    wchar_t buf[1024] = {};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS) return {};
    return buf;
}
} // namespace

bool App::startupEnabled() { return !readRunValue().empty(); }

bool App::setStartupEnabled(bool on) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LSTATUS r;
    if (on) {
        const std::wstring cmd = startupCommand();
        r = RegSetValueExW(k, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, kRunValue);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

void App::refreshStartupPath() {
    const std::wstring cur = readRunValue();
    if (!cur.empty() && cur != startupCommand()) setStartupEnabled(true);
}

void App::setTrayHintShown() {
    trayHintShown_ = true;
    markDirty();
}

void App::toggleBypass() {
    beginAction();
    p.bypassAll = !p.bypassAll;
    commit();
    endAction(p.bypassAll ? "Bypass on" : "Bypass off");
}

void App::backgroundTick(float dt) {
    time_ += dt;
    if (apoMode_) apoTick();
    pollLearn();
    pbTick();
    if (dirty_ && opt_.persist && time_ - dirtyAt_ > 2.0) save();
}

static void drawNotice(const std::string& text, double left) {
    const float s = ImGui::GetIO().FontGlobalScale * 1.0f;
    (void)s;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ImGui::GetFontSize() / 15.0f;
    const float w = std::min(620.0f * sc, vp->WorkSize.x - 40.0f * sc);
    ImGui::PushFont(fontSmall());
    const ImVec2 ts = ImGui::CalcTextSize(text.c_str(), nullptr, false, w - 28.0f * sc);
    const float h = ts.y + 20.0f * sc;
    const ImVec2 a(std::floor(vp->WorkPos.x + (vp->WorkSize.x - w) * 0.5f), std::floor(vp->WorkPos.y + vp->WorkSize.y - 60.0f * sc - h));
    const int alpha = (int)(255.0 * std::clamp(left / 0.6, 0.0, 1.0));
    dl->AddRectFilled(ImVec2(a.x, a.y + 3.0f * sc), ImVec2(a.x + w, a.y + h + 3.0f * sc), shade(alpha / 3), 8.0f * sc);
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), withAlpha(col::panel2, alpha), 8.0f * sc);
    dl->AddRect(a, ImVec2(a.x + w, a.y + h), withAlpha(col::accent, alpha), 8.0f * sc, 0, 1.5f * sc);
    dl->AddText(nullptr, 0.0f, ImVec2(a.x + 14.0f * sc, a.y + 10.0f * sc), withAlpha(col::text, alpha), text.c_str(), nullptr, w - 28.0f * sc);
    ImGui::PopFont();
}

void App::settingsModal() {
    if (time_ < noticeUntil_ && !notice_.empty()) drawNotice(notice_, noticeUntil_ - time_);
    const float s = S();
    if (openSettings_) {
        openSettings_ = false;
        startupOn_ = startupEnabled() ? 1 : 0;
        ImGui::OpenPopup("##settings");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(700.0f * s, 0));
    if (!ImGui::BeginPopupModal("##settings", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
        return;
    setAccent(col::accent);
    bool changed = false;
    const float colW = ImGui::GetContentRegionAvail().x;
    auto heading = [&](const char* t) {
        ImGui::Dummy(ImVec2(0, 6.0f * s));
        ImGui::PushFont(fontSmallBold());
        ImGui::TextColored(toVec4(accent()), "%s", t);
        ImGui::PopFont();
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, a.y), ImVec2(a.x + colW, a.y), col::border);
        ImGui::Dummy(ImVec2(0, 4.0f * s));
    };
    auto note = [&](const char* t) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + colW);
        ImGui::PushFont(fontSmall());
        ImGui::TextColored(toVec4(col::textDim), "%s", t);
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
    };
    const float toggleW = 330.0f * s;
    auto option = [&](const char* label, int32_t* v, const char* tip, const char* hint) {
        const bool c = Toggle(label, v, tip, toggleW);
        if (hint) {
            ImGui::SameLine(0, 14.0f * s);
            ImGui::AlignTextToFramePadding();
            ImGui::PushFont(fontSmall());
            ImGui::TextColored(toVec4(col::textFaint), "%s", hint);
            ImGui::PopFont();
        }
        return c;
    };

    ImGui::PushFont(fontTitle());
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();

    // ---- look
    heading("LOOK");
    note("Pick the style you like. It changes only how gibAudio looks; your sound is untouched.");
    ImGui::Dummy(ImVec2(0, 2.0f * s));
    const int n = uiStyleCount();
    const float cardW = std::floor((colW - 8.0f * s * 2) / 3.0f), cardH = 76.0f * s;
    for (int i = 0; i < n; ++i) {
        if (i % 3) ImGui::SameLine(0, 8.0f * s);
        ImGui::PushID(i);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const bool sel = uiStyle() == i;
        if (ImGui::InvisibleButton("##style", ImVec2(cardW, cardH)) && !sel) {
            setUiStyle(i);
            changed = true;
        }
        const bool hov = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 b(a.x + cardW, a.y + cardH);
        dl->AddRectFilled(a, b, sel ? withAlpha(col::accent, 40) : hov ? col::panel3 : col::panel2, 6.0f * s);
        dl->AddRect(a, b, sel ? col::accent : col::border, 6.0f * s, 0, sel ? 2.0f * s : 1.0f);
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(a.x + 10.0f * s, a.y + 8.0f * s), sel ? col::accent : col::text, uiStyleName(i));
        ImGui::PopFont();
        ImGui::PushFont(fontSmall());
        dl->AddText(nullptr, 0.0f, ImVec2(a.x + 10.0f * s, a.y + 30.0f * s), col::textDim, uiStyleDescription(i), nullptr, cardW - 20.0f * s);
        ImGui::PopFont();
        if (sel) DrawIcon(dl, Icon::Check, ImVec2(b.x - 16.0f * s, a.y + 16.0f * s), 14.0f * s, col::accent);
        ImGui::PopID();
    }
    // LAYOUT (PREVIEW): the layout concepts, in the free slot of the last row when there is one
    if (n % 3) ImGui::SameLine(0, 8.0f * s);
    changed |= Layouts::settingsUi(*this, n % 3 ? cardW : colW, cardH);

    // ---- window
    heading("WINDOW");
    // Changing either one shows the short "still running in the tray" note once more.
    if (option("Close to tray", &closeToTray_,
               "The close button hides gibAudio to the notification area (next to the clock) instead of quitting.\n"
               "Quit from the tray icon's menu.", "the X button keeps gibAudio running")) {
        changed = true;
        trayHintShown_ = false;
    }
    if (option("Minimize to tray", &minimizeToTray_, "Minimizing hides the window from the taskbar; the tray icon brings it back.", nullptr)) {
        changed = true;
        trayHintShown_ = false;
    }
    changed |= option("Always on top", &alwaysOnTop_, "Keep the gibAudio window above other windows.", nullptr);

    // ---- startup
    heading("STARTUP");
    if (option("Start with Windows", &startupOn_, "Start gibAudio automatically when you sign in to Windows.", nullptr)) {
        if (!setStartupEnabled(startupOn_ != 0)) startupOn_ = startupEnabled() ? 1 : 0;
    }
    ImGui::BeginDisabled(!startupOn_);
    changed |= option("Start hidden in the tray", &startHidden_, "When started with Windows, stay in the tray instead of opening the window.", nullptr);
    ImGui::EndDisabled();
    note(apoMode_ ? "Your mic is processed by the system-wide APO: that keeps working even when gibAudio is closed. "
                    "gibAudio only needs to run to change settings or to LISTEN."
                  : "In this mode the sound is processed inside gibAudio, so it has to be running (the tray is enough) "
                    "for your mic to be processed.");

    // ---- app icon (trying the concepts: window, taskbar and tray switch live)
    heading("APP ICON");
    {
        const float ts = std::floor(40.0f * s), pad = 5.0f * s;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (int i = 0; i < (int)std::size(kIconConcepts); ++i) {
            if (i) ImGui::SameLine(0, 8.0f * s);
            const ImVec2 c0 = ImGui::GetCursorScreenPos();
            ImGui::PushID(i);
            const bool sel = appIcon_ == i + 1 || (appIcon_ == 0 && i + 1 == kDefaultIconConcept);
            if (ImGui::InvisibleButton("icon", ImVec2(ts + 2 * pad, ts + 2 * pad))) {
                appIcon_ = i + 1;
                changed = true;
            }
            const bool hov = ImGui::IsItemHovered();
            if (sel || hov)
                dl->AddRect(c0, ImVec2(c0.x + ts + 2 * pad, c0.y + ts + 2 * pad), sel ? col::accent : col::textFaint, 6.0f * s, 0, sel ? 2.0f * s : 1.0f * s);
            if (ImTextureID t = resourceImage(kResIconConcept + i + 1))
                dl->AddImage(t, ImVec2(c0.x + pad, c0.y + pad), ImVec2(c0.x + pad + ts, c0.y + pad + ts));
            if (hov)
                ImGui::SetTooltip("%d  %s%s\n%s", i + 1, kIconConcepts[i].name, i + 1 == kDefaultIconConcept ? "  (default)" : "",
                                  kIconConcepts[i].desc);
            ImGui::PopID();
        }
        note("The window, taskbar and tray icon change right away. The exe and Start menu always show the default (5).");
    }

    // ---- setup
    heading("SETUP");
    if (TextButton("Run setup again", Icon::Bolt, "The first-run wizard: pick your mic (and playback device), install, pick a starting sound.")) {
        ImGui::CloseCurrentPopup();
        openOnboarding();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(toVec4(col::textFaint), "gibAudio " GIB_VERSION_LABEL);

    ImGui::Dummy(ImVec2(0, 10.0f * s));
    const float bw = 120.0f * s;
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - bw);
    if (TextButton("Done", Icon::None, nullptr, bw, true) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (changed) markDirty();
    ImGui::EndPopup();
}

// ====================================================================================
// CHAIN STRIP + MODULE HEADER
// ====================================================================================

void App::chainStrip(float h) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float arrowW = 16.0f * s;
    const float w = std::floor((ImGui::GetContentRegionAvail().x - arrowW * ((float)kNumModules - 1)) / (float)kNumModules);
    h -= 3.0f * s;   // room for the drop shadow
    int32_t* power[kNumModules];
    for (int m = 0; m < kNumModules; ++m) power[m] = modulePower(p, m);
    const bool idle = shared_->tel.idle.load(std::memory_order_relaxed) != 0;
    const HistoryEntry last = histCount() ? histAt(histCount() - 1) : HistoryEntry{};

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    for (int m = 0; m < kNumModules; ++m) {
        const ImVec2 pos(origin.x + (float)m * (w + arrowW), origin.y);
        const ImU32 mc = moduleColor(m);
        if (m) DrawIcon(dl, Icon::Next, ImVec2(pos.x - arrowW * 0.5f, pos.y + h * 0.5f), 13.0f * s, col::iconDim);
        ImGui::SetCursorScreenPos(pos);
        ImGui::PushID(m);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##card", ImVec2(w, h))) {
            module = m;
            markDirty();
        }
        const bool hov = ImGui::IsItemHovered();
        const bool sel = module == m;
        const bool on = (!power[m] || *power[m]) && !p.bypassAll;
        const bool sleeping = idle && m >= kModAi && m <= kModColor && on;
        if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", kModules[m].summary);

        const ImRect r(pos, ImVec2(pos.x + w, pos.y + h));
        {
            ChromeState cst;
            cst.accent = mc;
            cst.selected = sel;
            cst.hovered = hov;
            cst.on = on;
            DrawChrome(dl, r, Chrome::ChainCard, cst);
        }

        const float tx = pos.x + 38.0f * s;
        ImGui::PushFont(fontBold());
        dl->AddText(ImVec2(tx, pos.y + 10.0f * s), on ? (sel ? col::white : col::text) : col::textDim, kModules[m].name);
        ImGui::PopFont();

        // Status line
        char info[64] = "";
        ImU32 infoCol = col::textDim;
        switch (m) {
        case kModInput: std::snprintf(info, sizeof(info), "%s", p.input.channelMode == 0 ? "Mono L" : p.input.channelMode == 1 ? "Mono R" : "L + R"); break;
        case kModDenoise:
            if (learning()) {
                std::snprintf(info, sizeof(info), "learning %.0f %%", learnProgress() * 100.0f);
                infoCol = mc;
            } else std::snprintf(info, sizeof(info), "%s", p.denoise.learned ? "profile learned" : "no profile yet");
            break;
        case kModGate: {
            const bool open = last.flags & 1;
            std::snprintf(info, sizeof(info), "%s", open ? "OPEN" : "CLOSED");
            infoCol = open ? col::open : col::closed;
            break;
        }
        case kModAi: {
            const float v = shared_->tel.aiVoice.load(std::memory_order_relaxed);
            const float rd = shared_->tel.aiReductionDb.load(std::memory_order_relaxed);
            std::snprintf(info, sizeof(info), "%.1f dB · +30 ms", rd);
            if (v > 0.5f) infoCol = mc;
            break;
        }
        case kModEq: {
            int nb = 0;
            for (auto& b : p.eq.bands) nb += b.enabled;
            std::snprintf(info, sizeof(info), "%d band%s", nb, nb == 1 ? "" : "s");
            break;
        }
        case kModComp:
            std::snprintf(info, sizeof(info), "%+.1f dB", std::fabs(last.compGrDb) < 0.05f ? 0.0f : last.compGrDb);
            if (last.compGrDb < -0.5f) infoCol = col::warm;
            else if (last.compGrDb > 0.5f) infoCol = col::boost;
            break;
        case kModColor:
            std::snprintf(info, sizeof(info), "%d band%s · %s", p.sat.numBands, p.sat.numBands == 1 ? "" : "s",
                          p.sat.oversampling == 0 ? "1x" : p.sat.oversampling == 1 ? "2x" : "4x");
            break;
        case kModOutput: std::snprintf(info, sizeof(info), "%+.1f dB", p.output.gainDb); break;
        }
        if (sleeping) {
            std::snprintf(info, sizeof(info), "sleeping");
            infoCol = col::textFaint;
        }
        if (!on) {
            std::snprintf(info, sizeof(info), "bypassed");
            infoCol = col::textFaint;
        }
        ImGui::PushFont(fontSmall());
        dl->AddText(ImVec2(tx, pos.y + 31.0f * s), infoCol, info);
        ImGui::PopFont();
        ImGui::PushFont(fontTiny());
        char cpu[16];
        std::snprintf(cpu, sizeof(cpu), "%.2f%%", shared_->tel.moduleLoad[m].load(std::memory_order_relaxed) * 100.0f);
        const ImVec2 cs = ImGui::CalcTextSize(cpu);
        dl->AddText(ImVec2(pos.x + w - cs.x - 8.0f * s, pos.y + h - cs.y - 6.0f * s), col::textFaint, cpu);
        ImGui::PopFont();

        const float ps = 22.0f * s;
        const ImVec2 pp(pos.x + 9.0f * s, std::floor(pos.y + (h - ps) * 0.5f + 1.0f * s));
        if (power[m]) {
            ImGui::SetCursorScreenPos(pp);
            if (PowerButton("pwr", power[m], ps, mc)) commit();
        } else {
            // Input / Output are always on: a lit dot instead of a switch.
            const ImVec2 c(pp.x + ps * 0.5f, pp.y + ps * 0.5f);
            dl->AddCircleFilled(c, 8.0f * s, withAlpha(mc, 40), 20);
            dl->AddCircleFilled(c, 4.0f * s, mc, 16);
        }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2((float)kNumModules * w + ((float)kNumModules - 1) * arrowW, h));
}

void App::moduleHeader(float h) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ModuleInfo& info = kModules[module];
    const ImU32 ac = moduleColor(module);
    int32_t* power[kNumModules];
    for (int m = 0; m < kNumModules; ++m) power[m] = modulePower(p, m);
    const float bs = std::floor(26.0f * s);
    const float cy = std::floor(p0.y + (h - bs) * 0.5f);
    float x = p0.x;
    ImGui::PushID(module);

    if (power[module]) {
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        if (PowerButton("pwr", power[module], bs, ac)) commit();
    } else {
        const ImVec2 c(x + bs * 0.5f, cy + bs * 0.5f);
        dl->AddCircleFilled(c, 9.0f * s, withAlpha(ac, 40), 20);
        dl->AddCircleFilled(c, 4.5f * s, ac, 16);
    }
    x += bs + 10.0f * s;
    const bool on = !power[module] || *power[module];
    ImGui::PushFont(fontTitle());
    dl->AddText(ImVec2(x, std::floor(p0.y + (h - ImGui::GetFontSize()) * 0.5f - 1.0f * s)), on ? ac : col::textDim, info.title);
    x += ImGui::CalcTextSize(info.title).x + 14.0f * s;
    ImGui::PopFont();

    // Right side: [presets] | [reset] [?]
    const int cat = presetCatForModule(module);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, (bs - ImGui::GetFontSize()) * 0.5f));
    float right = p0.x + w;
    IconButtonStyle st;
    st.size = bs;
    st.framed = false;
    right -= bs;
    ImGui::SetCursorScreenPos(ImVec2(right, cy));
    IconButton("##help", Icon::Help, info.help, st);
    st.framed = true;
    right -= bs + 6.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(right, cy));
    char tip[96];
    std::snprintf(tip, sizeof(tip), "Reset %s to its default settings (can be undone)%s", info.title,
                  module == kModDenoise ? ". The learned noise profile is kept." : "");
    if (IconButton("##reset", Icon::Reset, tip, st)) resetModule(module);
    if (cat >= 0) {
        right -= 12.0f * s;
        vSeparator(dl, right, p0.y + 9.0f * s, p0.y + h - 9.0f * s);
        const float nameW = std::clamp(w * 0.24f, 170.0f * s, 300.0f * s);
        const float browserW = nameW + 3 * bs + 12.0f * s;
        right -= 12.0f * s + browserW;
        ImGui::SetCursorScreenPos(ImVec2(right, cy));
        presetBrowser(cat, nameW);
        ImGui::PushFont(fontSmallBold());
        const float lw = ImGui::CalcTextSize("PRESET").x;
        right -= lw + 10.0f * s;
        dl->AddText(ImVec2(right, std::floor(p0.y + (h - ImGui::GetFontSize()) * 0.5f)), col::textDim, "PRESET");
        ImGui::PopFont();
    }
    ImGui::PopStyleVar();

    // One-line explanation in the space that's left.
    dl->PushClipRect(ImVec2(x, p0.y), ImVec2(right - 14.0f * s, p0.y + h), true);
    dl->AddText(ImVec2(x, std::floor(p0.y + (h - ImGui::GetFontSize()) * 0.5f)), col::textDim, info.summary);
    dl->PopClipRect();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(w, h));
}

} // namespace gib::ui
