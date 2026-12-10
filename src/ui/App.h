// gibAudio - application state and top-level UI.
#pragma once
#include "host/ApoClient.h"
#include "host/DemoSource.h"
#include "host/MicProbe.h"
#include "host/PlaybackClient.h"
#include "host/WasapiEngine.h"
#include "ui/History.h"
#include "ui/Presets.h"
#include "ui/Spectrum.h"
#include <imgui.h>
#include <future>
#include <memory>
#include <string>
#include <vector>

struct ImRect;

namespace gib::ui {

class App;
void playbackPage(App& a, const ImRect& area);   // PlaybackView.cpp
void modeBarUi(App& a, struct ImDrawList* dl, const ImRect& bar);

class App {
public:
    struct Options {
        bool demo = false;          // force the synthetic input
        bool persist = true;        // load/save settings
        int style = -1;             // UI style index from --style (-1 = from settings)
        int module = kModGate;      // initially selected module
        std::string overrides;      // "key = value" lines applied after loading (--set)
        bool learnAtStart = false;  // --learn: start a noise-profile capture right away (screenshots)
        std::string debugOpen;      // --ui-open (screenshots): chainpresets | presets | save | resetall | knobedit | styles | band2
        bool apo = false;           // --apo: control the installed APO instead of the local engine
        int layout = -1;            // --layout N: experimental layout (0 = classic, 1-8 = concept N; -1 = from settings)
    };

    void init(const Options& o);
    void frame(float dt);           // builds the whole UI for one frame
    void shutdown();
    void heartbeat(uint64_t nowMs) { shared_->uiHeartbeatMs.store(nowMs, std::memory_order_relaxed); }
    // --selftest: exercises undo/redo/reset/presets/value parsing without any input. Returns true if all checks pass.
    bool selfTest(const std::wstring& logPath);

    // ---- app settings the window shell (main.cpp) acts on
    bool closeToTray() const { return closeToTray_ != 0; }
    bool minimizeToTray() const { return minimizeToTray_ != 0; }
    bool alwaysOnTop() const { return alwaysOnTop_ != 0; }
    bool startHidden() const { return startHidden_ != 0; }
    int appIcon() const { return appIcon_; }   // 0 = default, N = icon concept N (ICON 10 + N)
    bool trayHintShown() const { return trayHintShown_; }
    void setTrayHintShown();
    bool bypassed() const { return p.bypassAll != 0; }
    void toggleBypass();                        // one undo step
    void backgroundTick(float dt);              // while the window is hidden: keeps the APO link and saving alive
    void openSettings() { openSettings_ = true; }
    void openOnboarding() { openOnboarding_ = true; obStep_ = 0; }

    // Setup wizard: result of a gibAudioApoSetup dry run (Onboarding.cpp).
    struct ObDry {
        int code = -1;
        std::string text;
        std::string micReplaces, pbReplaces;   // effect already in the slot (needs --*-force)
        bool needUnsigned = false;
        bool allConfigured = false;            // every chosen device already has gibAudio
    };

    // "Start with Windows" (HKCU Run key). The entry starts gibAudio with --autostart.
    static bool startupEnabled();
    static bool setStartupEnabled(bool on);
    static void refreshStartupPath();           // entry exists but points at another exe: update it

    // ---------------------------------------------------------------- used by the views
    VoiceParams p;
    void commit();                  // push params to the audio thread (+ schedule save). Undo is automatic.
    SharedState& shared() { return *shared_; }
    float sampleRate() const;
    EngineStatus status;

    // Local copy of the per-sub-block history (oldest -> newest).
    static constexpr int kHist = 16384;
    int histCount() const { return histCount_; }
    const HistoryEntry& histAt(int i) const { return hist_[(histHead_ - histCount_ + i + kHist) % kHist]; }
    float entriesPerSecond() const { return sampleRate() / 32.0f; }

    Spectrum preSpec, postSpec;
    float inDb = -120, inHold = -120, outDb = -120, outHold = -120;
    float rawDb[2] = {-120, -120}, rawHold[2] = {-120, -120};
    float rawEnergy[2] = {0, 0};    // slow average for channel auto-detect
    int module = kModGate;
    int eqBand = 0, satBand = 0;
    // Screenshots: true on the frame where --ui-open <what> should open its popup.
    bool debugOpenNow(const char* what) const { return frameNo_ == 10 && opt_.debugOpen == what; }

    // ---- playback EQ page (PlaybackView.cpp)
    PlaybackParams pb = defaultPlaybackParams();
    int page = 0;                   // 0 = mic chain, 1 = playback EQ
    int pbBand = 0;
    int pbLayer = 0;                // playback page edits 0 = the base, 1 = the mode layer

    // Denoise noise-profile capture (the result is copied into p by frame()).
    void startLearn();
    bool learning() const { return learnPending_ != 0; }
    float learnProgress() const;
    void clearLearnedProfile();

    // ---------------------------------------------------------------- edit actions (each is one undo step)
    void undo();
    void redo();
    void resetModule(int m);
    void resetAll();
    void loadPreset(int cat, int index);
    void stepPreset(int cat, int dir);          // prev / next
    bool savePreset(int cat, const std::string& name, const std::string& description, const std::string& tags, std::string* error);
    const UndoHistory& history() const { return history_; }
    PresetLibrary& presets() { return presets_; }

    // ---- experimental layouts (Layouts.h; Settings > LAYOUT (PREVIEW), --layout N)
    int layout() const { return layout_; }
    void modulePanel(const ImRect& r);          // the selected module: frame, header, full view
    // Mini mode (Mini.cpp): the window shell follows these.
    int miniShape() const;                      // 0 normal window, 1 strip, 2 tile
    bool miniPinned() const;                    // topmost while mini
    bool takeMiniDrag();                        // true once: start moving the window
    // Session-only mute: the engine gets the output gain at -200 dB; p is untouched.
    bool muted() const { return muted_; }
    void setMuted(bool m);

private:
    friend struct Layouts;
    int32_t layout_ = 0;
    bool muted_ = false;
    VoiceParams engineParams() const;           // p, or p silenced while muted
    // ---- audio engine plumbing (App.cpp, "AUDIO ENGINE" section). Everything that
    // knows about WasapiEngine / devices lives there, behind these few functions.
    void engineInit();
    void engineShutdown();
    void restartEngine();
    void refreshDevices();
    void pullTelemetry(float dt);
    void deviceCombo(const char* id, bool capture, float width);

    // ---- settings
    void load();
    void save();
    void markDirty();

    // ---- undo plumbing
    EditState current() const;
    void setCurrent(const EditState& s);        // p/sel <- s, pushed to the audio thread
    void undoFrameBegin(bool newClick);
    void undoFrameEnd(bool held, bool wheel);
    void closeGesture();
    void beginAction();                         // call before an explicit edit (preset load, reset, ...)
    void endAction(const char* label);          // ...and after it: records exactly one step
    void refreshPresetState();
    void pollLearn();                           // copies a finished noise capture into p

    // ---- UI pieces
    void topBar(float height);
    void statusBar(float height);
    void chainStrip(float height);
    void moduleHeader(float height);
    void presetBrowser(int cat, float nameWidth);
    void presetPopup(int cat, float width);
    void modals();
    float logo(ImVec2 pos, float h);   // returns its width

    std::unique_ptr<SharedState> sharedOwned_;     // the local engine's state (in APO mode: the LISTEN pass-through)
    // UI-side stand-in while APO mode waits for the APO. Never the engine's state:
    // edits written there would run the whole chain a second time on the monitor.
    std::unique_ptr<SharedState> sharedApoWait_ = std::make_unique<SharedState>();
    SharedState* shared_ = nullptr;
    std::unique_ptr<WasapiEngine> engine_;
    DemoSource demoSrc_;
    Options opt_;
    bool useDemo_ = false;
    std::vector<AudioDevice> inputs_, outputs_;
    std::wstring inId_, outId_;

    // APO mode: control the system-wide APO on a mic instead of running WasapiEngine.
    void apoTick();
    void useShared(SharedState* s);
    bool apoMode_ = false;
    std::wstring apoGuid_;
    std::vector<ApoEndpoint> apoEps_;
    ApoLink apo_;
    double apoRetryT_ = 0.0;

    // Listening in APO mode: the local engine records the mic (Windows runs the APO on
    // that stream too, so it is already processed) and plays it unchanged, at
    // monGainDb_, on monOutId_. Empty id = monitoring off.
    bool monitoring() const { return apoMode_ && !monOutId_.empty(); }
    void pushMonitorParams();
    std::wstring monOutId_;
    float monGainDb_ = 0.0f;
    bool dirty_ = false;
    double dirtyAt_ = 0, time_ = 0;
    int frameNo_ = 0;

    std::vector<HistoryEntry> hist_ = std::vector<HistoryEntry>(kHist);
    int histHead_ = 0, histCount_ = 0;
    uint64_t histFrom_ = 0;
    std::vector<HistoryEntry> pullBuf_ = std::vector<HistoryEntry>(8192);
    std::vector<float> scopeBuf_ = std::vector<float>(Spectrum::N);
    float inHoldT_ = 0, outHoldT_ = 0, rawHoldT_[2] = {0, 0};
    uint32_t learnPending_ = 0;
    double learnT0_ = 0.0;      // when the pending request was (re)sent
    bool learnFailed_ = false;  // the last request timed out (no audio reached the engine)

    // undo
    UndoHistory history_;
    PresetSel sel_;
    EditState base_;               // state at the last step boundary
    EditState prev_;               // state at the end of the previous frame
    bool gestureOpen_ = false, gestureWheel_ = false;
    size_t gestureField_ = 0;      // byte offset of the parameter a wheel gesture is changing
    double gestureChangedAt_ = 0;

    // presets
    PresetLibrary presets_;
    bool presetModified_[kNumPresetCats] = {};
    int presetIndex_[kNumPresetCats] = {};      // index of sel_ in the library, -1 = none
    bool groupByTag_ = false;
    char presetFilter_[48] = "";
    char renameBuf_[64] = "";
    bool confirmDelete_ = false;
    int saveCat_ = -1;                          // category of the open "Save preset" dialog
    bool openSave_ = false, openResetAll_ = false, openSettings_ = false;
    int32_t closeToTray_ = 1, minimizeToTray_ = 0, alwaysOnTop_ = 0, startHidden_ = 1;
    int32_t appIcon_ = 0;
    bool trayHintShown_ = false;
    int32_t startupOn_ = 0;                     // mirror of the Run key while the settings window is open
    void settingsModal();

    // ---- first-run setup wizard (Onboarding.cpp)
    void onboardingModal();
    void obEnterStep(int step);
    void obApplyDevices(bool installed);
    bool openOnboarding_ = false, onboarded_ = false;
    int obStep_ = 0, obGoal_ = 0;              // goal: 0 mic, 1 mic + playback EQ, 2 try without installing
    std::vector<AudioDevice> obMics_;
    std::vector<PlaybackEndpoint> obOuts_;
    int obMic_ = -1, obOut_ = -1, obChannel_ = -1;
    bool obImportEq_ = true;
    MicProbe obProbe_;
    std::future<ObDry> obDry_;
    ObDry obDryRes_;
    bool obDryDone_ = false;
    void* obProc_ = nullptr;                   // elevated gibAudioApoSetup
    std::wstring obLog_;
    std::string obError_;
    double obT0_ = 0.0, obStartedAt_ = 0.0, obQuietT0_ = 0.0;
    int obQuietState_ = 0;                     // room measurement: 0 not yet, 1 measuring, 2 done
    float obMeasuredThr_ = -50.0f;
    std::wstring apoGuidFor(const std::wstring& captureId) const;   // APO on that mic ("" = default mic)? -> its guid
    std::string notice_;                        // short message shown at the bottom for a few seconds
    double noticeUntil_ = 0.0;
    void notify(const std::string& text, double seconds = 9.0);
    char saveName_[64] = "", saveDesc_[200] = "", saveTags_[96] = "";
    std::string saveError_;

    // ---- playback EQ (PlaybackView.cpp)
    friend void playbackPage(App& a, const ImRect& area);
    friend void modeBarUi(App& a, struct ImDrawList* dl, const ImRect& bar);
    struct PbPreset {
        std::string name, description, text;
        std::wstring path;
        bool user = false;
    };
    void pbTick();                                         // every frame (also while hidden)
    void pbScanPresets();
    void pbSelectDevice(const std::wstring& guid);         // loads that device's EQ; not an undo step
    void pbApply(const PlaybackParams& q, const std::string& presetName, bool user, const char* label);
    bool pbRunSetup(const std::wstring& args, const char* what);   // gibAudioApoSetup.exe, elevated
    PbLink pbLink_;
    std::vector<PlaybackEndpoint> pbDevs_;
    std::wstring pbGuid_;                                  // selected output device ("" = none)
    double pbScanT_ = -1e9, pbRetryT_ = 0.0;
    std::vector<PbPreset> pbPresets_;
    std::vector<PbPreset> pbModes_;                        // mode layer presets (Gaming, Music, ...)
    std::string pbModeName_;
    void pbApplyMode(const PbPreset* mode);                // nullptr = mode off
    std::string pbPresetName_;
    bool pbPresetUser_ = false;
    char pbSaveName_[64] = "";
    void* pbSetupProc_ = nullptr;
    std::wstring pbSetupLog_;
    std::string pbSetupWhat_;
    PlaybackParams pbSaved_;                               // last pb that was marked for saving
};

// What the modules are (App.cpp). modulePower: the module's on/off parameter, nullptr = always on.
int32_t* modulePower(VoiceParams& p, int module);
const char* moduleName(int module);      // chain strip: "GATE"
const char* moduleTitle(int module);     // header: "NOISE GATE"
const char* moduleSummary(int module);   // one line
const char* moduleHelp(int module);      // "?" tooltip

// Module views (Views.cpp). Each fills the area under the module header.
void inputView(App& a);
void denoiseView(App& a);
void aiView(App& a);
void gateView(App& a);
void eqView(App& a);
void compView(App& a);
void colorView(App& a);
void outputView(App& a);

} // namespace gib::ui
