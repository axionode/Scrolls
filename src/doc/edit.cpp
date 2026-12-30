#include "doc/edit.h"

#include <algorithm>

#include "doc/profile.h"

namespace sc::doc {

// ---------------------------------------------------------------- ops

void stampVersions(Document& d, std::vector<Block>& blocks) {
    // versions only grow, so (blockId, version) never names two different contents (layout cache key)
    for (auto& b : blocks) b.version = ++d.verSeq;
}

void applyOp(Document& d, const Op& op) {
    switch (op.kind) {
        case Op::Replace: {
            int n = (int)op.removed.size();
            d.blocks.erase(d.blocks.begin() + op.index, d.blocks.begin() + op.index + n);
            d.blocks.insert(d.blocks.begin() + op.index, op.inserted.begin(), op.inserted.end());
            for (auto& b : op.inserted) d.nextId = std::max(d.nextId, b.id + 1);
            break;
        }
        case Op::SetMeta: d.meta = op.metaNew; break;
        case Op::SetSection: d.firstSection = op.sectNew; break;
        case Op::SetProfile: d.profile = op.profNew; d.customProfile = op.customNew; break;
        case Op::SetFloats: d.floats = op.floatsNew; break;
        case Op::SetHyphen: d.autoHyphen = op.hyphNew; break;
    }
}

void revertOp(Document& d, const Op& op) {
    switch (op.kind) {
        case Op::Replace: {
            int n = (int)op.inserted.size();
            d.blocks.erase(d.blocks.begin() + op.index, d.blocks.begin() + op.index + n);
            d.blocks.insert(d.blocks.begin() + op.index, op.removed.begin(), op.removed.end());
            break;
        }
        case Op::SetMeta: d.meta = op.metaOld; break;
        case Op::SetSection: d.firstSection = op.sectOld; break;
        case Op::SetProfile: d.profile = op.profOld; d.customProfile = op.customOld; break;
        case Op::SetFloats: d.floats = op.floatsOld; break;
        case Op::SetHyphen: d.autoHyphen = op.hyphOld; break;
    }
}

// ---------------------------------------------------------------- history

void History::record(Change c, double now) {
    if (c.empty()) return;
    redo_.clear();
    bool merge = mergeOpen_ && !undo_.empty() && c.kind != ChangeKind::Other && undo_.back().kind == c.kind &&
                 now - lastTime_ < 1.2 && undo_.back().after == c.before && undo_.back().ops.size() == 1 && c.ops.size() == 1 &&
                 undo_.back().ops[0].kind == Op::Replace && c.ops[0].kind == Op::Replace &&
                 undo_.back().ops[0].index == c.ops[0].index && undo_.back().ops[0].inserted.size() == 1 &&
                 c.ops[0].removed.size() == 1 && c.ops[0].inserted.size() == 1 &&
                 undo_.back().ops[0].inserted[0].id == c.ops[0].removed[0].id;
    if (merge) {
        undo_.back().ops[0].inserted = std::move(c.ops[0].inserted);
        undo_.back().after = c.after;
    } else {
        undo_.push_back(std::move(c));
        if (undo_.size() > 2000) undo_.erase(undo_.begin(), undo_.begin() + 200);
    }
    mergeOpen_ = undo_.back().kind != ChangeKind::Other;
    lastTime_ = now;
}

Change invertChange(const Change& c) {
    Change r;
    r.before = c.after;
    r.after = c.before;
    for (auto it = c.ops.rbegin(); it != c.ops.rend(); ++it) {
        Op o = *it;
        std::swap(o.removed, o.inserted);
        std::swap(o.metaOld, o.metaNew);
        std::swap(o.sectOld, o.sectNew);
        std::swap(o.profOld, o.profNew);
        std::swap(o.customOld, o.customNew);
        std::swap(o.floatsOld, o.floatsNew);
        r.ops.push_back(std::move(o));
    }
    return r;
}

bool History::undo(Document& d, Sel& sel, Change* applied) {
    if (undo_.empty()) return false;
    Change c = std::move(undo_.back());
    undo_.pop_back();
    for (auto it = c.ops.rbegin(); it != c.ops.rend(); ++it) revertOp(d, *it);
    sel = c.before;
    if (applied) *applied = invertChange(c);
    redo_.push_back(std::move(c));
    mergeOpen_ = false;
    return true;
}

bool History::redo(Document& d, Sel& sel, Change* applied) {
    if (redo_.empty()) return false;
    Change c = std::move(redo_.back());
    redo_.pop_back();
    for (auto& op : c.ops) applyOp(d, op);
    sel = c.after;
    if (applied) *applied = c;
    undo_.push_back(std::move(c));
    mergeOpen_ = false;
    return true;
}

// ---------------------------------------------------------------- positions

static int nearestText(const Document& d, int i, int dir) {
    int n = (int)d.blocks.size();
    for (int k = i; k >= 0 && k < n; k += dir)
        if (d.blocks[(size_t)k].isText()) return k;
    for (int k = i; k >= 0 && k < n; k -= dir)
        if (d.blocks[(size_t)k].isText()) return k;
    return -1;
}

Pos clampPos(const Document& d, Pos p) {
    if (d.blocks.empty()) return {};
    p.block = std::clamp(p.block, 0, (int)d.blocks.size() - 1);
    if (!d.blocks[(size_t)p.block].isText()) {
        int k = nearestText(d, p.block, 1);
        if (k < 0) return {p.block, 0};
        p = {k, k > p.block ? 0 : d.blocks[(size_t)k].length()};
    }
    const Text& t = d.blocks[(size_t)p.block].text;
    p.off = std::clamp(p.off, 0, (int)t.size());
    if (p.off > 0 && p.off < (int)t.size() && isLowSurrogate(t[(size_t)p.off])) --p.off;
    return p;
}

Pos docStart(const Document& d) { return clampPos(d, {0, 0}); }
Pos docEnd(const Document& d) {
    if (d.blocks.empty()) return {};
    int k = nearestText(d, (int)d.blocks.size() - 1, -1);
    return k < 0 ? Pos{} : Pos{k, d.blocks[(size_t)k].length()};
}

Pos nextPos(const Document& d, Pos p, bool word) {
    p = clampPos(d, p);
    const Text& t = d.blocks[(size_t)p.block].text;
    if (p.off < (int)t.size()) {
        if (!word) return {p.block, nextCluster(t, p.off)};
        int q = p.off;
        if (isWordChar(codePointAt(t, (size_t)q))) q = wordEnd(t, q);
        while (q < (int)t.size() && !isWordChar(codePointAt(t, (size_t)q))) q = nextCluster(t, q);
        return {p.block, q};
    }
    for (int k = p.block + 1; k < (int)d.blocks.size(); ++k)
        if (d.blocks[(size_t)k].isText()) return {k, 0};
    return p;
}

Pos prevPos(const Document& d, Pos p, bool word) {
    p = clampPos(d, p);
    const Text& t = d.blocks[(size_t)p.block].text;
    if (p.off > 0) {
        if (!word) return {p.block, prevCluster(t, p.off)};
        int q = p.off;
        while (q > 0 && !isWordChar(codePointAt(t, (size_t)prevCluster(t, q)))) q = prevCluster(t, q);
        return {p.block, wordStart(t, q)};
    }
    for (int k = p.block - 1; k >= 0; --k)
        if (d.blocks[(size_t)k].isText()) return {k, d.blocks[(size_t)k].length()};
    return p;
}

Text selectedText(const Document& d, const Sel& s, bool nl) {
    Pos a = s.start(), e = s.end();
    Text out;
    for (int i = a.block; i <= e.block && i < (int)d.blocks.size(); ++i) {
        const Block& b = d.blocks[(size_t)i];
        if (b.isText()) {
            int lo = i == a.block ? a.off : 0, hi = i == e.block ? e.off : b.length();
            if (hi > lo) out += b.text.substr((size_t)lo, (size_t)(hi - lo));
        }
        if (i != e.block && nl) out += u'\n';
    }
    for (auto& c : out) if (c == kLineBreak) c = u'\n';
    return out;
}

std::vector<Block> selectedBlocks(const Document& d, const Sel& s) {
    Pos a = s.start(), e = s.end();
    std::vector<Block> out;
    for (int i = a.block; i <= e.block && i < (int)d.blocks.size(); ++i) {
        const Block& b = d.blocks[(size_t)i];
        if (!b.isText()) { out.push_back(b); continue; }
        int lo = i == a.block ? a.off : 0, hi = i == e.block ? e.off : b.length();
        out.push_back(sliceBlock(b, lo, hi));
    }
    return out;
}

// ---------------------------------------------------------------- segment editing

namespace {

struct Seg {
    Document& d;
    int first;                 // index of seg[0] in the document
    std::vector<Block> blocks;
    const Profile* prof = nullptr;   // styles, to keep the look of text that moves to a paragraph of another style
    Seg(Document& doc, int a, int e, const Profile* p = nullptr) : d(doc), first(a), prof(p) {
        for (int i = a; i <= e; ++i) blocks.push_back(d.blocks[(size_t)i]);
    }
    Pos local(Pos p) const { return {p.block - first, p.off}; }
    Pos global(Pos p) const { return {p.block + first, p.off}; }
};

// Text that moves into a paragraph of another style (two paragraphs joined, a fragment pasted, typing over
// a selection) keeps its look: what its old style gave it becomes direct format where the new style differs.
// Joining a plain line to a heading made the whole line bold in the heading's font before.
void keepLook(const Profile* p, StyleId from, StyleId to, CharFmt& f) {
    if (!p || from == to) return;
    ResolvedChar a = resolveChar(*p, from, f), b = resolveChar(*p, to, f);
    if (a.font != b.font) f.font = a.font;
    if (a.size != b.size) f.size = a.size;
    if (a.bold != b.bold) f.bold = a.bold ? 1 : 0;
    if (a.italic != b.italic) f.italic = a.italic ? 1 : 0;
    if (a.underline != b.underline) f.underline = a.underline ? 1 : 0;
    if (a.color != b.color) f.color = a.color;
}

void keepLook(const Profile* p, StyleId to, Block& b) {
    if (!p || b.style == to) return;
    for (auto& r : b.runs) keepLook(p, b.style, to, r.fmt);
    b.style = to;
    normalizeRuns(b);
}

// the paragraph leaves its list, and the indent that came with the list (imported files carry it as
// paragraph indent, and Enter copies it to every new item) goes too
void endList(Block& b) {
    b.list = {};
    b.pf.indentL = kUnset;
    b.pf.firstLine = kUnset;
}

void leaveListLevel(Block& b, const Profile* p) {
    if (b.list.level == 0) { endList(b); return; }
    b.list.level--;
    int step = p ? p->listIndent : 360;
    if (b.pf.indentL != kUnset) b.pf.indentL = std::max(0, b.pf.indentL - step);
}

// joins src to the end of dst; src keeps its look
void joinBlocks(const Profile* p, Block& dst, Block src) {
    keepLook(p, dst.style, src);
    appendBlock(dst, src);
}

// deletes [a, e) inside the segment (local positions on text blocks), returns the caret
Pos segDelete(Seg& s, Pos a, Pos e) {
    if (!(a < e)) return a;
    if (a.block == e.block) {
        eraseText(s.blocks[(size_t)a.block], a.off, e.off);
        return a;
    }
    // across table cells: empty the text, keep the structure
    for (int i = a.block; i < e.block; ++i) {
        if (s.blocks[(size_t)i].cell.sameCell(s.blocks[(size_t)i + 1].cell)) continue;
        for (int k = a.block; k <= e.block; ++k) {
            Block& b = s.blocks[(size_t)k];
            if (!b.isText()) continue;
            int from = k == a.block ? a.off : 0, to = k == e.block ? e.off : b.length();
            eraseText(b, std::min(from, b.length()), std::min(to, b.length()));
        }
        return a;
    }
    Block& firstB = s.blocks[(size_t)a.block];
    Block& lastB = s.blocks[(size_t)e.block];
    if (a.off == 0 && firstB.isText() && lastB.isText()) {
        // the first paragraph goes as a whole: what is left is the end of the last one, with its own props
        eraseText(lastB, 0, e.off);
        s.blocks.erase(s.blocks.begin() + a.block, s.blocks.begin() + e.block);
        return a;
    }
    Block tail = lastB.isText() ? sliceBlock(lastB, e.off, lastB.length()) : Block{};
    if (firstB.isText()) {
        eraseText(firstB, a.off, firstB.length());
        if (lastB.isText()) joinBlocks(s.prof, firstB, tail);
    }
    s.blocks.erase(s.blocks.begin() + a.block + 1, s.blocks.begin() + e.block + 1);
    return a;
}

Pos segInsertText(Seg& s, Pos p, const Text& text, const CharFmt& f) {
    Text norm;
    norm.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        char16_t c = text[i];
        if (c == u'\r') { if (i + 1 < text.size() && text[i + 1] == u'\n') continue; c = u'\n'; }
        if (c == 0x2029) c = u'\n';
        if (c == 0x0B) c = kLineBreak;
        norm.push_back(c);
    }
    size_t start = 0;
    while (true) {
        size_t nl = norm.find(u'\n', start);
        Text part = norm.substr(start, nl == Text::npos ? Text::npos : nl - start);
        Block& b = s.blocks[(size_t)p.block];
        insertText(b, p.off, part, f);
        p.off += (int)part.size();
        if (nl == Text::npos) break;
        Block tail = splitTail(b, p.off, s.d.newId());
        if (tail.style >= StyleId::H1 && tail.style <= StyleId::H6 && tail.text.empty()) {
            tail.style = StyleId::Normal;
            tail.runs.clear();   // the heading's font and size do not go on into body text
        }
        s.blocks.insert(s.blocks.begin() + p.block + 1, std::move(tail));
        p = {p.block + 1, 0};
        start = nl + 1;
    }
    return p;
}

Change finish(Document& d, Seg& s, int removedCount, Sel before, Pos caretLocal, ChangeKind kind) {
    Change c;
    c.before = before;
    c.kind = kind;
    if (s.blocks.empty()) s.blocks.push_back(d.makeParagraph());
    // never leave the document without a text block at its ends
    bool lastSeg = s.first + removedCount == (int)d.blocks.size();
    if (lastSeg && !s.blocks.back().isText()) s.blocks.push_back(d.makeParagraph());
    if (s.first == 0 && !s.blocks.front().isText()) {
        s.blocks.insert(s.blocks.begin(), d.makeParagraph());
        caretLocal.block += 1;
    }
    Op op;
    op.kind = Op::Replace;
    op.index = s.first;
    op.removed.assign(d.blocks.begin() + s.first, d.blocks.begin() + s.first + removedCount);
    // unchanged blocks keep their version, changed ones get a new one
    for (size_t i = 0; i < s.blocks.size(); ++i) {
        Block& nb = s.blocks[i];
        const Block* old = nullptr;
        for (auto& ob : op.removed) if (ob.id == nb.id) { old = &ob; break; }
        if (old && old->sameContent(nb)) nb.version = old->version;
        else { std::vector<Block> one{nb}; stampVersions(d, one); nb.version = one[0].version; }
    }
    // trim unchanged blocks at both ends so the op (and the recovery journal) stays small
    size_t lo = 0;
    while (lo < s.blocks.size() && lo < op.removed.size() && s.blocks[lo].id == op.removed[lo].id &&
           s.blocks[lo].version == op.removed[lo].version)
        ++lo;
    size_t hiN = 0;
    while (hiN < s.blocks.size() - lo && hiN < op.removed.size() - lo &&
           s.blocks[s.blocks.size() - 1 - hiN].id == op.removed[op.removed.size() - 1 - hiN].id &&
           s.blocks[s.blocks.size() - 1 - hiN].version == op.removed[op.removed.size() - 1 - hiN].version)
        ++hiN;
    op.inserted.assign(s.blocks.begin() + (long)lo, s.blocks.end() - (long)hiN);
    op.removed = std::vector<Block>(op.removed.begin() + (long)lo, op.removed.end() - (long)hiN);
    op.index = s.first + (int)lo;
    c.after = Sel(s.global(caretLocal));
    if (op.inserted.empty() && op.removed.empty()) return c;   // nothing changed
    applyOp(d, op);
    c.ops.push_back(std::move(op));
    c.after = Sel(clampPos(d, c.after.focus));
    return c;
}

}  // namespace

namespace {
// An empty paragraph has no runs of its own. Enter at the end of a paragraph, or a blank line of an
// opened document, would otherwise type in the default font: it continues the format of the nearest
// earlier paragraph of the same style instead (a heading's size never leaks into body text).
// When nothing above fits (the empty lines typed above the first heading of a document), the nearest
// paragraph of the same style below gives the format: a document set in its own body font keeps it.
CharFmt inheritedFmt(const Document& d, int before, StyleId style) {
    for (int i = before - 1, n = 0; i >= 0 && n < 200; --i, ++n) {
        const Block& q = d.blocks[(size_t)i];
        if (!q.isText() || q.runs.empty()) continue;
        if (q.style != style) break;
        return fmtAt(q, q.length());
    }
    for (int i = before + 1, n = 0; i < (int)d.blocks.size() && n < 200; ++i, ++n) {
        const Block& q = d.blocks[(size_t)i];
        if (!q.isText() || q.runs.empty() || q.text.empty() || q.style != style) continue;
        return fmtAt(q, 0);
    }
    return {};
}
}  // namespace

CharFmt typingFmtAt(const Document& d, Pos p) {
    if (d.blocks.empty()) return {};
    p = clampPos(d, p);
    const Block& b = d.blocks[(size_t)p.block];
    if (!b.runs.empty() || !b.isText()) return fmtAt(b, p.off);
    return inheritedFmt(d, p.block, b.style);
}

namespace {
// format of the first selected character: text typed over a selection takes it (Word behaviour)
CharFmt firstSelectedFmt(const Document& d, Pos a) {
    const Block& b = d.blocks[(size_t)a.block];
    if (b.runs.empty()) return typingFmtAt(d, a);
    return fmtAt(b, std::min(a.off + 1, b.length()));
}

// Whole paragraphs selected up to the start of the next one: typing or Enter replaces their text but keeps
// the paragraph itself (its style), instead of joining what is typed to the next paragraph.
Pos keepLastMark(const Document& d, Pos a, Pos e) {
    if (a.off != 0 || e.off != 0 || e.block <= a.block) return e;
    const Block& prev = d.blocks[(size_t)e.block - 1];
    if (!prev.isText() || !prev.cell.sameCell(d.blocks[(size_t)e.block].cell)) return e;
    return {e.block - 1, prev.length()};
}
}  // namespace

Change editInsertText(Document& d, const Sel& sel, const Text& text, const CharFmt* typingFmt, const Profile* prof) {
    d.ensureNotEmpty();
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    e = keepLastMark(d, a, e);
    StyleId fromStyle = d.blocks[(size_t)a.block].style;
    bool replacing = !(a == e);
    CharFmt selFmt = replacing ? firstSelectedFmt(d, a) : CharFmt{};
    Seg s(d, a.block, e.block, prof);
    int removed = (int)s.blocks.size();
    Pos p = segDelete(s, s.local(a), s.local(e));
    const Block& cur = s.blocks[(size_t)p.block];
    CharFmt f;
    if (typingFmt) f = *typingFmt;
    else if (replacing) f = selFmt;
    else if (cur.runs.empty() && cur.isText()) f = inheritedFmt(d, a.block + p.block, cur.style);   // d is unchanged until finish()
    else f = fmtAt(cur, p.off);
    if (typingFmt || replacing) keepLook(prof, fromStyle, cur.style, f);
    p = segInsertText(s, p, text, f);
    bool typing = text.size() <= 4 && text.find(u'\n') == Text::npos && sel.empty();
    return finish(d, s, removed, sel, p, typing ? ChangeKind::Typing : ChangeKind::Other);
}

Change editDelete(Document& d, const Sel& sel, int dir, bool word, const Profile* prof) {
    d.ensureNotEmpty();
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    // tables: a selection across cells empties the text but keeps every cell and paragraph
    if (!sel.empty() && a.block != e.block) {
        bool crosses = false;
        for (int i = a.block; i < e.block && !crosses; ++i) crosses = !d.blocks[(size_t)i].cell.sameCell(d.blocks[(size_t)i + 1].cell);
        if (crosses) {
            Seg s(d, a.block, e.block);
            for (size_t i = 0; i < s.blocks.size(); ++i) {
                Block& b = s.blocks[i];
                if (!b.isText()) continue;
                int from = i == 0 ? a.off : 0, to = i + 1 == s.blocks.size() ? e.off : b.length();
                eraseText(b, std::min(from, b.length()), std::min(to, b.length()));
            }
            return finish(d, s, (int)s.blocks.size(), sel, {0, a.off}, ChangeKind::Other);
        }
    }
    if (!sel.empty()) {
        Seg s(d, a.block, e.block, prof);
        int removed = (int)s.blocks.size();
        Pos p = segDelete(s, s.local(a), s.local(e));
        return finish(d, s, removed, sel, p, ChangeKind::Other);
    }
    Pos p = a;
    const Block& cur = d.blocks[(size_t)p.block];
    if (dir < 0) {
        if (p.off == 0) {
            // Backspace at the start of a list item first removes the list, with the indent it brought
            if (cur.list.kind != ListKind::None) {
                Seg s(d, p.block, p.block);
                endList(s.blocks[0]);
                return finish(d, s, 1, sel, {0, 0}, ChangeKind::Other);
            }
            if (p.block == 0) return {};
            const Block& prev = d.blocks[(size_t)p.block - 1];
            if (!prev.cell.sameCell(cur.cell)) return {};   // never merge across a cell or table edge
            if (!prev.isText()) {   // remove the separator / page break above
                Seg s(d, p.block - 1, p.block);
                s.blocks.erase(s.blocks.begin());
                return finish(d, s, 2, sel, {0, 0}, ChangeKind::Other);
            }
            Seg s(d, p.block - 1, p.block);
            int joinAt = s.blocks[0].length();
            // an empty previous paragraph takes the props of the current one
            if (s.blocks[0].text.empty()) { s.blocks.erase(s.blocks.begin()); return finish(d, s, 2, sel, {0, 0}, ChangeKind::Other); }
            joinBlocks(prof, s.blocks[0], s.blocks[1]);
            s.blocks.erase(s.blocks.begin() + 1);
            return finish(d, s, 2, sel, {0, joinAt}, ChangeKind::Other);
        }
        int q = word ? prevPos(d, p, true).off : prevCluster(cur.text, p.off);
        if (word && q > p.off) q = 0;
        Seg s(d, p.block, p.block);
        eraseText(s.blocks[0], q, p.off);
        return finish(d, s, 1, sel, {0, q}, ChangeKind::Delete);
    }
    if (p.off >= cur.length()) {
        if (p.block + 1 >= (int)d.blocks.size()) return {};
        const Block& next = d.blocks[(size_t)p.block + 1];
        if (!next.cell.sameCell(cur.cell)) return {};
        Seg s(d, p.block, p.block + 1);
        if (!next.isText()) {
            s.blocks.erase(s.blocks.begin() + 1);
            return finish(d, s, 2, sel, {0, p.off}, ChangeKind::Other);
        }
        // Delete in an empty paragraph removes it: the next one stays as it is
        if (cur.text.empty()) { s.blocks.erase(s.blocks.begin()); return finish(d, s, 2, sel, {0, 0}, ChangeKind::Other); }
        joinBlocks(prof, s.blocks[0], s.blocks[1]);
        s.blocks.erase(s.blocks.begin() + 1);
        return finish(d, s, 2, sel, {0, p.off}, ChangeKind::Other);
    }
    int q = word ? nextPos(d, p, true).off : nextCluster(cur.text, p.off);
    if (word && q <= p.off) q = cur.length();
    Seg s(d, p.block, p.block);
    eraseText(s.blocks[0], p.off, q);
    return finish(d, s, 1, sel, {0, p.off}, ChangeKind::Delete);
}

Change editSplitParagraph(Document& d, const Sel& sel, const Profile* prof) {
    d.ensureNotEmpty();
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    e = keepLastMark(d, a, e);
    Seg s(d, a.block, e.block, prof);
    int removed = (int)s.blocks.size();
    Pos p = segDelete(s, s.local(a), s.local(e));
    Block& b = s.blocks[(size_t)p.block];
    // Enter in an empty list item: a nested item goes one level up, a top level one ends the list and
    // goes back to the left edge (Word behaviour). The indent the list brought goes with it: an empty
    // line used to stay indented like one more list item.
    if (b.list.kind != ListKind::None && b.text.empty()) {
        leaveListLevel(b, prof);
        return finish(d, s, removed, sel, p, ChangeKind::Other);
    }
    Block tail = splitTail(b, p.off, d.newId());
    bool heading = tail.style == StyleId::Title || (tail.style >= StyleId::H1 && tail.style <= StyleId::H6);
    if (heading && p.off == 0 && b.text.empty()) {
        // Enter before the first letter of a heading pushes it down: the empty line left above it is body
        // text in the document's body format, not one more heading
        b.style = StyleId::Normal;
        b.runs.clear();
        b.pf = ParaFmt{};
        b.list = {};
    }
    if (heading && tail.text.empty()) {
        // Enter at the end of a heading: body text follows, in the format of the body text above
        tail.style = StyleId::Normal;
        tail.runs.clear();
    }
    // a line above or below the paragraph stays with its text: the empty line Enter makes has none (ADR-0028)
    if (tail.text.empty()) { tail.pf.ruleTop = tail.pf.ruleBottom = {}; tail.pf.ruleColor = -1; }
    else if (b.text.empty()) { b.pf.ruleTop = b.pf.ruleBottom = {}; b.pf.ruleColor = -1; }
    s.blocks.insert(s.blocks.begin() + p.block + 1, std::move(tail));
    return finish(d, s, removed, sel, {p.block + 1, 0}, ChangeKind::Other);
}

Change editInsertBlock(Document& d, const Sel& sel, BlockKind kind, const Profile* prof) {
    d.ensureNotEmpty();
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    Seg s(d, a.block, e.block, prof);
    int removed = (int)s.blocks.size();
    Pos p = segDelete(s, s.local(a), s.local(e));
    Block mid;
    mid.id = d.newId();
    mid.kind = kind;
    if (kind == BlockKind::SectionBreak) mid.sect = d.firstSection;
    if (p.off == 0) {   // caret at a paragraph start: the block goes above it
        s.blocks.insert(s.blocks.begin() + p.block, mid);
        return finish(d, s, removed, sel, {p.block + 1, 0}, ChangeKind::Other);
    }
    Block tail = splitTail(s.blocks[(size_t)p.block], p.off, d.newId());
    s.blocks.insert(s.blocks.begin() + p.block + 1, mid);
    s.blocks.insert(s.blocks.begin() + p.block + 2, std::move(tail));
    return finish(d, s, removed, sel, {p.block + 2, 0}, ChangeKind::Other);
}

Change editPaste(Document& d, const Sel& sel, std::vector<Block> frag, const Profile* prof) {
    d.ensureNotEmpty();
    if (frag.empty()) return {};
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    Seg s(d, a.block, e.block, prof);
    int removed = (int)s.blocks.size();
    Pos p = segDelete(s, s.local(a), s.local(e));
    for (auto& b : frag) b.id = d.newId();
    Block& cur = s.blocks[(size_t)p.block];
    if (frag.size() == 1 && frag[0].isText()) {
        keepLook(prof, cur.style, frag[0]);   // a piece of a heading pasted into body text still looks like it
        insertRich(cur, p.off, frag[0]);
        return finish(d, s, removed, sel, {p.block, p.off + frag[0].length()}, ChangeKind::Other);
    }
    Block tail = splitTail(cur, p.off, d.newId());
    // first fragment paragraph joins the current one, the last one takes the tail
    size_t k = 0;
    if (frag[0].isText()) {
        bool curEmpty = cur.text.empty();
        if (curEmpty) { cur.style = frag[0].style; cur.pf = frag[0].pf; cur.list = frag[0].list; cur.runs.clear(); }
        else keepLook(prof, cur.style, frag[0]);
        insertRich(cur, cur.length(), frag[0]);
        k = 1;
    }
    int at = p.block + 1;
    for (; k < frag.size(); ++k) s.blocks.insert(s.blocks.begin() + at++, frag[k]);
    Block& last = s.blocks[(size_t)at - 1];
    Pos caret;
    if (last.isText() && at - 1 != p.block) {
        caret = {at - 1, last.length()};
        joinBlocks(prof, last, tail);
    } else {
        s.blocks.insert(s.blocks.begin() + at, tail);
        caret = {at, 0};
    }
    return finish(d, s, removed, sel, caret, ChangeKind::Other);
}

Change editCharFmt(Document& d, const Sel& sel, const std::function<void(CharFmt&)>& mutate) {
    if (sel.empty()) return {};
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    Seg s(d, a.block, e.block);
    int removed = (int)s.blocks.size();
    for (size_t i = 0; i < s.blocks.size(); ++i) {
        Block& b = s.blocks[i];
        if (!b.isText()) continue;
        int lo = (int)i == 0 ? a.off : 0;
        int hi = (int)i == (int)s.blocks.size() - 1 ? e.off : b.length();
        applyFmt(b, lo, hi, mutate);
    }
    Change c = finish(d, s, removed, sel, s.local(e), ChangeKind::Other);
    c.after = sel;
    return c;
}

Change editParagraphs(Document& d, const Sel& sel, const std::function<void(Block&)>& mutate) {
    d.ensureNotEmpty();
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    Seg s(d, a.block, e.block);
    int removed = (int)s.blocks.size();
    for (auto& b : s.blocks)
        if (b.isText()) mutate(b);
    Change c = finish(d, s, removed, sel, s.local(e), ChangeKind::Other);
    c.after = sel;
    return c;
}

Change editReplaceRange(Document& d, int first, int last, std::vector<Block> blocks, Sel after) {
    Seg s(d, first, last);
    int removed = (int)s.blocks.size();
    s.blocks = std::move(blocks);
    Change c = finish(d, s, removed, Sel(), {0, 0}, ChangeKind::Other);
    c.before = Sel(Pos{first, 0});
    c.after = Sel(clampPos(d, after.anchor), clampPos(d, after.focus));
    return c;
}

Change editMeta(Document& d, const Meta& m) {
    if (d.meta == m) return {};
    Op op;
    op.kind = Op::SetMeta;
    op.metaOld = d.meta;
    op.metaNew = m;
    applyOp(d, op);
    Change c;
    c.ops.push_back(std::move(op));
    return c;
}

Change editSection(Document& d, const SectionProps& sp) {
    if (d.firstSection == sp) return {};
    Op op;
    op.kind = Op::SetSection;
    op.sectOld = d.firstSection;
    op.sectNew = sp;
    applyOp(d, op);
    Change c;
    c.ops.push_back(std::move(op));
    return c;
}

Change editFloats(Document& d, std::vector<Float> floats) {
    if (d.floats == floats) return {};
    Op op;
    op.kind = Op::SetFloats;
    op.floatsOld = d.floats;
    op.floatsNew = std::move(floats);
    applyOp(d, op);
    Change c;
    c.ops.push_back(std::move(op));
    return c;
}

Change editProfile(Document& d, ProfileMode mode, const std::string& custom) {
    if (d.profile == mode && d.customProfile == custom) return {};
    Op op;
    op.kind = Op::SetProfile;
    op.profOld = d.profile;
    op.customOld = d.customProfile;
    op.profNew = mode;
    op.customNew = custom;
    applyOp(d, op);
    Change c;
    c.ops.push_back(std::move(op));
    return c;
}

Change editHyphenation(Document& d, bool on) {
    if (d.autoHyphen == on) return {};
    Op op;
    op.kind = Op::SetHyphen;
    op.hyphOld = d.autoHyphen;
    op.hyphNew = on;
    applyOp(d, op);
    Change c;
    c.ops.push_back(std::move(op));
    return c;
}

bool selectionAll(const Document& d, const Sel& sel, int8_t CharFmt::*field) {
    Pos a = clampPos(d, sel.start()), e = clampPos(d, sel.end());
    for (int i = a.block; i <= e.block; ++i) {
        const Block& b = d.blocks[(size_t)i];
        if (!b.isText()) continue;
        int lo = i == a.block ? a.off : 0, hi = i == e.block ? e.off : b.length();
        if (sel.empty()) return rangeAll(b, lo, lo, field);
        if (hi > lo && !rangeAll(b, lo, hi, field)) return false;
    }
    return true;
}

}  // namespace sc::doc
