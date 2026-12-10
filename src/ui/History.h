// gibAudio - undo/redo history of the editable state (parameters + which presets are selected).
//
// The app decides where one "step" starts and ends (see App::undoFrameBegin/undoFrameEnd:
// a whole knob drag is one step). This class only stores the steps.
#pragma once
#include "dsp/Params.h"
#include "dsp/Playback.h"
#include "ui/Presets.h"
#include <cstdio>
#include <cstring>
#include <vector>

namespace gib::ui {

// Which preset each browser shows (by name). Part of the undoable state so that
// undoing a preset load also brings the previous preset name back.
struct PresetSel {
    char name[kNumPresetCats][64] = {};
    uint8_t user[kNumPresetCats] = {};
    void set(int cat, const char* n, bool isUser) {
        std::memset(name[cat], 0, sizeof(name[cat]));
        std::snprintf(name[cat], sizeof(name[cat]), "%s", n);
        user[cat] = isUser ? 1 : 0;
    }
};

struct EditState {
    VoiceParams p;
    PresetSel sel;
    PlaybackParams pb;   // the playback EQ page (all 4-byte fields: memcmp is safe)
    bool operator==(const EditState& o) const {
        return std::memcmp(&p, &o.p, sizeof(p)) == 0 && std::memcmp(&sel, &o.sel, sizeof(sel)) == 0 &&
               std::memcmp(&pb, &o.pb, sizeof(pb)) == 0;
    }
    bool operator!=(const EditState& o) const { return !(*this == o); }
};

class UndoHistory {
public:
    static constexpr size_t kDepth = 200;

    // Records a finished step: `before` is the state to return to when it's undone.
    void push(const EditState& before, const char* label) {
        if (undo_.size() >= kDepth) undo_.erase(undo_.begin());
        undo_.push_back(make(before, label));
        redo_.clear();
    }
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    const char* undoLabel() const { return undo_.empty() ? "" : undo_.back().label; }
    const char* redoLabel() const { return redo_.empty() ? "" : redo_.back().label; }
    size_t undoCount() const { return undo_.size(); }
    size_t redoCount() const { return redo_.size(); }

    // Both swap `cur` with the stored state and move the step to the other stack.
    bool undo(EditState& cur) { return move(undo_, redo_, cur); }
    bool redo(EditState& cur) { return move(redo_, undo_, cur); }
    void clear() {
        undo_.clear();
        redo_.clear();
    }
    // Edits every stored state (e.g. so no step carries an old playback device's EQ).
    template <class F>
    void rewrite(F f) {
        for (auto& st : undo_) f(st.state);
        for (auto& st : redo_) f(st.state);
    }

private:
    struct Step {
        EditState state;
        char label[72];
    };
    static Step make(const EditState& s, const char* label) {
        Step st;
        st.state = s;
        std::snprintf(st.label, sizeof(st.label), "%s", label ? label : "");
        return st;
    }
    static bool move(std::vector<Step>& from, std::vector<Step>& to, EditState& cur) {
        if (from.empty()) return false;
        Step st = from.back();
        from.pop_back();
        to.push_back(make(cur, st.label));
        cur = st.state;
        return true;
    }
    std::vector<Step> undo_, redo_;
};

} // namespace gib::ui
