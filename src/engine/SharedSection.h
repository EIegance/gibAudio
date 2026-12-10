// GibAudio - SharedState in a named shared-memory section, shared between the
// APO (inside audiodg.exe, LocalService, session 0) and the UI (user session).
//
// The APO creates "Global\GibAudio.<endpoint-guid>" (services hold
// SeCreateGlobalPrivilege) with a DACL that lets interactive users map it; the UI
// opens it. Without that privilege (tests, a normal user) "Local\" is used.
// Parameters are persisted as %ProgramData%\GibAudio\endpoints\<guid>.ini: the UI
// writes it, the APO loads it when it creates a fresh section.
#pragma once
#include "engine/SharedState.h"
#include <string>

namespace gib {

std::wstring gibDataDir();                                  // %ProgramData%\GibAudio
// "{xxxxxxxx-...}" from a full MMDevice id ("{0.0.1.00000000}.{guid}") or a bare GUID.
std::wstring endpointGuid(const std::wstring& deviceIdOrGuid);
std::wstring endpointParamsPath(const std::wstring& guid);  // ...\endpoints\<guid>.ini

bool loadParamsFile(const std::wstring& path, VoiceParams& p);
bool saveParamsFile(const std::wstring& path, const VoiceParams& p);

class SharedSection {
public:
    SharedSection() = default;
    SharedSection(const SharedSection&) = delete;
    SharedSection& operator=(const SharedSection&) = delete;
    ~SharedSection() { close(); }

    // APO side: create or open. A fresh (or incompatible) section is initialized
    // and gets its params from the endpoint's .ini (else defaults).
    bool create(const std::wstring& guid);
    // UI side: open an existing section (Global first, then Local).
    bool open(const std::wstring& guid);
    void close();

    SharedState* state() const { return state_; }
    bool created() const { return created_; }   // this call initialized it
    const std::wstring& name() const { return name_; }

private:
    bool map(void* handle);
    void* handle_ = nullptr;
    SharedState* state_ = nullptr;
    bool created_ = false;
    std::wstring name_;
};

} // namespace gib
