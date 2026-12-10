// gibAudio - preset library: factory presets next to the exe, user presets in
// %APPDATA%\gibAudio\presets. File format and load semantics: docs/PRESETS.md.
#pragma once
#include "dsp/Params.h"
#include <string>
#include <vector>

namespace gib::ui {

enum PresetCat : int { kCatChain = 0, kCatDenoise, kCatGate, kCatEq, kCatComp, kCatColor, kCatOutput, kNumPresetCats };

const char* presetCatName(int cat);        // folder / preset.category value: "chain", "gate", ...
const char* presetCatTitle(int cat);       // for the UI: "Chain", "Gate", ...
int presetCatForModule(int module);        // ModuleId -> PresetCat, -1 for Input (no presets)

struct Preset {
    std::string name;          // preset.name, or the file name without .ini
    std::string description;   // preset.description
    std::string tags;          // preset.tags, comma separated
    std::string author;        // preset.author
    std::string text;          // the whole file
    std::wstring path;
    bool user = false;         // from %APPDATA% (true) or shipped with the app (false)
};

// Resets `module` (ModuleId) to defaultVoiceParams(). For Denoise the learned noise
// profile is kept when keepLearnedProfile is set: it describes the room, not a sound.
void resetModuleToDefault(VoiceParams& p, int module, bool keepLearnedProfile);
// Bytes of one module's parameters (for "is this preset still unmodified?" checks).
bool moduleEquals(const VoiceParams& a, const VoiceParams& b, int module);

class PresetLibrary {
public:
    // Uses <exe dir>\presets and %APPDATA%\gibAudio\presets and scans them.
    void init();
    // For tests: explicit folders.
    void init(const std::wstring& factoryDir, const std::wstring& userDir);
    void rescan();

    const std::vector<Preset>& list(int cat) const { return lists_[cat]; }
    // Index in list(cat) or -1. `user` picks between a user and a factory preset of the same name.
    int find(int cat, const std::string& name, bool user) const;

    // Applies a preset as docs/PRESETS.md specifies:
    //   module preset: reset that module to default, then apply its keys;
    //   chain preset:  reset every module except Input, keep the learned denoise profile, then apply.
    // Keys outside the category's allowed prefixes are ignored (so are input.*, bypass,
    // denoise.learned and denoise.floorN).
    static void apply(int cat, const Preset& preset, VoiceParams& p);
    // The text of a preset file for `p`: header keys + only this category's parameter keys.
    static std::string serialize(int cat, const VoiceParams& p, const std::string& name, const std::string& description,
                                 const std::string& tags, const std::string& author);
    // Writes <userDir>\<category>\<name>.ini (overwrites a user preset of the same name) and rescans.
    bool save(int cat, const std::string& name, const std::string& description, const std::string& tags, const VoiceParams& p,
              std::string* error = nullptr);

    // User presets only (factory ones are read-only). Both rescan, so indices change.
    // remove() moves the file to the Recycle Bin.
    bool remove(int cat, int index, std::string* error = nullptr, bool recycle = true);
    bool rename(int cat, int index, const std::string& newName, std::string* error = nullptr);
    const std::wstring& userDir() const { return userDir_; }
    const std::wstring& factoryDir() const { return factoryDir_; }

private:
    void scanDir(const std::wstring& root, bool user);
    std::wstring factoryDir_, userDir_;
    std::vector<Preset> lists_[kNumPresetCats];
};

} // namespace gib::ui
