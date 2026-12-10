// GibAudio APO - COM server entry points and self-registration.
#include "apo/GibApo.h"

#include <new>
#include <string>

using namespace gib;

static HMODULE g_module = nullptr;
static std::atomic<long> g_locks{0};

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}

namespace {

class ClassFactory final : public IClassFactory {
public:
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return 2; }    // static instance
    STDMETHOD_(ULONG, Release)() override { return 1; }
    STDMETHOD(CreateInstance)(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        // Aggregation (how audiodg creates APOs) must ask for IUnknown.
        if (outer && riid != __uuidof(IUnknown)) return CLASS_E_NOAGGREGATION;
        auto* apo = new (std::nothrow) GibApo(outer);
        if (!apo) return E_OUTOFMEMORY;
        const HRESULT hr = apo->NonDelegatingQueryInterface(riid, ppv);
        apo->NonDelegatingRelease();
        return hr;
    }
    STDMETHOD(LockServer)(BOOL lock) override {
        lock ? g_locks.fetch_add(1) : g_locks.fetch_sub(1);
        return S_OK;
    }
};

ClassFactory g_factory;

LSTATUS setStr(HKEY key, const wchar_t* name, const std::wstring& v) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), DWORD((v.size() + 1) * sizeof(wchar_t)));
}
LSTATUS setDword(HKEY key, const wchar_t* name, DWORD v) {
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
}

const std::wstring kClsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kGibApoClsidStr;
const std::wstring kApoKey = std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + kGibApoClsidStr;

} // namespace

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    wchar_t c[64], i[64];
    StringFromGUID2(clsid, c, 64);
    StringFromGUID2(riid, i, 64);
    apoLog(L"DllGetClassObject %ls %ls", c, i);
    if (clsid != kGibApoClsid) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
}

extern "C" HRESULT __stdcall DllCanUnloadNow() {
    return g_dllObjects.load() == 0 && g_locks.load() == 0 ? S_OK : S_FALSE;
}

extern "C" HRESULT __stdcall DllRegisterServer() {
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(g_module, path, MAX_PATH)) return HRESULT_FROM_WIN32(GetLastError());

    HKEY k = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, (kClsidKey + L"\\InprocServer32").c_str(), 0, nullptr, 0,
                                 KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
    if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    setStr(k, nullptr, path);
    setStr(k, L"ThreadingModel", L"Both");
    RegCloseKey(k);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kClsidKey.c_str(), 0, KEY_WRITE | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
        setStr(k, nullptr, L"GibAudio APO");
        RegCloseKey(k);
    }

    st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kApoKey.c_str(), 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
    if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    wchar_t iid[64];
    StringFromGUID2(__uuidof(IAudioProcessingObject), iid, 64);
    setStr(k, L"FriendlyName", L"GibAudio");
    setStr(k, L"Copyright", L"GibAudio contributors, GPL-3.0");
    setDword(k, L"MajorVersion", 1);
    setDword(k, L"MinorVersion", 0);
    setDword(k, L"Flags", (DWORD)kGibApoFlags);
    setDword(k, L"MinInputConnections", 1);
    setDword(k, L"MaxInputConnections", 1);
    setDword(k, L"MinOutputConnections", 1);
    setDword(k, L"MaxOutputConnections", 1);
    setDword(k, L"MaxInstances", 0xffffffff);
    setDword(k, L"NumAPOInterfaces", 1);
    setStr(k, L"APOInterface0", iid);
    RegCloseKey(k);
    return S_OK;
}

extern "C" HRESULT __stdcall DllUnregisterServer() {
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kApoKey.c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidKey.c_str());
    return S_OK;
}
