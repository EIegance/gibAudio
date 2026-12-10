// GibAudio - live levels of several mics at once (setup wizard: "talk, and watch which
// bar moves"). One shared-mode capture stream per device, polled from the UI thread.
#pragma once
#include <string>
#include <vector>

namespace gib {

class MicProbe {
public:
    ~MicProbe() { close(); }
    void open(const std::vector<std::wstring>& deviceIds);   // replaces any open set
    void close();
    bool isOpen() const { return !mics_.empty(); }
    void pump(float dt);                                      // call every UI frame

    // Peak level (dBFS, with meter fall-off) of channel 0/1 of device i; -120 when silent
    // or if the device couldn't be opened.
    float levelDb(int i, int channel) const;
    // Slow per-channel energy (linear), for "which input is the mic on?".
    float energy(int i, int channel) const;
    bool opened(int i) const;

private:
    struct Mic {
        std::wstring id;
        void* client = nullptr;    // IAudioClient*
        void* capture = nullptr;   // IAudioCaptureClient*
        int channels = 0;
        bool isFloat = true;
        int bits = 32;
        float db[2] = {-120.0f, -120.0f};
        float energy[2] = {0.0f, 0.0f};
    };
    std::vector<Mic> mics_;
};

} // namespace gib
