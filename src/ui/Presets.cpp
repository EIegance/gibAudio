#include "ui/Presets.h"
#include "engine/ParamsIO.h"
#include "engine/SharedState.h"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace gib::ui {

namespace {

namespace fs = std::filesystem;

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool startsWith(const std::string& s, const char* prefix) { return s.compare(0, std::strlen(prefix), prefix) == 0; }

// Keys a preset must never set (docs/PRESETS.md, "Never include").
bool forbiddenKey(const std::string& k) {
    return k == "bypass" || startsWith(k, "input.") || k == "denoise.learned" || startsWith(k, "denoise.floor");
}

// May a preset of this category set this key?
bool allowedKey(int cat, const std::string& k) {
    if (forbiddenKey(k)) return false;
    static const char* const modulePrefix[kNumPresetCats] = {nullptr, "denoise.", "gate.", "eq.", "comp.", "color.", "output."};
    if (cat == kCatChain) {
        for (int c = kCatDenoise; c < kNumPresetCats; ++c)
            if (startsWith(k, modulePrefix[c])) return true;
        return false;
    }
    return startsWith(k, modulePrefix[cat]);
}

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    const auto b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// "My: Preset?" -> "My_ Preset_" (characters Windows doesn't allow in file names).
std::wstring fileNameFor(const std::string& name) {
    std::wstring w = widen(trim(name));
    for (wchar_t& ch : w)
        if (ch < 32 || std::wcschr(L"\\/:*?\"<>|", ch)) ch = L'_';
    while (!w.empty() && (w.back() == L'.' || w.back() == L' ')) w.pop_back();
    return w;
}

bool lessNoCase(const std::string& a, const std::string& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                        [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
}

} // namespace

const char* presetCatName(int cat) {
    static const char* const names[kNumPresetCats] = {"chain", "denoise", "gate", "eq", "comp", "color", "output"};
    return cat >= 0 && cat < kNumPresetCats ? names[cat] : "";
}

const char* presetCatTitle(int cat) {
    static const char* const names[kNumPresetCats] = {"Chain", "Denoise", "Gate", "EQ", "Compressor", "Drive", "Output"};
    return cat >= 0 && cat < kNumPresetCats ? names[cat] : "";
}

int presetCatForModule(int module) {
    switch (module) {
    case kModDenoise: return kCatDenoise;
    case kModGate: return kCatGate;
    case kModEq: return kCatEq;
    case kModComp: return kCatComp;
    case kModColor: return kCatColor;
    case kModOutput: return kCatOutput;
    default: return -1;
    }
}

void resetModuleToDefault(VoiceParams& p, int module, bool keepLearnedProfile) {
    const VoiceParams d = defaultVoiceParams();
    switch (module) {
    case kModInput: p.input = d.input; break;
    case kModDenoise: {
        const DenoiseParams old = p.denoise;
        p.denoise = d.denoise;
        if (keepLearnedProfile) {
            p.denoise.learned = old.learned;
            std::memcpy(p.denoise.floorDb, old.floorDb, sizeof(old.floorDb));
        }
        break;
    }
    case kModGate: p.gate = d.gate; break;
    case kModAi: p.ai = d.ai; break;
    case kModEq: p.eq = d.eq; break;
    case kModComp: p.comp = d.comp; break;
    case kModColor: p.sat = d.sat; break;
    case kModOutput: p.output = d.output; break;
    default: break;
    }
}

bool moduleEquals(const VoiceParams& a, const VoiceParams& b, int module) {
    switch (module) {
    case kModInput: return std::memcmp(&a.input, &b.input, sizeof(a.input)) == 0;
    case kModDenoise: return std::memcmp(&a.denoise, &b.denoise, sizeof(a.denoise)) == 0;
    case kModGate: return std::memcmp(&a.gate, &b.gate, sizeof(a.gate)) == 0;
    case kModAi: return std::memcmp(&a.ai, &b.ai, sizeof(a.ai)) == 0;
    case kModEq: return std::memcmp(&a.eq, &b.eq, sizeof(a.eq)) == 0;
    case kModComp: return std::memcmp(&a.comp, &b.comp, sizeof(a.comp)) == 0;
    case kModColor: return std::memcmp(&a.sat, &b.sat, sizeof(a.sat)) == 0;
    case kModOutput: return std::memcmp(&a.output, &b.output, sizeof(a.output)) == 0;
    default: return true;
    }
}

void PresetLibrary::init() {
    wchar_t exe[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    std::wstring factory, user;
    if (n) factory = (fs::path(std::wstring(exe, n)).parent_path() / L"presets").wstring();
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) user = std::wstring(base) + L"\\gibAudio\\presets";
    CoTaskMemFree(base);
    init(factory, user);
}

void PresetLibrary::init(const std::wstring& factoryDir, const std::wstring& userDir) {
    factoryDir_ = factoryDir;
    userDir_ = userDir;
    rescan();
}

void PresetLibrary::rescan() {
    for (auto& l : lists_) l.clear();
    scanDir(factoryDir_, false);
    scanDir(userDir_, true);
    for (auto& l : lists_)   // factory first, then user; each by name
        std::stable_sort(l.begin(), l.end(), [](const Preset& a, const Preset& b) {
            if (a.user != b.user) return !a.user;
            return lessNoCase(a.name, b.name);
        });
}

// A missing or half-written folder is normal (first run, presets still being
// installed): everything here fails soft and just yields fewer presets.
void PresetLibrary::scanDir(const std::wstring& root, bool user) {
    if (root.empty()) return;
    std::error_code ec;
    for (int cat = 0; cat < kNumPresetCats; ++cat) {
        const fs::path dir = fs::path(root) / presetCatName(cat);
        fs::directory_iterator it(dir, ec), end;
        if (ec) {
            ec.clear();
            continue;
        }
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            const fs::path& path = it->path();
            std::wstring ext = path.extension().wstring();
            for (wchar_t& ch : ext) ch = (wchar_t)towlower(ch);
            if (ext != L".ini" || !it->is_regular_file(ec)) continue;
            std::ifstream f(path, std::ios::binary);
            if (!f) continue;
            std::stringstream ss;
            ss << f.rdbuf();
            Preset pr;
            pr.text = ss.str();
            if (pr.text.size() > 256 * 1024) continue;   // not a preset
            if (pr.text.compare(0, 3, "\xEF\xBB\xBF") == 0) pr.text.erase(0, 3);
            const auto kv = parseKeyValues(pr.text);
            auto get = [&](const char* k) {
                const auto f2 = kv.find(k);
                return f2 == kv.end() ? std::string() : f2->second;
            };
            pr.name = get("preset.name");
            if (pr.name.empty()) pr.name = narrow(path.stem().wstring());
            pr.description = get("preset.description");
            pr.tags = get("preset.tags");
            pr.author = get("preset.author");
            pr.path = path.wstring();
            pr.user = user;
            lists_[cat].push_back(std::move(pr));
        }
        ec.clear();
    }
}

int PresetLibrary::find(int cat, const std::string& name, bool user) const {
    if (cat < 0 || cat >= kNumPresetCats || name.empty()) return -1;
    const auto& l = lists_[cat];
    int other = -1;
    for (int i = 0; i < (int)l.size(); ++i) {
        if (l[i].name != name) continue;
        if (l[i].user == user) return i;
        other = i;
    }
    return other;
}

void PresetLibrary::apply(int cat, const Preset& preset, VoiceParams& p) {
    if (cat == kCatChain) {
        for (int m = kModDenoise; m < kNumModules; ++m)
            if (m != kModAi) resetModuleToDefault(p, m, true);   // AI Denoise is the user's choice, not part of a sound
    } else {
        for (int m = 0; m < kNumModules; ++m)
            if (presetCatForModule(m) == cat) resetModuleToDefault(p, m, true);
    }
    std::string filtered;
    for (const auto& [key, value] : parseKeyValues(preset.text))
        if (allowedKey(cat, key)) filtered += key + " = " + value + "\n";
    deserializeParams(filtered, p);
}

std::string PresetLibrary::serialize(int cat, const VoiceParams& p, const std::string& name, const std::string& description,
                                     const std::string& tags, const std::string& author) {
    auto oneLine = [](std::string s) {
        for (char& ch : s)
            if (ch == '\n' || ch == '\r') ch = ' ';
        return trim(s);
    };
    std::string out = "# gibAudio preset\n";
    out += "preset.name = " + oneLine(name) + "\n";
    out += std::string("preset.category = ") + presetCatName(cat) + "\n";
    out += "preset.description = " + oneLine(description) + "\n";
    out += "preset.tags = " + oneLine(tags) + "\n";
    out += "preset.author = " + oneLine(author) + "\n\n";
    std::istringstream in(serializeParams(p));
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (allowedKey(cat, trim(line.substr(0, eq)))) out += line + "\n";
    }
    return out;
}

bool PresetLibrary::save(int cat, const std::string& name, const std::string& description, const std::string& tags, const VoiceParams& p,
                         std::string* error) {
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    if (cat < 0 || cat >= kNumPresetCats) return fail("Unknown preset category.");
    const std::wstring file = fileNameFor(name);
    if (file.empty()) return fail("Give the preset a name.");
    if (userDir_.empty()) return fail("No user preset folder available.");
    std::error_code ec;
    const fs::path dir = fs::path(userDir_) / presetCatName(cat);
    fs::create_directories(dir, ec);
    if (ec) return fail("Could not create the preset folder.");
    const fs::path path = dir / (file + L".ini");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return fail("Could not write the preset file.");
        f << serialize(cat, p, name, description, tags, "User");
        if (!f) return fail("Could not write the preset file.");
    }
    rescan();
    return true;
}

bool PresetLibrary::remove(int cat, int index, std::string* error, bool recycle) {
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    if (cat < 0 || cat >= kNumPresetCats || index < 0 || index >= (int)lists_[cat].size()) return fail("No such preset.");
    const Preset& pr = lists_[cat][(size_t)index];
    if (!pr.user) return fail("Factory presets can't be deleted.");
    if (!recycle) {   // tests: delete outright
        std::error_code ec;
        if (!fs::remove(fs::path(pr.path), ec)) return fail("Could not delete the preset file.");
        rescan();
        return true;
    }
    std::wstring from = pr.path;
    from.push_back(L'\0');   // SHFileOperation wants a double-NUL-terminated list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) return fail("Could not move the preset to the Recycle Bin.");
    rescan();
    return true;
}

bool PresetLibrary::rename(int cat, int index, const std::string& newName, std::string* error) {
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    if (cat < 0 || cat >= kNumPresetCats || index < 0 || index >= (int)lists_[cat].size()) return fail("No such preset.");
    const Preset pr = lists_[cat][(size_t)index];
    if (!pr.user) return fail("Factory presets can't be renamed.");
    auto oneLine = [](std::string t) {
        for (char& ch : t)
            if (ch == '\n' || ch == '\r') ch = ' ';
        return trim(t);
    };
    const std::wstring file = fileNameFor(newName);
    if (file.empty()) return fail("Give the preset a name.");
    const fs::path to = fs::path(pr.path).parent_path() / (file + L".ini");
    std::error_code ec;
    const bool sameFile = fs::equivalent(to, fs::path(pr.path), ec);
    if (!sameFile && fs::exists(to, ec)) return fail("You already have a preset with that name.");
    // Rewrite preset.name in the text (add it if missing), keep everything else.
    std::istringstream in(pr.text);
    std::string line, out;
    bool done = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        std::string key = eq == std::string::npos ? std::string() : line.substr(0, eq);
        while (!key.empty() && std::isspace((unsigned char)key.back())) key.pop_back();
        while (!key.empty() && std::isspace((unsigned char)key.front())) key.erase(key.begin());
        if (key == "preset.name" && !done) {
            line = "preset.name = " + oneLine(newName);
            done = true;
        }
        out += line + "\n";
    }
    if (!done) out = "preset.name = " + oneLine(newName) + "\n" + out;
    const fs::path tmp = to.wstring() + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return fail("Could not write the preset file.");
        f << out;
        if (!f) return fail("Could not write the preset file.");
    }
    if (!MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fs::remove(tmp, ec);
        return fail("Could not write the preset file.");
    }
    if (!sameFile) fs::remove(fs::path(pr.path), ec);
    rescan();
    return true;
}

} // namespace gib::ui
