// GibAudio - synthetic "mic" for demo/screenshot mode: voice on the left channel
// only, like an M-Track Solo or most single-input USB interfaces.
#pragma once
#include "dsp/TestSignal.h"
#include "host/WasapiEngine.h"

namespace gib {

class DemoSource : public AudioSource {
public:
    void prepare(double fs, int channels) override;
    void read(float* interleaved, int frames) override;

private:
    TestVoice voice_;
    int channels_ = 2;
};

} // namespace gib
