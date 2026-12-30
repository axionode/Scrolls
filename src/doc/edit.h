#pragma once
// Editing operations, undo history (ADR-0004, ADR-0005). The only way the model changes.
// Base operation: ReplaceBlocks(index, removed[], inserted[]); document-level ops carry old and new values.
#include <functional>
#include <vector>

#include "doc/model.h"

namespace sc::doc {

struct Pos {
    int block = 0;
    int off = 0;
    bool operator==(const Pos&) const = default;
    bool operator<(const Pos& o) const { return block < o.block || (block == o.block && off < o.off); }
    bool operator<=(const Pos& o) const { return !(o < *this); }
};

struct Sel {
    Pos anchor, focus;
    Sel() = default;
    Sel(Pos p) : anchor(p), focus(p) {}
    Sel(Pos a, Pos f) : anchor(a), focus(f) {}
    bool empty() const { return anchor == focus; }
    Pos start() const { return anchor < focus ? anchor : focus; }
    Pos end() const { return anchor < focus ? focus : anchor; }
    bool operator==(const Sel&) const = default;
};

struct Op {
    enum Kind : uint8_t { Replace = 0, SetMeta, SetSection, SetProfile, SetFloats, SetHyphen };
    Kind kind = Replace;
    int index = 0;
    std::vector<Block> removed, inserted;
    Meta metaOld, metaNew;
    SectionProps sectOld, sectNew;
    ProfileMode profOld = ProfileMode::Classic, profNew = ProfileMode::Classic;
    std::string customOld, customNew;
    std::vector<Float> floatsOld, floatsNew;
    bool hyphOld = false, hyphNew = false;
};

enum class ChangeKind : uint8_t { Other = 0, Typing, Delete };

struct Change {
    std::vector<Op> ops;
    Sel before, after;
    ChangeKind kind = ChangeKind::Other;
    bool empty() const { return ops.empty(); }
};

void applyOp(Document& d, const Op& op);     // forward
void revertOp(Document& d, const Op& op);    // backward
void stampVersions(Document& d, std::vector<Block>& blocks);
Change invertChange(const Change& c);   // ops that undo c, in forward form

class History {
public:
    // Records an applied change. Typing and deleting inside one paragraph merge into one step
    // until a pause of 1.2 s, a caret jump or another kind of change (ADR-0005).
    void record(Change c, double now);
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    // applied receives the forward form of what was done to d (for the recovery journal)
    bool undo(Document& d, Sel& sel, Change* applied = nullptr);
    bool redo(Document& d, Sel& sel, Change* applied = nullptr);
    void breakMerge() { mergeOpen_ = false; }
    void clear() { undo_.clear(); redo_.clear(); mergeOpen_ = false; }
    size_t size() const { return undo_.size(); }

private:
    std::vector<Change> undo_, redo_;
    double lastTime_ = 0;
    bool mergeOpen_ = false;
};

// ---- clamping and navigation helpers
Pos clampPos(const Document& d, Pos p);           // inside the document, on a text block, on a cluster boundary
Pos docStart(const Document& d);
Pos docEnd(const Document& d);
Pos nextPos(const Document& d, Pos p, bool word);  // right arrow
Pos prevPos(const Document& d, Pos p, bool word);  // left arrow
Text selectedText(const Document& d, const Sel& s, bool paragraphsAsNewlines = true);
std::vector<Block> selectedBlocks(const Document& d, const Sel& s);   // rich fragment for copy

// ---- edits: each applies its ops to d and returns the change (empty when nothing changed)
// prof (may be null): styles of the document, so text moving into a paragraph of another style keeps its look
struct Profile;
Change editInsertText(Document& d, const Sel& s, const Text& text, const CharFmt* typingFmt, const Profile* prof = nullptr);
// format a character typed at p would get; an empty paragraph continues the previous one of its style
CharFmt typingFmtAt(const Document& d, Pos p);
Change editDelete(Document& d, const Sel& s, int dir, bool word, const Profile* prof = nullptr);     // dir -1 Backspace, +1 Delete
Change editSplitParagraph(Document& d, const Sel& s, const Profile* prof = nullptr);                  // Enter
Change editInsertBlock(Document& d, const Sel& s, BlockKind kind, const Profile* prof = nullptr);    // page break, separator, section break
Change editPaste(Document& d, const Sel& s, std::vector<Block> fragment, const Profile* prof = nullptr);
Change editCharFmt(Document& d, const Sel& s, const std::function<void(CharFmt&)>& mutate);
Change editParagraphs(Document& d, const Sel& s, const std::function<void(Block&)>& mutate);
Change editReplaceRange(Document& d, int first, int last, std::vector<Block> blocks, Sel after);   // [first,last]
Change editMeta(Document& d, const Meta& m);
Change editSection(Document& d, const SectionProps& sp);
Change editProfile(Document& d, ProfileMode mode, const std::string& custom);
Change editHyphenation(Document& d, bool on);
Change editFloats(Document& d, std::vector<Float> floats);

// toggles used by the toolbar: true when the whole selection already has the attribute
bool selectionAll(const Document& d, const Sel& s, int8_t CharFmt::*field);

}  // namespace sc::doc
