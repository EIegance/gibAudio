// gibAudio - state shared between the playback APO (audiodg.exe) and the UI, in a
// named section "Global\GibAudioPb.<endpoint-guid>" (see SharedSection.h for the
// security model; same DACL, same Global -> Local fallback).
// Parameters persist as %ProgramData%\gibAudio\playback\<guid>.ini.
#pragma once
#include "dsp/Playback.h"
#include <atomic>
#include <cstring>
#include <string>

namespace gib {

struct PbParamBlock {
    std::atomic<uint32_t> seq{0};
    PlaybackParams params;

    void write(const PlaybackParams& p) {
        const uint32_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&params, &p, sizeof(p));
        seq.store(s + 2, std::memory_order_release);
    }
    bool readIfChanged(PlaybackParams& out, uint32_t& lastSeq) const {
        const uint32_t s1 = seq.load(std::memory_order_acquire);
        if (s1 == lastSeq || (s1 & 1)) return false;
        PlaybackParams tmp;
        std::memcpy(&tmp, &params, sizeof(tmp));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) != s1) return false;
        out = tmp;
        lastSeq = s1;
        return true;
    }
};

struct PlaybackShared {
    static constexpr uint32_t kMagic = 0x47494250;   // "GIBP" (bump on layout change)
    uint32_t magic = kMagic;
    uint32_t size = sizeof(PlaybackShared);

    PbParamBlock params;                              // UI writes, APO reads

    std::atomic<uint64_t> uiHeartbeatMs{0};           // UI alive (telemetry wanted)
    std::atomic<uint64_t> apoBeatMs{0};               // any instance processed audio
    std::atomic<uint64_t> owner{0}, ownerBeatMs{0};   // instance that publishes telemetry
    std::atomic<uint32_t> sampleRate{0}, channels{0}, maxFrames{0};
    std::atomic<float> peakInDb[kPbMaxCh]{};          // last block (owner instance)
    std::atomic<float> peakOutDb[kPbMaxCh]{};
    std::atomic<float> guardDb{0.0f};                 // clip guard reduction in the last block (<= 0)
    std::atomic<float> loadPct{0.0f};                 // DSP time / buffer time
};

std::wstring playbackParamsPath(const std::wstring& guid);   // ...\playback\<guid>.ini
bool loadPlaybackFile(const std::wstring& path, PlaybackParams& p);
bool savePlaybackFile(const std::wstring& path, const PlaybackParams& p);

// True if the endpoint GUID is a playback (render) device (reads HKLM MMDevices).
bool isRenderEndpoint(const std::wstring& guid);

class PlaybackSection {
public:
    PlaybackSection() = default;
    PlaybackSection(const PlaybackSection&) = delete;
    PlaybackSection& operator=(const PlaybackSection&) = delete;
    ~PlaybackSection() { close(); }

    bool create(const std::wstring& guid);   // APO side (fresh/incompatible -> init + params from .ini)
    bool open(const std::wstring& guid);     // UI side
    void close();

    PlaybackShared* state() const { return state_; }
    bool created() const { return created_; }
    const std::wstring& name() const { return name_; }

private:
    bool map(void* handle);
    void* handle_ = nullptr;
    PlaybackShared* state_ = nullptr;
    bool created_ = false;
    std::wstring name_;
};

} // namespace gib
