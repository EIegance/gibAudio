// Loads gibAudioApo.dll the way the audio engine does (COM class object ->
// IAudioProcessingObject -> Initialize -> format negotiation -> LockForProcess ->
// APOProcess) and checks the audio and the UI link. No installation needed.
#include "engine/SharedSection.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioenginebaseapo.h>
#include <audiomediatype.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>

#include <cmath>
#include <cstdio>
#include <vector>

using namespace gib;

static int g_fail = 0;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            ++g_fail;                                                                                                  \
            std::printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                                         \
            std::printf(__VA_ARGS__);                                                                                  \
            std::printf("\n");                                                                                         \
        }                                                                                                              \
    } while (0)

static const GUID kClsid = {0x9a7a9ff5, 0x8578, 0x4ab4, {0x96, 0x08, 0x59, 0x10, 0x5a, 0xe9, 0x5b, 0x23}};
#include "engine/PlaybackShared.h"
#include <propvarutil.h>
static const wchar_t* kEndpoint = L"{00000000-0000-0000-0000-000000000000}";

template <typename T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() { return p; }
};

// Stand-in for the audio engine's media type object.
class TestMediaType final : public IAudioMediaType {
public:
    explicit TestMediaType(const WAVEFORMATEXTENSIBLE& w) : w_(w) {}
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioMediaType)) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return ++ref_; }
    STDMETHOD_(ULONG, Release)() override {
        const ULONG r = --ref_;
        if (!r) delete this;
        return r;
    }
    STDMETHOD(IsCompressedFormat)(BOOL* c) override { *c = FALSE; return S_OK; }
    STDMETHOD(IsEqual)(IAudioMediaType*, DWORD* f) override { *f = 0; return S_FALSE; }
    STDMETHOD_(const WAVEFORMATEX*, GetAudioFormat)() override { return &w_.Format; }
    STDMETHOD(GetUncompressedAudioFormat)(UNCOMPRESSEDAUDIOFORMAT* u) override {
        u->guidFormatType = w_.SubFormat;
        u->dwSamplesPerFrame = w_.Format.nChannels;
        u->dwBytesPerSampleContainer = w_.Format.wBitsPerSample / 8;
        u->dwValidBitsPerSample = w_.Samples.wValidBitsPerSample;
        u->fFramesPerSecond = (float)w_.Format.nSamplesPerSec;
        u->dwChannelMask = w_.dwChannelMask;
        return S_OK;
    }

private:
    ULONG ref_ = 1;
    WAVEFORMATEXTENSIBLE w_;
};

static HRESULT makeType(int ch, int fs, bool isFloat, IAudioMediaType** out) {
    WAVEFORMATEXTENSIBLE w{};
    w.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    w.Format.nChannels = (WORD)ch;
    w.Format.nSamplesPerSec = (DWORD)fs;
    w.Format.wBitsPerSample = isFloat ? 32 : 16;
    w.Format.nBlockAlign = (WORD)(ch * w.Format.wBitsPerSample / 8);
    w.Format.nAvgBytesPerSec = w.Format.nBlockAlign * (DWORD)fs;
    w.Format.cbSize = sizeof(w) - sizeof(WAVEFORMATEX);
    w.Samples.wValidBitsPerSample = w.Format.wBitsPerSample;
    w.dwChannelMask = ch == 2 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : SPEAKER_FRONT_CENTER;
    w.SubFormat = isFloat ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
    *out = new TestMediaType(w);
    return S_OK;
}

// Endpoint property store with just PKEY_AudioEndpoint_GUID (what the engine passes in APOInitSystemEffects).
struct FakeProps : IPropertyStore {
    std::wstring guid;
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IPropertyStore)) {
            *ppv = this;
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return 2; }
    STDMETHOD_(ULONG, Release)() override { return 1; }
    STDMETHOD(GetCount)(DWORD* c) override { *c = 1; return S_OK; }
    STDMETHOD(GetAt)(DWORD, PROPERTYKEY*) override { return E_NOTIMPL; }
    STDMETHOD(GetValue)(REFPROPERTYKEY key, PROPVARIANT* v) override {
        static const PROPERTYKEY kGuid = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 4};
        PropVariantInit(v);
        if (key.fmtid != kGuid.fmtid || key.pid != kGuid.pid) return S_OK;
        v->vt = VT_LPWSTR;
        v->pwszVal = (LPWSTR)CoTaskMemAlloc((guid.size() + 1) * sizeof(wchar_t));
        wcscpy_s(v->pwszVal, guid.size() + 1, guid.c_str());
        return S_OK;
    }
    STDMETHOD(SetValue)(REFPROPERTYKEY, REFPROPVARIANT) override { return E_NOTIMPL; }
    STDMETHOD(Commit)() override { return E_NOTIMPL; }
};

// Any playback endpoint on this machine (read-only registry lookup), lower-case "{guid}".
static std::wstring someRenderEndpoint() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render", 0,
                      KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS)
        return {};
    wchar_t name[128];
    DWORD len = 128;
    std::wstring g;
    if (RegEnumKeyExW(k, 0, name, &len, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) g = name;
    RegCloseKey(k);
    for (auto& c : g) c = (wchar_t)towlower(c);
    return g;
}

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t dir[MAX_PATH];
    GetModuleFileNameW(nullptr, dir, MAX_PATH);
    *wcsrchr(dir, L'\\') = 0;
    const std::wstring dll = std::wstring(dir) + L"\\gibAudioApo.dll";
    HMODULE mod = LoadLibraryW(dll.c_str());
    if (!mod) {
        std::printf("cannot load %ls\n", dll.c_str());
        return 1;
    }
    using GetCO = HRESULT(__stdcall*)(REFCLSID, REFIID, void**);
    using CanUnload = HRESULT(__stdcall*)();
    auto getClassObject = (GetCO)GetProcAddress(mod, "DllGetClassObject");
    auto canUnload = (CanUnload)GetProcAddress(mod, "DllCanUnloadNow");
    CHECK(getClassObject && canUnload && GetProcAddress(mod, "DllRegisterServer"), "exports");

    {
        std::printf("COM object + registration properties\n");
        Com<IClassFactory> cf;
        CHECK(SUCCEEDED(getClassObject(kClsid, __uuidof(IClassFactory), (void**)&cf)), "class factory");
        Com<IAudioProcessingObject> apo;
        CHECK(SUCCEEDED(cf->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), (void**)&apo)), "instance");
        Com<IAudioProcessingObjectRT> rt;
        Com<IAudioProcessingObjectConfiguration> cfg;
        Com<IAudioSystemEffects2> fx2;
        CHECK(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioProcessingObjectRT), (void**)&rt)), "RT");
        CHECK(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration), (void**)&cfg)), "cfg");
        CHECK(SUCCEEDED(apo->QueryInterface(__uuidof(IAudioSystemEffects2), (void**)&fx2)), "sysfx2");
        {   // audiodg creates APOs aggregated: outer unknown + IID_IUnknown
            struct Outer : IUnknown {
                ULONG refs = 1;
                IUnknown* inner = nullptr;
                STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
                    if (riid == __uuidof(IUnknown)) { *ppv = this; AddRef(); return S_OK; }
                    return inner->QueryInterface(riid, ppv);   // inner is non-delegating
                }
                STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
                STDMETHOD_(ULONG, Release)() override { return --refs; }
            } outer;
            CHECK(cf->CreateInstance(&outer, __uuidof(IAudioProcessingObject), (void**)&outer.inner) == CLASS_E_NOAGGREGATION,
                  "aggregation needs IUnknown");
            CHECK(SUCCEEDED(cf->CreateInstance(&outer, __uuidof(IUnknown), (void**)&outer.inner)) && outer.inner, "aggregated create");
            if (outer.inner) {
                IAudioProcessingObject* a = nullptr;
                CHECK(SUCCEEDED(outer.QueryInterface(__uuidof(IAudioProcessingObject), (void**)&a)) && a, "QI through outer");
                const ULONG before = outer.refs;
                if (a) {
                    CHECK(outer.refs == before, "refs");
                    a->AddRef();   // delegates to the outer object
                    CHECK(outer.refs == before + 1, "inner AddRef delegates to outer");
                    a->Release();
                    a->Release();
                }
                outer.inner->Release();   // inner's own (non-delegating) reference
            }
        }
        APO_REG_PROPERTIES* reg = nullptr;
        CHECK(SUCCEEDED(apo->GetRegistrationProperties(&reg)) && reg && reg->clsid == kClsid, "reg props");
        CoTaskMemFree(reg);

        APOInitBaseStruct wrong{sizeof(APOInitBaseStruct), GUID_NULL};
        CHECK(apo->Initialize(sizeof(wrong), (BYTE*)&wrong) == APOERR_INVALID_APO_CLSID, "rejects wrong clsid");
        APOInitBaseStruct init{sizeof(APOInitBaseStruct), kClsid};
        CHECK(SUCCEEDED(apo->Initialize(sizeof(init), (BYTE*)&init)), "initialize");

        std::printf("format negotiation\n");
        Com<IAudioMediaType> f32, i16, sup, sup2;
        makeType(2, 48000, true, &f32);
        makeType(2, 48000, false, &i16);
        CHECK(apo->IsInputFormatSupported(nullptr, f32.p, &sup) == S_OK && sup.p == f32.p, "float accepted");
        HRESULT hr = apo->IsInputFormatSupported(nullptr, i16.p, &sup2);
        UNCOMPRESSEDAUDIOFORMAT uf{};
        CHECK(hr == S_FALSE && sup2.p && SUCCEEDED(sup2->GetUncompressedAudioFormat(&uf)) && uf.dwValidBitsPerSample == 32,
              "int16 -> float suggested (hr=0x%08lx)", (unsigned long)hr);

        std::printf("lock + process\n");
        constexpr UINT32 kFrames = 480;
        APO_CONNECTION_DESCRIPTOR din{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, kFrames, f32.p, APO_CONNECTION_DESCRIPTOR_SIGNATURE};
        APO_CONNECTION_DESCRIPTOR dout = din;
        APO_CONNECTION_DESCRIPTOR* pin = &din;
        APO_CONNECTION_DESCRIPTOR* pout = &dout;
        CHECK(SUCCEEDED(cfg->LockForProcess(1, &pin, 1, &pout)), "lock");

        // UI side: open the APO's shared section, turn everything off except +6 dB output.
        SharedSection ui;
        CHECK(ui.open(kEndpoint), "UI opens shared section");
        if (SharedState* s = ui.state()) {
            std::printf("  section %ls\n", ui.name().c_str());
            VoiceParams p = defaultVoiceParams();
            p.denoise.enabled = p.gate.enabled = p.eq.enabled = p.comp.enabled = p.sat.enabled = 0;
            p.output.gainDb = 6.0f;
            p.output.softClip = 0;
            s->params.write(p);
            s->uiHeartbeatMs.store(GetTickCount64());
        }

        std::vector<float> buf(kFrames * 2);
        double inSq = 0, outL = 0, outR = 0;
        uint64_t n = 0;
        bool finite = true;
        for (int blk = 0; blk < 200; ++blk) {
            for (UINT32 i = 0; i < kFrames; ++i) {
                const double t = (double)(blk * kFrames + i) / 48000.0;
                buf[i * 2] = (float)(0.1 * std::sin(2 * 3.14159265358979 * 440.0 * t));   // mic on left only
                buf[i * 2 + 1] = 0.0f;
            }
            if (blk >= 100)
                for (UINT32 i = 0; i < kFrames; ++i) inSq += (double)buf[i * 2] * buf[i * 2];
            APO_CONNECTION_PROPERTY pi{(UINT_PTR)buf.data(), kFrames, BUFFER_VALID, APO_CONNECTION_PROPERTY_SIGNATURE};
            APO_CONNECTION_PROPERTY po{(UINT_PTR)buf.data(), 0, BUFFER_INVALID, APO_CONNECTION_PROPERTY_SIGNATURE};
            APO_CONNECTION_PROPERTY* ppi = &pi;
            APO_CONNECTION_PROPERTY* ppo = &po;
            rt->APOProcess(1, &ppi, 1, &ppo);
            CHECK(po.u32ValidFrameCount == kFrames && po.u32BufferFlags == BUFFER_VALID, "output props");
            if (blk >= 100) {
                for (UINT32 i = 0; i < kFrames; ++i) {
                    finite &= std::isfinite(buf[i * 2]) && std::isfinite(buf[i * 2 + 1]);
                    outL += (double)buf[i * 2] * buf[i * 2];
                    outR += (double)buf[i * 2 + 1] * buf[i * 2 + 1];
                }
                n += kFrames;
            }
        }
        const double gL = 10 * std::log10(outL / inSq), gR = 10 * std::log10(outR / inSq);
        CHECK(finite, "finite output");
        CHECK(std::fabs(gL - 6.0) < 0.2 && std::fabs(gR - 6.0) < 0.2, "mono L->both at +6 dB: L %.2f R %.2f", gL, gR);
        if (SharedState* s = ui.state()) {
            CHECK(s->tel.sampleRate.load() == 48000, "telemetry sample rate");
            CHECK(s->apoChannels.load() == 2, "apo channels");
            CHECK(s->history.written.load() > 0, "history published while UI is alive");
            CHECK(s->apoBeatMs.load() != 0, "apo heartbeat");
        }

        std::printf("silent buffers\n");
        {
            APO_CONNECTION_PROPERTY pi{(UINT_PTR)buf.data(), kFrames, BUFFER_SILENT, APO_CONNECTION_PROPERTY_SIGNATURE};
            APO_CONNECTION_PROPERTY po{(UINT_PTR)buf.data(), 0, BUFFER_INVALID, APO_CONNECTION_PROPERTY_SIGNATURE};
            for (auto& v : buf) v = 1e9f;   // garbage: a silent buffer's contents are undefined
            APO_CONNECTION_PROPERTY* ppi = &pi;
            APO_CONNECTION_PROPERTY* ppo = &po;
            rt->APOProcess(1, &ppi, 1, &ppo);
            bool ok = po.u32BufferFlags == BUFFER_SILENT;
            if (!ok) {
                ok = true;
                for (auto v : buf) ok &= std::fabs(v) < 1.0f;
            }
            CHECK(ok, "silent input never leaks garbage");
        }
        CHECK(SUCCEEDED(cfg->UnlockForProcess()), "unlock");
    }
    if (const std::wstring rg = someRenderEndpoint(); !rg.empty()) {
        std::printf("playback mode (render endpoint %ls)\n", rg.c_str());
        Com<IClassFactory> cf;
        getClassObject(kClsid, __uuidof(IClassFactory), (void**)&cf);
        Com<IAudioProcessingObject> apo;
        CHECK(cf.p && SUCCEEDED(cf->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), (void**)&apo)), "instance");
        Com<IAudioProcessingObjectRT> rt;
        Com<IAudioProcessingObjectConfiguration> cfg;
        apo->QueryInterface(__uuidof(IAudioProcessingObjectRT), (void**)&rt);
        apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration), (void**)&cfg);
        FakeProps props;
        props.guid = rg;
        APOInitSystemEffects2 init{};
        init.APOInit = {sizeof(APOInitSystemEffects2), kClsid};
        init.pAPOEndpointProperties = &props;
        CHECK(SUCCEEDED(apo->Initialize(sizeof(init), (BYTE*)&init)), "initialize with endpoint properties");
        HNSTIME lat = -1;
        CHECK(SUCCEEDED(apo->GetLatency(&lat)) && lat == 0, "zero latency");

        constexpr UINT32 kFrames = 441;
        Com<IAudioMediaType> f32;
        makeType(2, 44100, true, &f32);
        APO_CONNECTION_DESCRIPTOR din{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, kFrames, f32.p, APO_CONNECTION_DESCRIPTOR_SIGNATURE};
        APO_CONNECTION_DESCRIPTOR dout = din;
        APO_CONNECTION_DESCRIPTOR* pin = &din;
        APO_CONNECTION_DESCRIPTOR* pout = &dout;
        CHECK(SUCCEEDED(cfg->LockForProcess(1, &pin, 1, &pout)), "lock");

        PlaybackSection ui;
        CHECK(ui.open(rg), "UI opens playback section");
        if (PlaybackShared* s = ui.state()) {
            PlaybackParams p = defaultPlaybackParams();
            p.swapLR = 1;          // L input must come out on R...
            p.preampDb = -6.0f;    // ...6 dB down
            p.clipGuard = 0;
            s->params.write(p);
        }
        std::vector<float> buf(kFrames * 2);
        double inSq = 0, outL = 0, outR = 0;
        for (int blk = 0; blk < 100; ++blk) {
            for (UINT32 i = 0; i < kFrames; ++i) {
                buf[i * 2] = (float)(0.2 * std::sin(2 * 3.14159265358979 * 1000.0 * (blk * kFrames + i) / 44100.0));
                buf[i * 2 + 1] = 0.0f;
                if (blk >= 50) inSq += (double)buf[i * 2] * buf[i * 2];
            }
            APO_CONNECTION_PROPERTY pi{(UINT_PTR)buf.data(), kFrames, BUFFER_VALID, APO_CONNECTION_PROPERTY_SIGNATURE};
            APO_CONNECTION_PROPERTY po{(UINT_PTR)buf.data(), 0, BUFFER_INVALID, APO_CONNECTION_PROPERTY_SIGNATURE};
            APO_CONNECTION_PROPERTY* ppi = &pi;
            APO_CONNECTION_PROPERTY* ppo = &po;
            rt->APOProcess(1, &ppi, 1, &ppo);
            if (blk >= 50)
                for (UINT32 i = 0; i < kFrames; ++i) {
                    outL += (double)buf[i * 2] * buf[i * 2];
                    outR += (double)buf[i * 2 + 1] * buf[i * 2 + 1];
                }
        }
        const double gR = 10 * std::log10(outR / inSq);
        CHECK(outL < inSq * 1e-9 && std::fabs(gR + 6.0) < 0.05, "swap + preamp: L %.3g, R %.2f dB", outL, gR);
        if (PlaybackShared* s = ui.state()) {
            CHECK(s->sampleRate.load() == 44100 && s->channels.load() == 2, "playback telemetry format");
            CHECK(s->apoBeatMs.load() != 0 && s->peakOutDb[1].load() > -30.0f, "playback telemetry levels");
        }
        CHECK(SUCCEEDED(cfg->UnlockForProcess()), "unlock");
    }
    CHECK(canUnload() == S_OK, "DllCanUnloadNow after release");
    std::printf(g_fail ? "\n%d FAILURES\n" : "\napo host test passed\n", g_fail);
    return g_fail ? 1 : 0;
}
