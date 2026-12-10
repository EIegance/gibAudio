// GibAudio - application state and top-level UI.
#pragma once
#include "host/ApoClient.h"
#include "host/DemoSource.h"
#include "host/WasapiEngine.h"
#include "ui/History.h"
#include "ui/Presets.h"
#include "ui/Spectrum.h"
#include <imgui.h>
#include <memory>
#include <string>
#include <vector>

namespace gib::ui {

class App {
public:
    struct Options {
        bool demo = false;          // force the synthetic input
        bool persist = true;        // load/save settings
        int module = kModGate;      // initially selected module
        std::string overrides;      // "key = value" lines applied after loading (--set)
        bool learnAtStart = false;  // --learn: start a noise-profile capture right away (screenshots)
        std::string debugOpen;      // --ui-open (screenshots): chainpresets | presets | save | resetall | knobedit
        bool apo = false;           // --apo: control the installed APO instead of the local engine
    };

    void init(const Options& o);
    void frame(float dt);           // builds the whole UI for one frame
    void shutdown();
    void heartbeat(uint64_t nowMs) { shared_->uiHeartbeatMs.store(nowMs, std::memory_order_relaxed); }
    // --selftest: exercises undo/redo/reset/presets/value parsing without any input. Returns true if all checks pass.
    bool selfTest(const std::wstring& logPath);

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

private:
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
    void logo(ImVec2 pos, float h);

    std::unique_ptr<SharedState> sharedOwned_;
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
    int saveCat_ = -1;                          // category of the open "Save preset" dialog
    bool openSave_ = false, openResetAll_ = false;
    char saveName_[64] = "", saveDesc_[200] = "", saveTags_[96] = "";
    std::string saveError_;
};

// Module views (Views.cpp). Each fills the area under the module header.
void inputView(App& a);
void denoiseView(App& a);
void gateView(App& a);
void eqView(App& a);
void compView(App& a);
void colorView(App& a);
void outputView(App& a);

} // namespace gib::ui
