// gibAudio - `--selftest <log>`: exercises the parts of the UI that can't be checked
// from a screenshot (undo/redo grouping, resets, preset load/save semantics, typed
// values) by driving the same code paths the mouse and keyboard would.
#include "engine/ParamsIO.h"
#include "ui/App.h"
#include "ui/Widgets.h"

#include <windows.h>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

namespace gib::ui {

bool App::selfTest(const std::wstring& logPath) {
    namespace fs = std::filesystem;
    std::ofstream log{fs::path(logPath)};
    int fails = 0, checks = 0;
    auto check = [&](bool ok, const std::string& what) {
        log << (ok ? "PASS  " : "FAIL  ") << what << "\n";
        ++checks;
        if (!ok) ++fails;
    };
    auto section = [&](const char* name) { log << "\n== " << name << "\n"; };
    auto same = [](const VoiceParams& x, const VoiceParams& y) { return std::memcmp(&x, &y, sizeof(x)) == 0; };
    // One simulated UI frame: `click` = a mouse button went down this frame, `held` =
    // a button is still down at the end of it, `wheel` = the wheel moved.
    auto frameSim = [&](bool click, bool held, bool wheel, const std::function<void()>& edit = nullptr, double dt = 1.0 / 60.0) {
        time_ += dt;
        undoFrameBegin(click);
        if (edit) {
            edit();
            commit();
        }
        undoFrameEnd(held, wheel);
    };
    auto idle = [&](double seconds) {
        for (int i = 0; i < (int)(seconds * 60.0); ++i) frameSim(false, false, false);
    };

    // ------------------------------------------------------------ typed values
    section("typed values");
    struct ParseCase {
        const char* text;
        Unit unit;
        float expect;
    };
    const ParseCase cases[] = {
        {"1.2k", Unit::Hz, 1200.0f},     {"1200 hz", Unit::Hz, 1200.0f}, {"1.2 kHz", Unit::Hz, 1200.0f}, {"80", Unit::Hz, 80.0f},
        {"-3 db", Unit::Db, -3.0f},      {"+6dB", Unit::DbSigned, 6.0f}, {"-22.5", Unit::Db, -22.5f},    {"50%", Unit::Percent, 0.5f},
        {"50", Unit::Percent, 0.5f},     {"100 %", Unit::Percent, 1.0f}, {"0.5 s", Unit::Ms, 500.0f},    {"120 ms", Unit::Ms, 120.0f},
        {"120", Unit::Ms, 120.0f},       {"4:1", Unit::Ratio, 4.0f},     {"2.5", Unit::Ratio, 2.5f},     {"1,5", Unit::Q, 1.5f},
        {"  0.707 ", Unit::Q, 0.707f},   {"-0.25", Unit::Bipolar, -0.25f},
    };
    for (const auto& c : cases) {
        float v = 0.0f;
        const bool ok = parseValue(c.text, c.unit, &v) && std::fabs(v - c.expect) < 1e-3f * std::max(1.0f, std::fabs(c.expect));
        check(ok, std::string("parse \"") + c.text + "\" -> " + std::to_string(c.expect) + (ok ? "" : "  (got " + std::to_string(v) + ")"));
    }
    {
        float v = 123.0f;
        check(!parseValue("abc", Unit::Db, &v) && v == 123.0f, "parse \"abc\" is rejected and leaves the value alone");
        check(!parseValue("", Unit::Hz, &v), "parse \"\" is rejected");
        char b[32];
        formatValue(b, sizeof(b), 1200.0f, Unit::Hz);
        check(std::string(b) == "1.20 kHz", std::string("format 1200 Hz -> ") + b);
        formatValue(b, sizeof(b), -22.0f, Unit::Db);
        check(std::string(b) == "-22.0 dB", std::string("format -22 dB -> ") + b);
        formatValue(b, sizeof(b), 0.5f, Unit::Percent);
        check(std::string(b) == "50 %", std::string("format 0.5 -> ") + b);
        formatValue(b, sizeof(b), 1500.0f, Unit::Ms);
        check(std::string(b) == "1.50 s", std::string("format 1500 ms -> ") + b);
        // What the value box shows must parse back to the same value.
        float back = 0.0f;
        formatValue(b, sizeof(b), 3.0f, Unit::Ratio);
        check(parseValue(b, Unit::Ratio, &back) && back == 3.0f, std::string("round trip ") + b);
        formatValue(b, sizeof(b), 0.25f, Unit::Percent);
        check(parseValue(b, Unit::Percent, &back) && std::fabs(back - 0.25f) < 1e-6f, std::string("round trip ") + b);
    }

    // ------------------------------------------------------------ undo / redo
    section("undo / redo");
    p = defaultVoiceParams();
    sel_ = PresetSel{};
    commit();
    history_.clear();
    base_ = prev_ = current();
    gestureOpen_ = false;
    const VoiceParams def = defaultVoiceParams();

    {   // a knob drag: many frames, one step
        const size_t n0 = history_.undoCount();
        frameSim(true, true, false);
        for (int i = 1; i <= 30; ++i) frameSim(false, true, false, [&] { p.gate.thresholdDb = -48.0f + (float)i; });
        check(history_.undoCount() == n0, "no step is recorded while the mouse is still down");
        frameSim(false, false, false);
        check(history_.undoCount() == n0 + 1, "a 30-frame drag is exactly one undo step");
        check(std::string(history_.undoLabel()) == "Gate threshold", std::string("the step is labelled: ") + history_.undoLabel());
        undo();
        check(p.gate.thresholdDb == -48.0f, "undo restores the value from before the drag");
        VoiceParams live;
        uint32_t seq = 0;
        check(shared_->params.readIfChanged(live, seq) && live.gate.thresholdDb == -48.0f, "undo reaches the audio thread's parameter block");
        check(history_.canRedo(), "redo is available after undo");
        redo();
        check(p.gate.thresholdDb == -18.0f, "redo restores the dragged value");
        undo();
    }
    {   // toggles and typed values: one step each
        const size_t n0 = history_.undoCount();
        frameSim(true, true, false);
        frameSim(false, false, false, [&] { p.comp.enabled = 0; });   // buttons fire on release
        check(history_.undoCount() == n0 + 1, "a toggle is one undo step");
        frameSim(false, false, false, [&] { p.comp.ratio = 6.0f; });   // Enter in a value box
        check(history_.undoCount() == n0 + 2, "a typed value is one undo step");
        frameSim(true, true, false);
        frameSim(false, false, false, [&] { p.bypassAll = 1; });
        check(history_.undoCount() == n0 + 3 && std::string(history_.undoLabel()) == "Bypass all", "bypass is undoable");
        undo();
        undo();
        undo();
        check(same(p, def), "three undos return to the defaults");
        check(history_.redoCount() == 3, "the redo stack holds the undone steps");
        redo();
        check(p.comp.enabled == 0 && p.comp.ratio == 3.0f, "redo replays the steps in order");
        frameSim(false, false, false, [&] { p.gate.holdMs = 123.0f; });
        check(!history_.canRedo(), "a new edit clears the redo stack");
        undo();
        undo();
        check(same(p, def), "back at the defaults");
    }
    {   // mouse wheel: a run on one parameter is one step, another parameter starts a new one
        history_.clear();
        base_ = prev_ = current();
        for (int i = 0; i < 6; ++i) frameSim(false, false, true, [&] { p.comp.ratio += 0.1f; });
        check(history_.undoCount() == 0, "wheel nudges are held back while the wheel keeps turning");
        idle(1.0);
        check(history_.undoCount() == 1, "a run of wheel nudges on one knob is one undo step");
        for (int i = 0; i < 3; ++i) frameSim(false, false, true, [&] { p.comp.kneeDb += 0.5f; });
        for (int i = 0; i < 3; ++i) frameSim(false, false, true, [&] { p.comp.attackMs += 0.5f; });
        idle(1.0);
        check(history_.undoCount() == 3, "wheel nudges on two different knobs are two steps");
        undo();
        check(p.comp.attackMs == def.comp.attackMs && p.comp.kneeDb != def.comp.kneeDb, "undo takes back only the last knob");
        for (int i = 0; i < 3; ++i) frameSim(false, false, true, [&] { p.comp.releaseMs += 5.0f; });
        frameSim(true, true, false);   // click somewhere while the wheel step is still open
        frameSim(false, false, false, [&] { p.eq.enabled = 0; });
        check(history_.undoCount() == 4, "a click closes an open wheel step before starting its own");
        undo();
        check(p.eq.enabled == 1 && p.comp.releaseMs != def.comp.releaseMs, "...and they undo separately");
    }
    {   // a drag that ends where it started leaves no step
        history_.clear();
        base_ = prev_ = current();
        const float start = p.gate.rangeDb;
        frameSim(true, true, false);
        frameSim(false, true, false, [&] { p.gate.rangeDb = start + 5.0f; });
        frameSim(false, true, false, [&] { p.gate.rangeDb = start; });
        frameSim(false, false, false);
        check(history_.undoCount() == 0, "a drag that returns to its start records nothing");
    }
    {   // depth
        history_.clear();
        base_ = prev_ = current();
        for (int i = 0; i < 260; ++i) frameSim(false, false, false, [&] { p.output.gainDb = (float)(i % 20) - 10.0f + (float)i * 0.001f; });
        check(history_.undoCount() == UndoHistory::kDepth, "history depth is capped at 200 (got " + std::to_string(history_.undoCount()) + ")");
        int n = 0;
        while (history_.canUndo() && n < 1000) {
            undo();
            ++n;
        }
        check(n == (int)UndoHistory::kDepth, "all 200 steps can be undone");
        n = 0;
        while (history_.canRedo() && n < 1000) {
            redo();
            ++n;
        }
        check(n == (int)UndoHistory::kDepth && std::fabs(p.output.gainDb - (9.0f + 0.259f)) < 1e-4f, "and redone, ending at the last value");
    }

    // ------------------------------------------------------------ resets
    section("reset to default");
    p = def;
    commit();
    history_.clear();
    base_ = prev_ = current();
    {
        frameSim(false, false, false, [&] {
            p.gate.thresholdDb = -30.0f;
            p.gate.holdMs = 300.0f;
            p.comp.ratio = 8.0f;
        });
        const VoiceParams edited = p;
        resetModule(kModGate);
        check(moduleEquals(p, def, kModGate), "reset module: the gate is back at its defaults");
        check(p.comp.ratio == 8.0f, "reset module: other modules are untouched");
        check(std::string(history_.undoLabel()) == "Reset NOISE GATE", std::string("labelled: ") + history_.undoLabel());
        undo();
        check(same(p, edited), "undo brings the gate settings back");

        p.denoise.learned = 1;
        for (int b = 0; b < kDenoiseBands; ++b) p.denoise.floorDb[b] = -60.0f - (float)b;
        p.denoise.reductionDb = 20.0f;
        p.input.channelMode = (int32_t)ChannelMode::MonoRight;
        p.input.gainDb = 4.0f;
        frameSim(false, false, false, [] {});
        resetModule(kModDenoise);
        check(p.denoise.reductionDb == def.denoise.reductionDb && p.denoise.learned == 1 && p.denoise.floorDb[3] == -63.0f,
              "reset Denoise: settings reset, learned noise profile kept");
        undo();
        const VoiceParams beforeAll = p;
        resetAll();
        VoiceParams expect = def;
        expect.input.channelMode = (int32_t)ChannelMode::MonoRight;
        expect.denoise.learned = 1;
        std::memcpy(expect.denoise.floorDb, beforeAll.denoise.floorDb, sizeof(expect.denoise.floorDb));
        check(same(p, expect), "reset all: everything at defaults, input channel and noise profile kept");
        undo();
        check(same(p, beforeAll), "reset all is one undo step");
        redo();
        check(same(p, expect), "and can be redone");
    }

    // ------------------------------------------------------------ noise learning
    section("noise profile learning");
    {
        p = def;
        commit();
        history_.clear();
        base_ = prev_ = current();
        // Play the audio thread's part: publish a result for the pending request.
        learnPending_ = shared_->learnRequest.load() + 1000;   // an id the running engine will never answer
        learnT0_ = time_;
        pollLearn();
        check(p.denoise.learned == 0, "nothing happens while the capture is still running");
        {   // the engine changes (APO section recreated after an audio restart): the request moves along
            SharedState* was = shared_;
            auto other = std::make_unique<SharedState>();
            const uint32_t before = other->learnRequest.load();
            useShared(other.get());
            check(learning() && other->learnRequest.load() == before + 1 && learnPending_ == before + 1,
                  "a pending capture is asked again of the new engine after a reconnect");
            useShared(was);
            const double t = time_;
            time_ = learnT0_ + 11.0;
            pollLearn();
            check(!learning() && learnFailed_, "a capture nobody answers gives up after 10 s instead of listening forever");
            time_ = t;
            learnFailed_ = false;
            learnPending_ = shared_->learnRequest.load() + 1000;
            learnT0_ = time_;
        }
        for (int b = 0; b < kDenoiseBands; ++b) shared_->tel.learnedFloorDb[b].store(-70.0f + (float)b);
        shared_->tel.learnDone.store(learnPending_);
        pollLearn();
        check(p.denoise.learned == 1 && p.denoise.enabled == 1 && p.denoise.floorDb[4] == -66.0f && learnPending_ == 0,
              "a finished capture is copied into the parameters and switches Denoise on");
        undo();
        check(p.denoise.learned == 0 && p.denoise.floorDb[4] == def.denoise.floorDb[4], "learning is one undo step");
        redo();
        clearLearnedProfile();
        check(p.denoise.learned == 0, "forget profile clears it");
    }

    // ------------------------------------------------------------ presets
    section("presets");
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const fs::path root = fs::path(tmp) / (L"gibaudio-selftest-" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "factory" / "chain", ec);
        fs::create_directories(root / "factory" / "gate", ec);
        auto write = [](const fs::path& path, const char* text) {
            std::ofstream f(path, std::ios::binary);
            f << text;
        };
        write(root / "factory" / "chain" / "Test Chain.ini",
              "# comment\n[section]\npreset.name = Test Chain\npreset.category = chain\npreset.description = A chain for the self test.\n"
              "preset.tags = test, voice\npreset.author = gibAudio\n"
              "gate.threshold = -40\ncomp.ratio = 5\ncomp.up.on = 1\ncolor.on = 1\neq.band3.on = 1\n"
              "input.gain = 9\nbypass = 1\ndenoise.learned = 0\ndenoise.floor1 = -10\ndenoise.reduction = 14\n");
        write(root / "factory" / "chain" / "Another Chain.ini", "preset.name = Another Chain\npreset.tags = other\ngate.threshold = -55\n");
        write(root / "factory" / "gate" / "Tight.ini",
              "preset.name = Tight\npreset.category = gate\npreset.description = Fast gate.\npreset.tags = fast\npreset.author = gibAudio\n"
              "gate.hold = 200\ngate.release = 60\neq.output = 3\ncomp.ratio = 12\n");
        write(root / "factory" / "gate" / "not-a-preset.txt", "gate.hold = 1\n");
        presets_.init((root / "factory").wstring(), (root / "user").wstring());

        check(presets_.list(kCatChain).size() == 2 && presets_.list(kCatGate).size() == 1, "factory presets are found per category (and only .ini files)");
        check(presets_.list(kCatEq).empty() && presets_.list(kCatComp).empty(), "categories with no folder are simply empty");
        const int iChain = presets_.find(kCatChain, "Test Chain", false);
        check(iChain >= 0 && presets_.list(kCatChain)[(size_t)iChain].description == "A chain for the self test." &&
                  presets_.list(kCatChain)[(size_t)iChain].tags == "test, voice" && !presets_.list(kCatChain)[(size_t)iChain].user,
              "header keys are read (name, description, tags, factory)");

        // chain preset semantics
        p = def;
        p.input.gainDb = 3.0f;
        p.input.channelMode = (int32_t)ChannelMode::MonoRight;
        p.denoise.learned = 1;
        for (int b = 0; b < kDenoiseBands; ++b) p.denoise.floorDb[b] = -60.0f - (float)b;
        p.gate.attackMs = 20.0f;
        p.output.gainDb = -5.0f;
        p.eq.bands[0].freq = 140.0f;
        commit();
        history_.clear();
        sel_ = PresetSel{};
        sel_.set(kCatGate, "Tight", false);
        base_ = prev_ = current();
        const VoiceParams beforeChain = p;
        loadPreset(kCatChain, iChain);
        check(p.gate.thresholdDb == -40.0f && p.comp.ratio == 5.0f && p.comp.upEnabled == 1 && p.sat.enabled == 1 && p.eq.bands[2].enabled == 1 &&
                  p.denoise.reductionDb == 14.0f,
              "chain preset: its keys are applied");
        check(p.gate.attackMs == def.gate.attackMs && p.output.gainDb == def.output.gainDb && p.eq.bands[0].freq == def.eq.bands[0].freq,
              "chain preset: modules are reset to default first (omitted keys = default)");
        check(p.input.gainDb == 3.0f && p.input.channelMode == (int32_t)ChannelMode::MonoRight, "chain preset: input.* is kept (even if the file has input keys)");
        check(p.denoise.learned == 1 && p.denoise.floorDb[0] == -60.0f && p.denoise.floorDb[9] == -69.0f,
              "chain preset: the learned noise profile is kept (even if the file has denoise.learned / floorN)");
        check(p.bypassAll == 0, "chain preset: bypass is not touched");
        check(std::string(sel_.name[kCatChain]) == "Test Chain" && sel_.name[kCatGate][0] == '\0', "the browser shows the loaded chain; module browsers are cleared");
        check(history_.undoCount() == 1 && std::string(history_.undoLabel()).find("Test Chain") != std::string::npos,
              std::string("one undo step: ") + history_.undoLabel());
        check(!presetModified_[kCatChain], "a freshly loaded preset is not marked as edited");
        frameSim(false, false, false, [&] { p.comp.ratio = 6.0f; });
        check(presetModified_[kCatChain], "changing a parameter marks the preset as edited");
        undo();
        check(!presetModified_[kCatChain], "undoing that change clears the mark");
        undo();
        check(same(p, beforeChain) && std::string(sel_.name[kCatGate]) == "Tight" && sel_.name[kCatChain][0] == '\0',
              "undo restores all parameters and the previous preset names");
        redo();
        check(p.comp.ratio == 5.0f && std::string(sel_.name[kCatChain]) == "Test Chain", "redo loads the preset again");

        // module preset semantics
        p.gate.attackMs = 20.0f;
        p.comp.ratio = 7.0f;
        p.eq.outputDb = 1.0f;
        frameSim(false, false, false, [] {});
        loadPreset(kCatGate, presets_.find(kCatGate, "Tight", false));
        check(p.gate.holdMs == 200.0f && p.gate.releaseMs == 60.0f, "module preset: its keys are applied");
        check(p.gate.attackMs == def.gate.attackMs && p.gate.thresholdDb == def.gate.thresholdDb, "module preset: the module is reset to default first");
        check(p.comp.ratio == 7.0f && p.eq.outputDb == 1.0f, "module preset: keys of other modules in the file are ignored");
        check(std::string(sel_.name[kCatChain]) == "Test Chain" && presetModified_[kCatChain], "the chain preset now shows as edited");

        // prev / next
        stepPreset(kCatChain, +1);
        const std::string n1 = sel_.name[kCatChain];
        stepPreset(kCatChain, +1);
        const std::string n2 = sel_.name[kCatChain];
        stepPreset(kCatChain, -1);
        check(n1 != n2 && n1 == sel_.name[kCatChain], "prev / next step through the list and wrap around (" + n1 + " <-> " + n2 + ")");

        // save
        p.comp.thresholdDb = -31.0f;
        p.comp.upEnabled = 1;
        p.comp.floorDb = -55.0f;
        frameSim(false, false, false, [] {});
        const size_t undoBeforeSave = history_.undoCount();
        std::string err;
        check(savePreset(kCatComp, "Self Test: Comp?", "Made by the self test.", "test, leveler", &err), "save a module preset" + (err.empty() ? "" : ": " + err));
        const fs::path saved = root / "user" / "comp" / "Self Test_ Comp_.ini";
        check(fs::exists(saved), "written to <user presets>\\comp\\<name>.ini with characters Windows forbids replaced");
        check(history_.undoCount() == undoBeforeSave, "saving is not an undo step");
        const int iSaved = presets_.find(kCatComp, "Self Test: Comp?", true);
        check(iSaved >= 0 && presets_.list(kCatComp)[(size_t)iSaved].user && presets_.list(kCatComp)[(size_t)iSaved].description == "Made by the self test.",
              "the saved preset shows up as a user preset with its description");
        if (iSaved >= 0) {
            const auto kv = parseKeyValues(presets_.list(kCatComp)[(size_t)iSaved].text);
            bool onlyComp = true;
            int nComp = 0;
            for (const auto& [k, v] : kv) {
                if (k.rfind("preset.", 0) == 0) continue;
                if (k.rfind("comp.", 0) == 0) ++nComp;
                else onlyComp = false;
            }
            int nWant = 0;
            for (const auto& [k, v] : parseKeyValues(serializeParams(defaultVoiceParams())))
                if (k.rfind("comp.", 0) == 0) ++nWant;
            check(onlyComp && nComp == nWant, "a comp preset file holds all comp.* keys and nothing else (" + std::to_string(nComp) + " keys)");
            check(kv.count("preset.name") && kv.count("preset.category") && kv.at("preset.category") == "comp" && kv.count("preset.description") &&
                      kv.count("preset.tags") && kv.count("preset.author"),
                  "with the five header keys");
            const CompParams savedComp = p.comp;
            p.comp = def.comp;
            frameSim(false, false, false, [] {});
            loadPreset(kCatComp, iSaved);
            check(std::memcmp(&p.comp, &savedComp, sizeof(savedComp)) == 0, "loading it back restores exactly what was saved");
        }
        check(savePreset(kCatChain, "Self Test Chain", "", "", &err), "save a chain preset");
        {
            const int i = presets_.find(kCatChain, "Self Test Chain", true);
            bool clean = i >= 0;
            if (i >= 0)
                for (const auto& [k, v] : parseKeyValues(presets_.list(kCatChain)[(size_t)i].text))
                    if (k == "bypass" || k.rfind("input.", 0) == 0 || k == "denoise.learned" || k.rfind("denoise.floor", 0) == 0) clean = false;
            check(clean, "a chain preset file never contains input.*, bypass, denoise.learned or denoise.floorN");
            check(std::string(sel_.name[kCatChain]) == "Self Test Chain" && sel_.user[kCatChain] == 1 && !presetModified_[kCatChain],
                  "after saving, the browser shows the new user preset, unedited");
        }
        check(!savePreset(kCatGate, "  ", "", "", &err) && !err.empty(), "an empty name is refused: " + err);
        {
            int i = presets_.find(kCatChain, "Self Test Chain", true);
            check(i >= 0 && presets_.rename(kCatChain, i, "Self Test Renamed", &err), "rename a user preset");
            i = presets_.find(kCatChain, "Self Test Renamed", true);
            check(i >= 0 && presets_.find(kCatChain, "Self Test Chain", true) < 0 &&
                      parseKeyValues(presets_.list(kCatChain)[(size_t)i].text)["preset.name"] == "Self Test Renamed",
                  "the renamed preset has the new name in its file, the old one is gone");
            const int f = presets_.find(kCatChain, presets_.list(kCatChain).empty() ? "" : presets_.list(kCatChain)[0].name, false);
            check(f < 0 || !presets_.rename(kCatChain, f, "x", &err), "factory presets can't be renamed");
            check(i >= 0 && presets_.remove(kCatChain, i, &err, false) && presets_.find(kCatChain, "Self Test Renamed", true) < 0,
                  "delete a user preset");
        }

        // the real factory presets, whatever is installed right now
        presets_.init();
        log << "\n   factory folder: " << fs::path(presets_.factoryDir()).string() << "\n";
        bool allOk = true;
        for (int c = 0; c < kNumPresetCats; ++c) {
            int nf = 0, nu = 0;
            for (const auto& pr : presets_.list(c)) {
                (pr.user ? nu : nf)++;
                VoiceParams t = def;
                t.input.gainDb = 2.5f;
                t.denoise.learned = 1;
                t.denoise.floorDb[2] = -61.0f;
                PresetLibrary::apply(c, pr, t);
                const bool ok = t.input.gainDb == 2.5f && t.denoise.learned == 1 && t.denoise.floorDb[2] == -61.0f && t.bypassAll == 0;
                if (!ok) {
                    allOk = false;
                    log << "   BAD   " << presetCatName(c) << "/" << pr.name << " touches input, bypass or the noise profile\n";
                }
                if (c != kCatChain)
                    for (int m = 0; m < kNumModules; ++m)
                        if (presetCatForModule(m) != c && m != kModDenoise && m != kModInput && !moduleEquals(t, def, m)) {
                            allOk = false;
                            log << "   BAD   " << presetCatName(c) << "/" << pr.name << " changes another module\n";
                        }
            }
            log << "   " << presetCatName(c) << ": " << nf << " factory, " << nu << " user\n";
        }
        check(allOk, "every installed preset loads without touching what it must not");
        fs::remove_all(root, ec);
    }

    log << "\n" << (fails ? "FAILED" : "ALL PASSED") << ": " << (checks - fails) << " / " << checks << " checks\n";
    return fails == 0;
}

} // namespace gib::ui
