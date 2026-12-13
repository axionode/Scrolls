#include "doc/lists.h"

#include <algorithm>
#include <string>

namespace sc::doc {

namespace {

Text roman(int n, bool upper) {
    static const int v[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
    static const char* s[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
    std::string out;
    for (int i = 0; i < 13 && n > 0; ++i)
        while (n >= v[i]) { out += s[i]; n -= v[i]; }
    if (upper) for (auto& c : out) c = (char)toupper(c);
    return textOf(out);
}

Text letters(int n, bool upper) {
    std::string out;
    while (n > 0) { --n; out.insert(out.begin(), (char)((upper ? 'A' : 'a') + n % 26)); n /= 26; }
    return textOf(out);
}

bool isSpace(char16_t c) { return c == u' ' || c == u'\t' || c == 0x00A0; }
bool isDigit(char16_t c) { return c >= u'0' && c <= u'9'; }
bool isLetterAZ(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }
bool isCyr(char16_t c) { return c >= 0x0410 && c <= 0x044F; }

}  // namespace

Text numberLabel(ListKind kind, int n, int level) {
    static const char16_t bullets[] = {0x2022, 0x25E6, 0x25AA};
    switch (kind) {
        case ListKind::Bullet: return Text(1, bullets[level % 3]);
        case ListKind::Decimal: return textOf(std::to_string(n)) + u".";
        case ListKind::LowerLetter: return letters(n, false) + u")";
        case ListKind::UpperLetter: return letters(n, true) + u".";
        case ListKind::LowerRoman: return roman(n, false) + u".";
        case ListKind::UpperRoman: return roman(n, true) + u".";
        default: return {};
    }
}

std::vector<Text> listLabels(const std::vector<Block>& blocks) {
    std::vector<Text> out(blocks.size());
    // counters per (list id, level); a deeper level restarts when a shallower item appears
    struct Counter { uint32_t id; int n[9]; };
    std::vector<Counter> cs;
    for (size_t i = 0; i < blocks.size(); ++i) {
        const Block& b = blocks[i];
        if (!b.isText() || b.list.kind == ListKind::None) continue;
        Counter* c = nullptr;
        for (auto& x : cs) if (x.id == b.list.id) c = &x;
        if (!c) { cs.push_back({b.list.id, {}}); c = &cs.back(); for (int& v : c->n) v = 0; }
        int lv = std::min<int>(b.list.level, 8);
        if (c->n[lv] == 0) c->n[lv] = b.list.start - 1;
        c->n[lv]++;
        for (int k = lv + 1; k < 9; ++k) c->n[k] = 0;
        out[i] = numberLabel(b.list.kind, c->n[lv], lv);
    }
    return out;
}

int typedMarker(const Text& t, bool* numbered) {
    if (numbered) *numbered = false;
    size_t i = 0;
    while (i < t.size() && isSpace(t[i])) ++i;
    if (i >= t.size()) return 0;
    size_t start = i;
    char16_t c = t[i];
    static const char16_t bullets[] = {0x2022, 0x25CF, 0x25AA, 0x25A0, 0x25E6, 0x25CB, 0x2023, 0x2043, 0x2219, 0x00B7,
                                       u'-', 0x2013, 0x2014, u'*', u'+', u'>', 0x2713, 0x2714, 0x2610, 0x2611, 0x2612,
                                       0xF0B7, 0xF0A7, 0xF076, 0xF0D8};
    bool bullet = std::find(std::begin(bullets), std::end(bullets), c) != std::end(bullets);
    if (bullet) {
        ++i;
    } else if (c == u'[' && i + 2 < t.size() && t[i + 2] == u']' && (t[i + 1] == u' ' || t[i + 1] == u'x' || t[i + 1] == u'X')) {
        i += 3;
    } else if (c == u'(' && i + 2 < t.size() && isDigit(t[i + 1])) {
        size_t j = i + 1;
        while (j < t.size() && isDigit(t[j])) ++j;
        if (j >= t.size() || t[j] != u')') return 0;
        i = j + 1;
        if (numbered) *numbered = true;
    } else if (isDigit(c)) {
        size_t j = i;
        // 1.  1)  1.2.  1.2.3)
        while (j < t.size() && isDigit(t[j])) {
            while (j < t.size() && isDigit(t[j])) ++j;
            if (j < t.size() && t[j] == u'.' && j + 1 < t.size() && isDigit(t[j + 1])) ++j;
            else break;
        }
        if (j - i > 3 && t.substr(i, j - i).find(u'.') == Text::npos) return 0;   // a year or amount, not a marker
        if (j >= t.size() || (t[j] != u'.' && t[j] != u')')) return 0;
        i = j + 1;
        if (numbered) *numbered = true;
    } else if ((isLetterAZ(c) || isCyr(c)) && i + 1 < t.size() && (t[i + 1] == u')' || t[i + 1] == u'.')) {
        // a) б) A.  (single letter); roman numerals up to 4 letters: iv) XII.
        i += 2;
        if (numbered) *numbered = true;
    } else {
        size_t j = i;
        bool upper = Text(u"IVXLC").find(t[i]) != Text::npos;
        const Text set = upper ? Text(u"IVXLC") : Text(u"ivxlc");
        while (j < t.size() && j - i < 4 && set.find(t[j]) != Text::npos) ++j;
        if (j == i || j >= t.size() || (t[j] != u'.' && t[j] != u')')) return 0;
        i = j + 1;
        if (numbered) *numbered = true;
    }
    if (i >= t.size() || !isSpace(t[i])) return 0;   // a marker is followed by a space or tab
    while (i < t.size() && isSpace(t[i])) ++i;
    if (i >= t.size()) return 0;                     // marker alone is not a list item
    (void)start;
    return (int)i;
}

ListResult listsToDashes(std::vector<Block>& blocks, const ListOptions& o) {
    ListResult res;
    std::vector<Text> labels = listLabels(blocks);
    // typed markers count only in runs of 2+ consecutive candidates, headings are never touched
    std::vector<int> typedLen(blocks.size(), 0);
    std::vector<bool> typedNum(blocks.size(), false);
    if (o.typed) {
        for (size_t i = 0; i < blocks.size(); ++i) {
            const Block& b = blocks[i];
            if (!b.isText() || b.list.kind != ListKind::None || (b.style != StyleId::Normal && b.style != StyleId::Quote)) continue;
            bool num = false;
            typedLen[i] = typedMarker(b.text, &num);
            typedNum[i] = num;
            // a line that already starts with the target dash is done (keeps the command idempotent)
            if (typedLen[i] && b.text.size() >= 2 && b.text[0] == o.dash && b.text[1] == u' ' &&
                b.text.find_first_not_of(u' ', 1) == 2)
                typedLen[i] = -1;
        }
        std::vector<int> keep = typedLen;
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (!typedLen[i]) continue;
            bool prev = i > 0 && (typedLen[i - 1] || blocks[i - 1].list.kind != ListKind::None);
            bool next = i + 1 < blocks.size() && (typedLen[i + 1] || blocks[i + 1].list.kind != ListKind::None);
            if (!prev && !next) keep[i] = 0;
        }
        for (auto& v : keep) if (v < 0) v = 0;   // finished dash lines count as neighbours but are not converted
        typedLen = keep;
    }
    for (size_t i = 0; i < blocks.size(); ++i) {
        Block& b = blocks[i];
        if (!b.isText()) continue;
        bool real = b.list.kind != ListKind::None;
        if (!real && !typedLen[i]) continue;
        bool numbered = real ? b.list.kind != ListKind::Bullet : typedNum[i];
        if (numbered && o.numbered == 2) continue;
        int level = real ? b.list.level : 0;
        if (!real) {
            // leading spaces of a typed item hint at nesting: every 2 spaces or a tab is a level
            int sp = 0;
            for (char16_t c : b.text) { if (c == u' ') sp += 1; else if (c == u'\t') sp += 2; else break; }
            level = std::min(8, sp / 2);
        }
        Text prefix;
        if (numbered && o.numbered == 1) prefix = real ? labels[i] + u" " : b.text.substr(0, (size_t)typedLen[i]);
        else prefix = Text(1, o.dash) + u" ";
        if (!real) {
            eraseText(b, 0, typedLen[i]);
            res.typed++;
            if (numbered && o.numbered == 1) {
                // keep the typed number as it was, trimmed
                size_t k = 0;
                while (k < prefix.size() && (prefix[k] == u' ' || prefix[k] == u'\t')) ++k;
                prefix = prefix.substr(k);
                while (!prefix.empty() && (prefix.back() == u' ' || prefix.back() == u'\t')) prefix.pop_back();
                prefix += u" ";
            }
        }
        CharFmt f = b.runs.empty() ? CharFmt{} : b.runs.front().fmt;
        insertText(b, 0, prefix, f);
        b.list = {};
        if (o.keepNesting && level > 0) b.pf.indentL = o.indentStep * level;
        else if (real) b.pf.indentL = kUnset;
        b.pf.firstLine = kUnset;
        res.converted++;
    }
    return res;
}

int typedToRealLists(std::vector<Block>& blocks, uint32_t& nextListId) {
    int n = 0;
    uint32_t curId = 0;
    ListKind curKind = ListKind::None;
    for (auto& b : blocks) {
        if (!b.isText() || b.list.kind != ListKind::None || b.style != StyleId::Normal) { curId = 0; continue; }
        const Text& t = b.text;
        size_t i = 0;
        while (i < t.size() && t[i] == u' ') ++i;
        int level = std::min<int>(8, (int)i / 2);
        ListKind kind = ListKind::None;
        size_t len = 0;
        if (i + 1 < t.size() && (t[i] == u'-' || t[i] == u'*' || t[i] == u'+') && t[i + 1] == u' ') { kind = ListKind::Bullet; len = i + 2; }
        else if (i < t.size() && isDigit(t[i])) {
            size_t j = i;
            while (j < t.size() && isDigit(t[j])) ++j;
            if (j + 1 < t.size() && (t[j] == u'.' || t[j] == u')') && t[j + 1] == u' ' && j - i <= 3) { kind = ListKind::Decimal; len = j + 2; }
        }
        if (kind == ListKind::None) { curId = 0; continue; }
        if (!curId || curKind != kind) { curId = nextListId++; curKind = kind; }
        eraseText(b, 0, (int)len);
        b.list = {kind, (uint8_t)level, curId, 1};
        ++n;
    }
    return n;
}

}  // namespace sc::doc
