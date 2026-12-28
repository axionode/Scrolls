#include "doc/model.h"

#include <algorithm>
#include <cctype>

namespace sc::doc {

static const char* const kStyleKeys[] = {"normal", "title", "h1", "h2", "h3", "h4", "h5", "h6", "quote", "code"};

const char* styleKey(StyleId s) { return kStyleKeys[std::min((int)s, (int)StyleId::Count - 1)]; }

StyleId styleFromKey(const std::string& k) {
    for (int i = 0; i < (int)StyleId::Count; ++i)
        if (k == kStyleKeys[i]) return (StyleId)i;
    return StyleId::Normal;
}

const char* const kMetaKeys[] = {"title", "subject", "author", "keywords", "description", "category", "status", "language",
                                 "company", "manager", "lastModifiedBy", "revision", "version", "template", "created",
                                 "modified", "printed", "application", "appVersion", "producer", "identifier"};
const int kMetaKeyCount = (int)(sizeof(kMetaKeys) / sizeof(kMetaKeys[0]));

bool Block::sameContent(const Block& o) const {
    return kind == o.kind && style == o.style && text == o.text && runs == o.runs && pf == o.pf && list == o.list &&
           sepKind == o.sepKind && sect == o.sect && cell == o.cell;
}

Block Document::makeParagraph(Text text, StyleId style) {
    Block b;
    b.id = newId();
    b.style = style;
    b.text = std::move(text);
    if (!b.text.empty()) b.runs.push_back({(int32_t)b.text.size(), {}});
    return b;
}

void Document::ensureNotEmpty() {
    if (blocks.empty()) blocks.push_back(makeParagraph());
}

int Document::find(uint64_t blockId) const {
    for (size_t i = 0; i < blocks.size(); ++i)
        if (blocks[i].id == blockId) return (int)i;
    return -1;
}

namespace {
CharFmt typingOnly(CharFmt f) {
    f.link.clear();   // typing after a link does not extend it
    f.img = 0;        // nor after a picture
    f.imgW = f.imgH = 0;
    return f;
}
}  // namespace

void normalizeRuns(Block& b) {
    int n = (int)b.text.size();
    // An empty paragraph keeps one run of length 0: its "paragraph mark" format, the one typing there gets
    // (Word keeps it the same way). Without it, deleting all text of a heading whose font was changed and
    // typing again went back to the style's font.
    if (n == 0) {
        if (b.runs.empty()) return;
        CharFmt f = typingOnly(b.runs.front().fmt);
        b.runs.assign(1, Run{0, f});
        return;
    }
    CharFmt fallback;
    for (auto& r : b.runs)
        if (r.len <= 0) { fallback = r.fmt; break; }
    std::vector<Run> out;
    out.reserve(b.runs.size());
    int total = 0;
    for (auto& r : b.runs) {
        if (r.len <= 0) continue;
        if (!out.empty() && out.back().fmt == r.fmt) out.back().len += r.len;
        else out.push_back(r);
        total += r.len;
    }
    if (total < n) {
        if (!out.empty()) out.back().len += n - total;
        else out.push_back({n, fallback});
    } else if (total > n) {
        int extra = total - n;
        while (extra > 0 && !out.empty()) {
            int take = std::min(extra, out.back().len);
            out.back().len -= take;
            extra -= take;
            if (out.back().len == 0) out.pop_back();
        }
    }
    b.runs = std::move(out);
}

CharFmt fmtAt(const Block& b, int pos) {
    if (b.runs.empty()) return {};
    int p = 0;
    // a character typed at pos continues the run that ends at pos (like Word), except at paragraph start
    for (auto& r : b.runs) {
        if (pos <= p + r.len && (pos > p || p == 0)) return typingOnly(r.fmt);
        p += r.len;
    }
    return typingOnly(b.runs.back().fmt);
}

void insertText(Block& b, int pos, const Text& t, const CharFmt& f) {
    if (t.empty()) return;
    pos = std::clamp(pos, 0, (int)b.text.size());
    b.text.insert((size_t)pos, t);
    std::vector<Run> out;
    int p = 0;
    bool done = false;
    for (auto& r : b.runs) {
        int rs = p, re = p + r.len;
        p = re;
        if (!done && pos >= rs && pos <= re) {
            if (pos > rs) out.push_back({pos - rs, r.fmt});
            out.push_back({(int32_t)t.size(), f});
            if (re > pos) out.push_back({re - pos, r.fmt});
            done = true;
        } else {
            out.push_back(r);
        }
    }
    if (!done) out.push_back({(int32_t)t.size(), f});
    b.runs = std::move(out);
    normalizeRuns(b);
}

void insertRich(Block& b, int pos, const Block& src) {
    pos = std::clamp(pos, 0, (int)b.text.size());
    int p = pos;
    int s = 0;
    for (auto& r : src.runs) {
        insertText(b, p, src.text.substr((size_t)s, (size_t)r.len), r.fmt);
        p += r.len;
        s += r.len;
    }
}

void eraseText(Block& b, int a, int e) {
    a = std::clamp(a, 0, (int)b.text.size());
    e = std::clamp(e, a, (int)b.text.size());
    if (a == e) return;
    // a paragraph that ends up empty keeps the format of its first erased character
    CharFmt mark;
    bool hadRuns = !b.runs.empty();
    {
        int p = 0;
        for (auto& r : b.runs) {
            if (a < p + r.len) { mark = r.fmt; break; }
            p += r.len;
        }
    }
    b.text.erase((size_t)a, (size_t)(e - a));
    if (b.text.empty()) {
        b.runs.clear();
        if (hadRuns) b.runs.push_back({0, typingOnly(mark)});
        return;
    }
    std::vector<Run> out;
    int p = 0;
    for (auto& r : b.runs) {
        int rs = p, re = p + r.len;
        p = re;
        int keep = r.len - std::max(0, std::min(re, e) - std::max(rs, a));
        if (keep > 0) out.push_back({keep, r.fmt});
    }
    b.runs = std::move(out);
    normalizeRuns(b);
}

Block sliceBlock(const Block& b, int a, int e) {
    Block out = b;
    out.text = b.text.substr((size_t)a, (size_t)(e - a));
    out.runs.clear();
    int p = 0;
    for (auto& r : b.runs) {
        int rs = p, re = p + r.len;
        p = re;
        int lo = std::max(rs, a), hi = std::min(re, e);
        if (hi > lo) out.runs.push_back({hi - lo, r.fmt});
    }
    normalizeRuns(out);
    return out;
}

Block splitTail(Block& b, int pos, uint64_t newId) {
    pos = std::clamp(pos, 0, (int)b.text.size());
    Block tail = sliceBlock(b, pos, (int)b.text.size());
    tail.id = newId;
    tail.version = 0;
    // a paragraph split at its very end gives the new empty paragraph the typing format at the split
    if (tail.text.empty()) {
        tail.runs.clear();
        if (!b.runs.empty()) tail.runs.push_back({0, fmtAt(b, pos)});
    }
    eraseText(b, pos, (int)b.text.size());
    tail.pf.pageBreakBefore = -1;
    return tail;
}

void appendBlock(Block& dst, const Block& src) {
    // Both sides cover their text with runs first: text without runs of its own took the last format
    // of dst, so a plain line joined to a bold one turned bold.
    Block s = src;
    normalizeRuns(s);
    if (s.text.empty()) {
        if (dst.text.empty() && dst.runs.empty()) dst.runs = s.runs;
        return;
    }
    normalizeRuns(dst);
    if (dst.text.empty()) dst.runs.clear();   // an empty paragraph's mark format gives way to the text
    else if (dst.runs.empty()) dst.runs.push_back({(int32_t)dst.text.size(), {}});
    dst.text += s.text;
    for (auto& r : s.runs) dst.runs.push_back(r);
    normalizeRuns(dst);
}

bool rangeAll(const Block& b, int a, int e, int8_t CharFmt::*field) {
    if (a >= e) {
        CharFmt f = fmtAt(b, a);
        return f.*field == 1;
    }
    int p = 0;
    for (auto& r : b.runs) {
        int rs = p, re = p + r.len;
        p = re;
        if (re <= a || rs >= e) continue;
        if (r.fmt.*field != 1) return false;
    }
    return true;
}

static bool isCombining(char32_t c) {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x20D0 && c <= 0x20FF) ||
           (c >= 0xFE20 && c <= 0xFE2F) || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F);
}

int prevCluster(const Text& t, int pos) {
    if (pos <= 0) return 0;
    int p = pos - 1;
    if (p > 0 && isLowSurrogate(t[(size_t)p]) && isHighSurrogate(t[(size_t)p - 1])) --p;
    while (p > 0 && isCombining(t[(size_t)p])) {
        --p;
        if (p > 0 && isLowSurrogate(t[(size_t)p]) && isHighSurrogate(t[(size_t)p - 1])) --p;
    }
    return p;
}

int nextCluster(const Text& t, int pos) {
    int n = (int)t.size();
    if (pos >= n) return n;
    int len = 1;
    codePointAt(t, (size_t)pos, &len);
    int p = pos + len;
    while (p < n) {
        int l2 = 1;
        char32_t c = codePointAt(t, (size_t)p, &l2);
        if (!isCombining(c)) break;
        p += l2;
    }
    return p;
}

bool isWordChar(char32_t c) {
    if (c < 128) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    if (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) return true;   // Latin-1 letters, Latin Extended
    if (c >= 0x0370 && c <= 0x052F) return true;                                  // Greek, Cyrillic
    if (isCombining(c)) return true;
    if (c >= 0x0590 && c <= 0x07FF) return true;                                  // Hebrew, Arabic
    if (c >= 0x3040 && c <= 0x9FFF) return true;                                  // CJK
    return false;
}

int wordStart(const Text& t, int pos) {
    int p = std::clamp(pos, 0, (int)t.size());
    while (p > 0) {
        int q = prevCluster(t, p);
        char32_t c = codePointAt(t, (size_t)q);
        bool inner = (c == '\'' || c == 0x2019 || c == '-') && q > 0 && isWordChar(codePointAt(t, (size_t)prevCluster(t, q)));
        if (!isWordChar(c) && !inner) break;
        p = q;
    }
    return p;
}

int wordEnd(const Text& t, int pos) {
    int n = (int)t.size();
    int p = std::clamp(pos, 0, n);
    while (p < n) {
        char32_t c = codePointAt(t, (size_t)p);
        int q = nextCluster(t, p);
        bool inner = (c == '\'' || c == 0x2019 || c == '-') && q < n && isWordChar(codePointAt(t, (size_t)q));
        if (!isWordChar(c) && !inner) break;
        p = q;
    }
    return p;
}

uint64_t Document::addMedia(Media m) {
    for (auto& [id, e] : media)
        if (e.mime == m.mime && e.data == m.data) return id;
    uint64_t id = newId();
    media.emplace(id, std::move(m));
    return id;
}

std::vector<int> parsePageList(const std::string& s) {
    std::vector<int> out;
    size_t i = 0;
    auto num = [&](int& v) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size() || !isdigit((unsigned char)s[i])) return false;
        v = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) { v = std::min(100000, v * 10 + (s[i] - '0')); ++i; }
        return true;
    };
    while (i < s.size()) {
        int a, b;
        if (!num(a)) { ++i; continue; }
        b = a;
        while (i < s.size() && s[i] == ' ') ++i;
        if (i < s.size() && (s[i] == '-' || s[i] == '\xE2')) {   // hyphen or the first byte of an en dash
            if (s[i] == '\xE2') i += 3; else ++i;
            if (!num(b)) b = a;
        }
        if (b < a) std::swap(a, b);
        for (int k = a; k <= b && out.size() < 10000; ++k) out.push_back(k);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const char16_t kPageField[] = u"{PAGE}";
const char16_t kPagesField[] = u"{PAGES}";

std::vector<HfPiece> splitPageFields(const Text& line) {
    std::vector<HfPiece> out;
    const Text page = kPageField, pages = kPagesField;
    size_t i = 0;
    Text lit;
    while (i < line.size()) {
        int field = 0;
        size_t len = 0;
        if (line.compare(i, pages.size(), pages) == 0) { field = 2; len = pages.size(); }
        else if (line.compare(i, page.size(), page) == 0) { field = 1; len = page.size(); }
        if (!field) { lit += line[i++]; continue; }
        if (!lit.empty()) { out.push_back({lit, 0}); lit.clear(); }
        out.push_back({Text(), field});
        i += len;
    }
    if (!lit.empty()) out.push_back({lit, 0});
    return out;
}

bool hasPageField(const Text& t) { return t.find(kPageField) != Text::npos || t.find(kPagesField) != Text::npos; }

Text expandPageFields(const Text& t, int page, int pages) {
    if (!hasPageField(t)) return t;
    Text out;
    size_t i = 0;
    while (i <= t.size()) {
        size_t e = t.find(u'\n', i);
        if (e == Text::npos) e = t.size();
        for (auto& p : splitPageFields(t.substr(i, e - i))) {
            if (p.field == 0) out += p.text;
            else out += textOf(std::to_string(p.field == 1 ? page : pages));
        }
        if (e < t.size()) out += u'\n';
        i = e + 1;
    }
    return out;
}

bool floatOnPage(const Float& f, int page, int count) {
    switch (f.rule) {
        case FloatRule::Here: return false;
        case FloatRule::Page: return page == f.page;
        case FloatRule::All: return true;
        case FloatRule::List: {
            for (int p : parsePageList(f.pages)) if (p == page) return true;
            return false;
        }
        case FloatRule::First: return page == 1;
        case FloatRule::Last: return page == count;
        case FloatRule::AllButFirst: return page > 1;
        case FloatRule::Even: return page % 2 == 0;
        case FloatRule::Odd: return page % 2 == 1;
    }
    return false;
}

}  // namespace sc::doc
