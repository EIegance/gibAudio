#include "apo/GibApo.h"

#include <mmreg.h>
#include <propkeydef.h>
#include <propvarutil.h>

#include <cstring>
#include <new>

namespace gib {

std::atomic<long> g_dllObjects{0};

namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
constexpr GUID kFloatSubtype = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// PKEY_AudioEndpoint_GUID
constexpr PROPERTYKEY kPkeyEndpointGuid = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 4};

std::atomic<uint32_t> g_instanceCounter{0};

// Minimal IAudioMediaType for suggesting a float format during negotiation
// (the SDK's helper lib drags in ATL).
class FloatMediaType final : public IAudioMediaType {
public:
    explicit FloatMediaType(const UNCOMPRESSEDAUDIOFORMAT& f) : u_(f) {
        WAVEFORMATEX& w = wfx_.Format;
        w.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        w.nChannels = (WORD)f.dwSamplesPerFrame;
        w.nSamplesPerSec = (DWORD)f.fFramesPerSecond;
        w.wBitsPerSample = 32;
        w.nBlockAlign = (WORD)(w.nChannels * 4);
        w.nAvgBytesPerSec = w.nBlockAlign * w.nSamplesPerSec;
        w.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        wfx_.Samples.wValidBitsPerSample = 32;
        wfx_.dwChannelMask = f.dwChannelMask;
        wfx_.SubFormat = kFloatSubtype;
    }
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioMediaType)) {
            *ppv = static_cast<IAudioMediaType*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return ref_.fetch_add(1) + 1; }
    STDMETHOD_(ULONG, Release)() override {
        const ULONG r = ref_.fetch_sub(1) - 1;
        if (!r) delete this;
        return r;
    }
    STDMETHOD(IsCompressedFormat)(BOOL* c) override {
        if (!c) return E_POINTER;
        *c = FALSE;
        return S_OK;
    }
    STDMETHOD(IsEqual)(IAudioMediaType* other, DWORD* flags) override {
        if (!other || !flags) return E_POINTER;
        *flags = 0;
        UNCOMPRESSEDAUDIOFORMAT o{};
        if (FAILED(other->GetUncompressedAudioFormat(&o))) return S_FALSE;
        if (o.guidFormatType == u_.guidFormatType) *flags |= AUDIOMEDIATYPE_EQUAL_FORMAT_TYPES;
        if (std::memcmp(&o, &u_, sizeof(o)) == 0) *flags |= AUDIOMEDIATYPE_EQUAL_FORMAT_DATA | AUDIOMEDIATYPE_EQUAL_FORMAT_USER_DATA;
        return (*flags & AUDIOMEDIATYPE_EQUAL_FORMAT_DATA) ? S_OK : S_FALSE;
    }
    STDMETHOD_(const WAVEFORMATEX*, GetAudioFormat)() override { return &wfx_.Format; }
    STDMETHOD(GetUncompressedAudioFormat)(UNCOMPRESSEDAUDIOFORMAT* f) override {
        if (!f) return E_POINTER;
        *f = u_;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    UNCOMPRESSEDAUDIOFORMAT u_;
    WAVEFORMATEXTENSIBLE wfx_{};
};

bool isFloat32(const UNCOMPRESSEDAUDIOFORMAT& f) {
    return f.guidFormatType == kFloatSubtype && f.dwBytesPerSampleContainer == 4 && f.dwValidBitsPerSample == 32;
}

std::wstring endpointFromProps(IPropertyStore* props) {
    if (!props) return {};
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring id;
    if (SUCCEEDED(props->GetValue(kPkeyEndpointGuid, &v)) && v.vt == VT_LPWSTR && v.pwszVal) id = v.pwszVal;
    PropVariantClear(&v);
    return id;
}

} // namespace

GibApo::GibApo() {
    g_dllObjects.fetch_add(1);
    instanceId_ = ((uint64_t)GetCurrentProcessId() << 32) | (g_instanceCounter.fetch_add(1) + 1);
    params_ = defaultVoiceParams();
}

GibApo::~GibApo() { g_dllObjects.fetch_sub(1); }

// ---------------------------------------------------------------- IUnknown

STDMETHODIMP GibApo::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioProcessingObject))
        *ppv = static_cast<IAudioProcessingObject*>(this);
    else if (riid == __uuidof(IAudioProcessingObjectRT))
        *ppv = static_cast<IAudioProcessingObjectRT*>(this);
    else if (riid == __uuidof(IAudioProcessingObjectConfiguration))
        *ppv = static_cast<IAudioProcessingObjectConfiguration*>(this);
    else if (riid == __uuidof(IAudioSystemEffects) || riid == __uuidof(IAudioSystemEffects2))
        *ppv = static_cast<IAudioSystemEffects2*>(this);
    else {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) GibApo::AddRef() { return ref_.fetch_add(1) + 1; }

STDMETHODIMP_(ULONG) GibApo::Release() {
    const ULONG r = ref_.fetch_sub(1) - 1;
    if (r == 0) delete this;
    return r;
}

// ---------------------------------------------------------------- IAudioProcessingObject

STDMETHODIMP GibApo::Reset() { return S_OK; }

STDMETHODIMP GibApo::GetLatency(HNSTIME* pTime) {
    if (!pTime) return E_POINTER;
    *pTime = (HNSTIME)(chain_.latencySamples() / fs_ * 1.0e7);
    return S_OK;
}

STDMETHODIMP GibApo::GetRegistrationProperties(APO_REG_PROPERTIES** pp) {
    if (!pp) return E_POINTER;
    auto* r = static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES)));
    if (!r) return E_OUTOFMEMORY;
    std::memset(r, 0, sizeof(*r));
    r->clsid = kGibApoClsid;
    r->Flags = kGibApoFlags;
    wcscpy_s(r->szFriendlyName, L"GibAudio");
    wcscpy_s(r->szCopyrightInfo, L"GibAudio contributors, GPL-3.0");
    r->u32MajorVersion = 1;
    r->u32MinorVersion = 0;
    r->u32MinInputConnections = 1;
    r->u32MaxInputConnections = 1;
    r->u32MinOutputConnections = 1;
    r->u32MaxOutputConnections = 1;
    r->u32MaxInstances = 0xffffffff;
    r->u32NumAPOInterfaces = 1;
    r->iidAPOInterfaceList[0] = __uuidof(IAudioProcessingObject);
    *pp = r;
    return S_OK;
}

STDMETHODIMP GibApo::Initialize(UINT32 cbDataSize, BYTE* pbyData) {
    if (initialized_) return APOERR_ALREADY_INITIALIZED;
    if (cbDataSize && !pbyData) return E_POINTER;
    if (cbDataSize >= sizeof(APOInitBaseStruct)) {
        const auto* base = reinterpret_cast<const APOInitBaseStruct*>(pbyData);
        if (base->clsid != kGibApoClsid) return APOERR_INVALID_APO_CLSID;
    }
    // All the system-effects init structs (v1/v2/v3) have the endpoint property
    // store right after the base struct.
    if (cbDataSize >= sizeof(APOInitSystemEffects))
        endpoint_ = endpointFromProps(reinterpret_cast<const APOInitSystemEffects*>(pbyData)->pAPOEndpointProperties);
    if (cbDataSize == sizeof(APOInitSystemEffects2))
        discoveryOnly_ = reinterpret_cast<const APOInitSystemEffects2*>(pbyData)->InitializeForDiscoveryOnly != FALSE;
    if (endpoint_.empty()) endpoint_ = L"{00000000-0000-0000-0000-000000000000}";   // test hosts

    if (!discoveryOnly_) {
        if (section_.create(endpoint_)) {
            uint32_t seq = 0;
            section_.state()->params.readIfChanged(params_, seq);
        } else {
            loadParamsFile(endpointParamsPath(endpoint_), params_);   // run without a UI link
        }
    }
    initialized_ = true;
    return S_OK;
}

HRESULT GibApo::checkFormat(IAudioMediaType* opposite, IAudioMediaType* requested, IAudioMediaType** supported) {
    if (!requested || !supported) return E_POINTER;
    *supported = nullptr;
    UNCOMPRESSEDAUDIOFORMAT req{};
    if (FAILED(requested->GetUncompressedAudioFormat(&req))) return APOERR_FORMAT_NOT_SUPPORTED;

    UNCOMPRESSEDAUDIOFORMAT want = req;
    if (opposite) {   // input and output must match exactly
        UNCOMPRESSEDAUDIOFORMAT opp{};
        if (SUCCEEDED(opposite->GetUncompressedAudioFormat(&opp)) && isFloat32(opp)) {
            want.dwSamplesPerFrame = opp.dwSamplesPerFrame;
            want.fFramesPerSecond = opp.fFramesPerSecond;
            want.dwChannelMask = opp.dwChannelMask;
        }
    }
    want.guidFormatType = kFloatSubtype;
    want.dwBytesPerSampleContainer = 4;
    want.dwValidBitsPerSample = 32;
    if (want.dwSamplesPerFrame < 1 || want.dwSamplesPerFrame > 32 || want.fFramesPerSecond < 8000.0f ||
        want.fFramesPerSecond > 384000.0f)
        return APOERR_FORMAT_NOT_SUPPORTED;

    if (isFloat32(req) && req.dwSamplesPerFrame == want.dwSamplesPerFrame && req.fFramesPerSecond == want.fFramesPerSecond) {
        requested->AddRef();
        *supported = requested;
        return S_OK;
    }
    *supported = new (std::nothrow) FloatMediaType(want);
    return *supported ? S_FALSE : E_OUTOFMEMORY;
}

STDMETHODIMP GibApo::IsInputFormatSupported(IAudioMediaType* opposite, IAudioMediaType* requested,
                                            IAudioMediaType** supported) {
    return checkFormat(opposite, requested, supported);
}

STDMETHODIMP GibApo::IsOutputFormatSupported(IAudioMediaType* opposite, IAudioMediaType* requested,
                                             IAudioMediaType** supported) {
    return checkFormat(opposite, requested, supported);
}

STDMETHODIMP GibApo::GetInputChannelCount(UINT32* p) {
    if (!p) return E_POINTER;
    *p = channels_;
    return S_OK;
}

// ---------------------------------------------------------------- configuration

STDMETHODIMP GibApo::LockForProcess(UINT32 nIn, APO_CONNECTION_DESCRIPTOR** in, UINT32 nOut, APO_CONNECTION_DESCRIPTOR** out) {
    if (!initialized_) return APOERR_NOT_INITIALIZED;
    if (locked_) return APOERR_APO_LOCKED;
    if (nIn != 1 || nOut != 1 || !in || !out || !in[0] || !out[0]) return APOERR_NUM_CONNECTIONS_INVALID;
    UNCOMPRESSEDAUDIOFORMAT fi{}, fo{};
    if (!in[0]->pFormat || !out[0]->pFormat || FAILED(in[0]->pFormat->GetUncompressedAudioFormat(&fi)) ||
        FAILED(out[0]->pFormat->GetUncompressedAudioFormat(&fo)))
        return APOERR_INVALID_CONNECTION_FORMAT;
    if (!isFloat32(fi) || !isFloat32(fo) || fi.dwSamplesPerFrame != fo.dwSamplesPerFrame ||
        fi.fFramesPerSecond != fo.fFramesPerSecond)
        return APOERR_INVALID_CONNECTION_FORMAT;

    channels_ = fi.dwSamplesPerFrame;
    fs_ = fi.fFramesPerSecond;
    maxFrames_ = in[0]->u32MaxFrameCount;
    chain_.prepare(fs_);   // allocates: fine here, not in APOProcess
    if (SharedState* s = section_.state()) {
        paramSeq_ = 0;
        s->params.readIfChanged(params_, paramSeq_);
        chain_.syncControl(*s);
        s->apoChannels.store(channels_, std::memory_order_relaxed);
        s->apoMaxFrames.store(maxFrames_, std::memory_order_relaxed);
    }
    chain_.setParams(params_);
    locked_ = true;
    return S_OK;
}

STDMETHODIMP GibApo::UnlockForProcess() {
    if (!locked_) return APOERR_ALREADY_UNLOCKED;
    locked_ = false;
    return S_OK;
}

// ---------------------------------------------------------------- processing

STDMETHODIMP_(void) GibApo::APOProcess(UINT32 nIn, APO_CONNECTION_PROPERTY** in, UINT32 nOut, APO_CONNECTION_PROPERTY** out) {
    if (nIn < 1 || nOut < 1) return;
    APO_CONNECTION_PROPERTY* ic = in[0];
    APO_CONNECTION_PROPERTY* oc = out[0];
    const UINT32 frames = ic->u32ValidFrameCount;
    float* src = reinterpret_cast<float*>(ic->pBuffer);
    float* dst = reinterpret_cast<float*>(oc->pBuffer);
    const int ch = (int)channels_;

    SharedState* tel = nullptr;
    if (SharedState* s = section_.state()) {
        if (s->params.readIfChanged(params_, paramSeq_)) chain_.setParams(params_);
        // One instance (the "owner") drives telemetry and noise learning; another
        // takes over if the owner stops processing for half a second.
        const uint64_t now = GetTickCount64();
        s->apoBeatMs.store(now, std::memory_order_relaxed);
        uint64_t owner = s->telOwner.load(std::memory_order_relaxed);
        if (owner != instanceId_ && now - s->telOwnerBeatMs.load(std::memory_order_relaxed) > 500)
            s->telOwner.compare_exchange_strong(owner, instanceId_);
        if (s->telOwner.load(std::memory_order_relaxed) == instanceId_) {
            s->telOwnerBeatMs.store(now, std::memory_order_relaxed);
            s->tel.sampleRate.store((uint32_t)fs_, std::memory_order_relaxed);
            s->tel.latencyMs.store(1000.0f * chain_.latencySamples() / fs_, std::memory_order_relaxed);
            chain_.serviceControl(*s);
            if (now - s->uiHeartbeatMs.load(std::memory_order_relaxed) < 1000) tel = s;
        } else {
            chain_.syncControl(*s);
        }
    }

    if (ic->u32BufferFlags == BUFFER_SILENT || !src) {
        if (chain_.idle() || !dst) {   // nothing ringing out: stay silent cheaply
            oc->u32ValidFrameCount = frames;
            oc->u32BufferFlags = BUFFER_SILENT;
            return;
        }
        std::memset(dst, 0, (size_t)frames * ch * sizeof(float));   // silent buffers aren't guaranteed zeroed
        chain_.process(dst, ch, dst, ch, (int)frames, tel);
    } else {
        chain_.process(src, ch, dst, ch, (int)frames, tel);
    }
    oc->u32ValidFrameCount = frames;
    oc->u32BufferFlags = BUFFER_VALID;
}

// ---------------------------------------------------------------- IAudioSystemEffects2

STDMETHODIMP GibApo::GetEffectsList(LPGUID* ppEffectsIds, UINT* pcEffects, HANDLE) {
    if (!ppEffectsIds || !pcEffects) return E_POINTER;
    *ppEffectsIds = nullptr;
    *pcEffects = 0;
    return S_OK;
}

} // namespace gib
