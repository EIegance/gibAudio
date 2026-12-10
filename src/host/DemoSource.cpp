#include "host/DemoSource.h"

namespace gib {

void DemoSource::prepare(double fs, int channels) {
    voice_.prepare(fs, -60.0f);
    channels_ = channels;
}

void DemoSource::read(float* out, int frames) {
    for (int i = 0; i < frames; ++i) {
        out[i * channels_] = voice_.next();
        for (int c = 1; c < channels_; ++c) out[i * channels_ + c] = 0.0f;
    }
}

} // namespace gib
