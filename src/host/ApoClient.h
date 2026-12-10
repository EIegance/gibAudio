// GibAudio - UI-side link to the system-wide APO running inside audiodg.exe.
#pragma once
#include "engine/SharedSection.h"
#include <cstdint>
#include <string>
#include <vector>

namespace gib {

struct ApoEndpoint {
    std::wstring guid;   // "{...}" lower-case
    std::wstring name;   // "Line (USB AUDIO  CODEC)"
    bool capture = true;
    std::wstring slot;   // "EFX", "SFX", "MFX", "LFX", "GFX"
};

// Endpoints whose FxProperties reference the GibAudio APO (reads HKLM, no elevation).
std::vector<ApoEndpoint> findApoEndpoints();

class ApoLink {
public:
    // Opens the APO's shared state for that endpoint. Fails while no app records from
    // the mic yet (the APO creates the section on first use): call again later.
    bool connect(const std::wstring& guid);
    void disconnect() { section_.close(); }
    bool connected() const { return section_.state() != nullptr; }
    SharedState* state() const { return section_.state(); }
    const std::wstring& guid() const { return guid_; }

    // True while the APO is processing audio (some app has the mic open).
    bool processing() const;

    // Write params to the APO (live) and, debounced, to the endpoint's .ini so they
    // survive reboots. Call every UI frame with the current params; cheap when unchanged.
    void publish(const VoiceParams& p);
    void flush();   // write the .ini now if dirty

    // While the UI is visible it records from the mic itself (shared mode, data
    // discarded) so the APO runs and meters/scopes work even if no other app is
    // recording. pump() drains that stream; call it every UI frame.
    void setMonitor(bool on);
    void pump();
    bool monitoring() const { return capture_ != nullptr; }

    ~ApoLink() { setMonitor(false); flush(); }

private:
    void* client_ = nullptr;    // IAudioClient*
    void* capture_ = nullptr;   // IAudioCaptureClient*
    SharedSection section_;
    std::wstring guid_;
    bool dirty_ = false;
    uint64_t dirtySinceMs_ = 0;
    uint32_t lastHash_ = 0;
    VoiceParams pending_;
};

} // namespace gib
