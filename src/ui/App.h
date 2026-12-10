// GibAudio - application state and top-level UI.
#pragma once
#include "host/DemoSource.h"
#include "host/WasapiEngine.h"
#include "ui/Spectrum.h"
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
    };

    void init(const Options& o);
    void frame(float dt);           // builds the whole UI for one frame
    void shutdown();
    void heartbeat(uint64_t nowMs) { shared_->uiHeartbeatMs.store(nowMs, std::memory_order_relaxed); }

    // ---- used by the views
    VoiceParams p;
    void commit();                  // push params to the audio thread (+ schedule save)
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

private:
    void pullTelemetry(float dt);
    void topBar();
    void chainStrip();
    void restartEngine();
    void refreshDevices();
    void load();
    void save();

    std::unique_ptr<SharedState> sharedOwned_;
    SharedState* shared_ = nullptr;
    std::unique_ptr<WasapiEngine> engine_;
    DemoSource demoSrc_;
    Options opt_;
    bool useDemo_ = false;
    std::vector<AudioDevice> inputs_, outputs_;
    std::wstring inId_, outId_;
    bool dirty_ = false;
    double dirtyAt_ = 0, time_ = 0;

    std::vector<HistoryEntry> hist_ = std::vector<HistoryEntry>(kHist);
    int histHead_ = 0, histCount_ = 0;
    uint64_t histFrom_ = 0;
    std::vector<HistoryEntry> pullBuf_ = std::vector<HistoryEntry>(8192);
    std::vector<float> scopeBuf_ = std::vector<float>(Spectrum::N);
    float inHoldT_ = 0, outHoldT_ = 0, rawHoldT_[2] = {0, 0};
};

// Module views (Views.cpp)
void inputView(App& a);
void denoiseView(App& a);
void gateView(App& a);
void eqView(App& a);
void compView(App& a);
void colorView(App& a);
void outputView(App& a);

} // namespace gib::ui
