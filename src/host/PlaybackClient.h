// GibAudio - UI side of the playback EQ: which output devices exist, which have the
// GibAudio APO (or Equalizer APO) installed, and the live link to the APO.
#pragma once
#include "engine/PlaybackShared.h"
#include <string>
#include <vector>

namespace gib {

struct PlaybackEndpoint {
    std::wstring id;          // full MMDevice id "{0.0.0.00000000}.{guid}"
    std::wstring guid;        // "{guid}" lower-case
    std::string name;         // UTF-8, e.g. "Speakers (USB AUDIO  CODEC)"
    std::wstring gibSlot;     // "SFX"/"MFX"/... when the GibAudio APO is installed, else empty
    bool eapo = false;        // Equalizer APO is installed on this device
};

// Active playback devices (MMDevice enumeration + FxProperties from HKLM, no elevation).
std::vector<PlaybackEndpoint> listPlaybackEndpoints();

class PbLink {
public:
    // Opens the APO's playback section for that endpoint. Fails while the device
    // isn't playing yet (the APO creates the section on first use): call again later.
    bool connect(const std::wstring& guid);
    void disconnect() { section_.close(); }
    bool connected() const { return section_.state() != nullptr; }
    PlaybackShared* state() const { return section_.state(); }
    const std::wstring& guid() const { return guid_; }
    bool processing() const;   // the APO processed audio within the last second

    // Live to the APO when connected, and (debounced) to the endpoint's .ini, which
    // the APO loads at start. Call every UI frame; cheap when nothing changed.
    void setTarget(const std::wstring& guid);   // endpoint whose .ini gets written
    void publish(const PlaybackParams& p);
    void flush();

    ~PbLink() { flush(); }

private:
    PlaybackSection section_;
    std::wstring guid_;
    bool dirty_ = false;
    uint64_t dirtySinceMs_ = 0;
    uint32_t lastHash_ = 0;
    PlaybackParams pending_;
};

} // namespace gib
