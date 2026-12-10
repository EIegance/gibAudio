// gibAudio - AI noise removal (RNNoise, Xiph): a small recurrent neural network trained to
// tell voice from noise. Stronger than the learned-profile Denoiser on changing noise
// (keyboards, fans that change pitch, traffic, a TV), and it needs no learning step.
//
// It sits right after the gate. While the gate is fully closed nothing gets through anyway,
// so frames that contain no open-gate audio skip the network (the expensive part) and only
// a delay line runs: the network costs CPU only while you talk.
//
// RNNoise works on 10 ms frames at 48 kHz; other rates are resampled around it. The stage
// adds a fixed ~30 ms of latency while enabled: 10 ms to collect a frame, 10 ms of window
// overlap and 10 ms of look-ahead (the network judges each frame with the next one in view).
#pragma once
#include "dsp/Params.h"
#include "dsp/Resampler.h"

#include <vector>

struct DenoiseState;

namespace gib {

class AiDenoiser {
public:
    static constexpr int kFrame = 480;   // RNNoise frame at 48 kHz

    AiDenoiser() = default;
    ~AiDenoiser();
    AiDenoiser(const AiDenoiser&) = delete;
    AiDenoiser& operator=(const AiDenoiser&) = delete;

    // Allocates (the network state, buffers): call off the audio thread. maxBlock: the most
    // samples per process() call.
    void prepare(double fs, int maxBlock);
    void reset();
    void setParams(const AiDenoiseParams& p);
    // In place. awake = false while the gate is fully closed: a frame with no awake sample
    // skips the network.
    void process(float* x, int n, bool awake);

    bool enabled() const { return p_.enabled != 0; }
    int latencySamples() const { return enabled() ? latency_ : 0; }   // at the host rate
    float voiceProbability() const { return vad_; }   // the network's last voice estimate, 0..1
    float reductionDb() const { return redDb_; }     // last frame: output vs input level (<= 0)
    int networkFrames() const { return netFrames_; } // frames that ran the network (tests, CPU)
    int skippedFrames() const { return skipFrames_; }
    int underruns() const { return underruns_; }     // must stay 0 (tests)

private:
    void runFrame();

    AiDenoiseParams p_;
    double fs_ = 48000.0;
    DenoiseState* st_ = nullptr;
    Resampler toNet_, fromNet_;

    std::vector<float> tmp48_;                 // resampler output scratch (48 kHz)
    std::vector<float> tmpFs_;                 // resampler output scratch (host rate)
    float in48_[kFrame] = {};                  // frame being collected
    int in48n_ = 0;
    float prev48_[kFrame] = {};                // the previous input frame
    float prev2_[kFrame] = {};                 // the one before (the bypass output: same delay as the network)
    float net48_[kFrame] = {};
    bool frameAwake_ = false, lastNet_ = false;

    std::vector<float> fifo_;                  // host-rate output ring
    int fifoR_ = 0, fifoN_ = 0;
    std::vector<float> dry_;                   // host-rate dry delay ring (latency_ long)
    int dryW_ = 0;
    int latency_ = 0, prefill_ = 0;

    float strength_ = 1.0f;                    // smoothed mix
    float vad_ = 0.0f, redDb_ = 0.0f;
    int netFrames_ = 0, skipFrames_ = 0, underruns_ = 0;
};

} // namespace gib
