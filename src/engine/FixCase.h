// gibAudio - folders created before the rename to "gibAudio" are still spelled "GibAudio" on
// disk (Windows keeps a name's case when it is reused). fixNameCase renames such a folder to
// the exact spelling of `path` (a case-only rename). Best effort: false if it is in use.
#pragma once
#include <windows.h>
#include <string>

namespace gib {

inline bool fixNameCase(const std::wstring& path) {
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileW(path.c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return true;   // not there: nothing to fix
    FindClose(f);
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring want = slash == std::wstring::npos ? path : path.substr(slash + 1);
    if (want == fd.cFileName) return true;
    const std::wstring actual = (slash == std::wstring::npos ? L"" : path.substr(0, slash + 1)) + fd.cFileName;
    return MoveFileW(actual.c_str(), path.c_str()) != FALSE;
}

} // namespace gib
