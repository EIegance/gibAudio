// GibAudio - standalone host: WASAPI capture -> VoiceChain -> WASAPI render.
//
// Capture uses IAudioClient3 low-latency shared mode when the driver supports a
// smaller period, otherwise the default shared-mode period. Output goes to any
// render device: pick a virtual input (Voicemeeter VAIO / VB-Cable) to feed apps,
// or your headphones to monitor. One MMCSS "Pro Audio" thread does everything.
#pragma once
#include "dsp/VoiceChain.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gib {

struct AudioDevice {
    std::wstring id;
    std::string name;   // UTF-8 for the UI
};

std::vector<AudioDevice> listAudioDevices(bool capture);
// Id of the default communications capture device (what an empty capture id opens).
std::wstring defaultCaptureId();
// Id of the default playback (console) device.
std::wstring defaultRenderId();

// Synthetic input used instead of a capture device (demo / screenshot mode).
class AudioSource {
public:
    virtual ~AudioSource() = default;
    virtual void prepare(double fs, int channels) = 0;
    virtual void read(float* interleaved, int frames) = 0;
};

struct EngineStatus {
    bool running = false;
    std::string error;
    std::string captureName, renderName;
    uint32_t sampleRate = 0;
    uint32_t inChannels = 0, outChannels = 0;
    float capturePeriodMs = 0, renderPeriodMs = 0;
    bool lowLatencyCapture = false;
    float estLatencyMs = 0;     // capture period + queued output + DSP latency
    uint64_t underruns = 0, overruns = 0, glitches = 0;
};

class WasapiEngine {
public:
    explicit WasapiEngine(SharedState* shared) : shared_(shared) {}
    ~WasapiEngine() { stop(); }

    // renderId empty = no output (process + visualize only).
    // demo != nullptr replaces the capture device with a synthetic source.
    void start(const std::wstring& captureId, const std::wstring& renderId, AudioSource* demo = nullptr);
    void stop();
    EngineStatus status() const;

private:
    void threadMain(std::wstring captureId, std::wstring renderId, AudioSource* demo);
    void fail(const std::string& e);

    SharedState* shared_;
    std::thread thread_;
    void* stopEvent_ = nullptr;

    mutable std::mutex mtx_;   // guards info_ (written at start/stop only)
    EngineStatus info_;
    std::atomic<bool> running_{false};
    std::atomic<float> latencyMs_{0};
    std::atomic<uint64_t> underruns_{0}, overruns_{0}, glitches_{0};
};

} // namespace gib
