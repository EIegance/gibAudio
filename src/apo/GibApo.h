// GibAudio - system-effect APO (audio processing object) inside audiodg.exe.
//  - On a capture endpoint (mic) it runs the voice chain: every app that records
//    from the mic hears the processed signal; no virtual cable needed.
//  - On a render endpoint (headphones, speakers) it runs the playback EQ
//    (PlaybackChain): a Peace / Equalizer APO replacement.
// Same CLSID for both; the mode follows the endpoint's data flow.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioenginebaseapo.h>
#include <audiomediatype.h>

#include "dsp/VoiceChain.h"
#include "engine/PlaybackShared.h"
#include "engine/SharedSection.h"

#include <atomic>
#include <string>

namespace gib {

// {9A7A9FF5-8578-4AB4-9608-59105AE95B23}
inline constexpr GUID kGibApoClsid = {0x9a7a9ff5, 0x8578, 0x4ab4, {0x96, 0x08, 0x59, 0x10, 0x5a, 0xe9, 0x5b, 0x23}};
inline constexpr wchar_t kGibApoClsidStr[] = L"{9A7A9FF5-8578-4AB4-9608-59105AE95B23}";
inline constexpr APO_FLAG kGibApoFlags = APO_FLAG(APO_FLAG_DEFAULT | APO_FLAG_INPLACE);

extern std::atomic<long> g_dllObjects;
// Appends a line to %ProgramData%\GibAudio\apo.log. Never call from APOProcess.
void apoLog(const wchar_t* fmt, ...);

// COM aggregation support: the audio engine creates APOs with an outer unknown.
// Same vtable layout as IUnknown.
struct INonDelegatingUnknown {
    virtual HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID riid, void** ppv) = 0;
    virtual ULONG STDMETHODCALLTYPE NonDelegatingAddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE NonDelegatingRelease() = 0;
};

class GibApo final : public IAudioProcessingObject,
                     public IAudioProcessingObjectRT,
                     public IAudioProcessingObjectConfiguration,
                     public IAudioSystemEffects2,
                     public INonDelegatingUnknown {
public:
    explicit GibApo(IUnknown* outer);
    ~GibApo();

    // IUnknown (delegates to the outer object when aggregated)
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override;
    STDMETHOD_(ULONG, AddRef)() override;
    STDMETHOD_(ULONG, Release)() override;

    // INonDelegatingUnknown (the object's own identity and ref count)
    HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE NonDelegatingAddRef() override;
    ULONG STDMETHODCALLTYPE NonDelegatingRelease() override;

    // IAudioProcessingObject
    STDMETHOD(Reset)() override;
    STDMETHOD(GetLatency)(HNSTIME* pTime) override;
    STDMETHOD(GetRegistrationProperties)(APO_REG_PROPERTIES** ppRegProps) override;
    STDMETHOD(Initialize)(UINT32 cbDataSize, BYTE* pbyData) override;
    STDMETHOD(IsInputFormatSupported)(IAudioMediaType* pOppositeFormat, IAudioMediaType* pRequestedInputFormat,
                                      IAudioMediaType** ppSupportedInputFormat) override;
    STDMETHOD(IsOutputFormatSupported)(IAudioMediaType* pOppositeFormat, IAudioMediaType* pRequestedOutputFormat,
                                       IAudioMediaType** ppSupportedOutputFormat) override;
    STDMETHOD(GetInputChannelCount)(UINT32* pu32ChannelCount) override;

    // IAudioProcessingObjectRT (real-time: no allocations, no locks, no blocking)
    STDMETHOD_(void, APOProcess)(UINT32 u32NumInputConnections, APO_CONNECTION_PROPERTY** ppInputConnections,
                                 UINT32 u32NumOutputConnections, APO_CONNECTION_PROPERTY** ppOutputConnections) override;
    STDMETHOD_(UINT32, CalcInputFrames)(UINT32 u32OutputFrameCount) override { return u32OutputFrameCount; }
    STDMETHOD_(UINT32, CalcOutputFrames)(UINT32 u32InputFrameCount) override { return u32InputFrameCount; }

    // IAudioProcessingObjectConfiguration
    STDMETHOD(LockForProcess)(UINT32 u32NumInputConnections, APO_CONNECTION_DESCRIPTOR** ppInputConnections,
                              UINT32 u32NumOutputConnections, APO_CONNECTION_DESCRIPTOR** ppOutputConnections) override;
    STDMETHOD(UnlockForProcess)() override;

    // IAudioSystemEffects2
    STDMETHOD(GetEffectsList)(LPGUID* ppEffectsIds, UINT* pcEffects, HANDLE Event) override;

private:
    HRESULT checkFormat(IAudioMediaType* opposite, IAudioMediaType* requested, IAudioMediaType** supported);
    void processPlayback(APO_CONNECTION_PROPERTY* ic, APO_CONNECTION_PROPERTY* oc);

    IUnknown* outer_ = nullptr;
    std::atomic<ULONG> ref_{1};
    bool initialized_ = false;
    bool locked_ = false;
    bool discoveryOnly_ = false;
    std::wstring endpoint_;
    SharedSection section_;
    uint64_t instanceId_ = 0;

    UINT32 channels_ = 2;
    UINT32 maxFrames_ = 0;
    float fs_ = 48000.0f;
    VoiceChain chain_;
    VoiceParams params_;
    uint32_t paramSeq_ = 0;

    // ---- playback mode (render endpoints)
    bool render_ = false;
    PlaybackSection pbSection_;
    PlaybackChain pb_;
    PlaybackParams pbParams_;
    uint32_t pbSeq_ = 0;
    bool pbSilent_ = true;           // last buffer was silent (filter state already cleared)
    double qpcToSec_ = 0.0;
};

} // namespace gib
