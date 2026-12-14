#include "doc/cleanup.h"

#include <algorithm>

namespace sc::doc {

namespace {

const RuleInfo kRules[] = {
    {Rule::S1ZeroWidth, "s1_zero_width", 1, 1},      {Rule::S2Tags, "s2_tags", 1, 1},
    {Rule::S3Bidi, "s3_bidi", 1, 1},                 {Rule::S4SoftHyphen, "s4_soft_hyphen", 1, 1},
    {Rule::S5Controls, "s5_controls", 1, 1},         {Rule::S6Spaces, "s6_spaces", 1, 0},
    {Rule::S7MixedScripts, "s7_mixed_scripts", 1, 0},
    {Rule::W1MultiSpace, "w1_multi_space", 1, 1},    {Rule::W2EdgeSpace, "w2_edge_space", 1, 1},
    {Rule::W3PunctSpace, "w3_punct_space", 1, 1},    {Rule::W4TabToSpace, "w4_tab_to_space", 1, -1},
    {Rule::W5MultiTab, "w5_multi_tab", -1, 1},       {Rule::W6LineBreaks, "w6_line_breaks", 1, 0},
    {Rule::P1Empty, "p1_empty", 1, 1},               {Rule::P2JoinLines, "p2_join_lines", 1, 0},
    {Rule::P3Dehyphen, "p3_dehyphen", 1, 0},
    {Rule::M1Markdown, "m1_markdown", 1, 1},         {Rule::M2Html, "m2_html", 1, 1},
    {Rule::M3TypedMarkers, "m3_typed_markers", 1, 0}, {Rule::M4RealLists, "m4_real_lists", 1, -1},
    {Rule::F1CharFmt, "f1_char_fmt", 1, -1},         {Rule::F2KeepSupSub, "f2_keep_sup_sub", 1, -1},
    {Rule::F3Styles, "f3_styles", 1, -1},            {Rule::F4KeepHeadings, "f4_keep_headings", 0, -1},
    {Rule::F5ParaFmt, "f5_para_fmt", 1, -1},         {Rule::F6Links, "f6_links", 1, -1},
    {Rule::F11Classic, "f11_classic", 1, -1},
    {Rule::T1EmDash, "t1_em_dash", 1, 0},            {Rule::T2SpacedHyphen, "t2_spaced_hyphen", 0, 0},
    {Rule::T3Quotes, "t3_quotes", 0, 0},             {Rule::T4Ellipsis, "t4_ellipsis", 0, 0},
};
static_assert(sizeof(kRules) / sizeof(kRules[0]) == (size_t)Rule::Count, "rule table");

// ---- character buffer: text plus a format index per UTF-16 unit
struct Buf {
    Text t;
    std::vector<uint16_t> f;
    std::vector<CharFmt> table;

    static Buf of(const Block& b) {
        Buf x;
        x.t = b.text;
        x.f.reserve(b.text.size());
        for (auto& r : b.runs) {
            uint16_t idx = x.idx(r.fmt);
            for (int k = 0; k < r.len; ++k) x.f.push_back(idx);
        }
        x.f.resize(x.t.size(), x.idx(CharFmt{}));
        return x;
    }
    uint16_t idx(const CharFmt& c) {
        for (size_t i = 0; i < table.size(); ++i) if (table[i] == c) return (uint16_t)i;
        table.push_back(c);
        return (uint16_t)(table.size() - 1);
    }
    void store(Block& b) const {
        b.text = t;
        b.runs.clear();
        for (size_t i = 0; i < t.size(); ++i) {
            const CharFmt& c = table[f[i]];
            if (!b.runs.empty() && b.runs.back().fmt == c) b.runs.back().len++;
            else b.runs.push_back({1, c});
        }
        normalizeRuns(b);
    }
    void push(char16_t c, uint16_t fi) { t.push_back(c); f.push_back(fi); }
    uint16_t with(uint16_t base, const CharFmt& add) {
        CharFmt c = table[base];
        if (add.bold == 1) c.bold = 1;
        if (add.italic == 1) c.italic = 1;
        if (add.underline == 1) c.underline = 1;
        if (add.strike == 1) c.strike = 1;
        if (add.vert > 0) c.vert = add.vert;
        if (!add.font.empty()) c.font = add.font;
        if (!add.link.empty()) c.link = add.link;
        return idx(c);
    }
};

bool isSpaceLike(char16_t c) { return c == u' ' || c == u'\t'; }
bool isOddSpace(char16_t c) {
    return c == 0x00A0 || c == 0x202F || (c >= 0x2000 && c <= 0x200A) || c == 0x205F || c == 0x3000 || c == 0x1680;
}
bool isEmoji(char32_t c) { return c >= 0x1F000 || (c >= 0x2600 && c <= 0x27BF) || c == 0x2764; }
bool isLatinLetter(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }
bool isCyrLetter(char16_t c) { return (c >= 0x0400 && c <= 0x04FF); }
bool isLower(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= 0x0430 && c <= 0x045F) || (c >= 0x00DF && c <= 0x00FF); }
bool isAlnum(char16_t c) { return isWordChar(c) && c != u'_'; }

// Latin/Cyrillic look-alike letters (S7)
const char16_t kLat[] = u"aceopxyABCEHKMOPTX";
const char16_t kCyr[] = u"асеорхуАВСЕНКМОРТХ";

// ---------------------------------------------------------------- character passes

// S1-S6 in one pass
void passInvisible(Buf& b, const CleanupOptions& o, CleanupReport& rep, bool paraStart) {
    Buf out;
    out.table = b.table;
    bool on1 = o.on[(int)Rule::S1ZeroWidth], on2 = o.on[(int)Rule::S2Tags], on3 = o.on[(int)Rule::S3Bidi];
    bool on4 = o.on[(int)Rule::S4SoftHyphen], on5 = o.on[(int)Rule::S5Controls], on6 = o.on[(int)Rule::S6Spaces];
    size_t n = b.t.size();
    for (size_t i = 0; i < n;) {
        int len = 1;
        char32_t cp = codePointAt(b.t, i, &len);
        uint16_t fi = b.f[i];
        auto drop = [&](Rule r) { rep.count[(int)r]++; i += (size_t)len; };
        if (on1 && (cp == 0x200B || cp == 0x2060 || cp == 0xFEFF || cp == 0x180E || cp == 0x034F || cp == 0x200C)) { drop(Rule::S1ZeroWidth); continue; }
        if (on1 && cp == 0x200D) {
            int pl = 1;
            char32_t prev = i > 0 ? codePointAt(b.t, i - 1 - (i >= 2 && isLowSurrogate(b.t[i - 1]) ? 1 : 0), &pl) : 0;
            char32_t next = i + 1 < n ? codePointAt(b.t, i + 1) : 0;
            if (!(isEmoji(prev) && isEmoji(next))) { drop(Rule::S1ZeroWidth); continue; }
        }
        if (on2 && cp >= 0xE0000 && cp <= 0xE007F) { drop(Rule::S2Tags); continue; }
        if (on3 && (cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0x061C)) {
            drop(Rule::S3Bidi);
            continue;
        }
        if (on4 && cp == 0x00AD) { drop(Rule::S4SoftHyphen); continue; }
        if (on5) {
            // a picture keeps its place when formatting is kept (mode B); plain text has no pictures
            bool picture = cp == kObject && fi < b.table.size() && b.table[fi].img && !o.modeA;
            if (!picture && ((cp < 0x20 && cp != u'\t') || (cp >= 0x80 && cp <= 0x9F) || cp == kObject)) { drop(Rule::S5Controls); continue; }
            if (cp >= 0xE000 && cp <= 0xF8FF) {
                bool marker = cp == 0xF0B7 || cp == 0xF0A7 || cp == 0xF076 || cp == 0xF0D8;
                bool atStart = paraStart && out.t.find_first_not_of(u" \t") == Text::npos;
                rep.count[(int)Rule::S5Controls]++;
                if (marker && atStart) out.push(0x2022, fi);
                i += (size_t)len;
                continue;
            }
        }
        if (on6 && cp < 0x10000 && isOddSpace((char16_t)cp)) {
            rep.count[(int)Rule::S6Spaces]++;
            out.push(u' ', fi);
            i += 1;
            continue;
        }
        for (int k = 0; k < len; ++k) out.push(b.t[i + (size_t)k], b.f[i + (size_t)k]);
        i += (size_t)len;
    }
    b = std::move(out);
}

void passMixedScripts(Buf& b, CleanupReport& rep) {
    size_t n = b.t.size();
    for (size_t i = 0; i < n;) {
        if (!isLatinLetter(b.t[i]) && !isCyrLetter(b.t[i])) { ++i; continue; }
        size_t j = i;
        int lat = 0, cyr = 0;
        while (j < n && (isLatinLetter(b.t[j]) || isCyrLetter(b.t[j]))) { (isLatinLetter(b.t[j]) ? lat : cyr)++; ++j; }
        if (lat && cyr) {
            bool toCyr = cyr >= lat;
            const char16_t* from = toCyr ? kLat : kCyr;
            const char16_t* to = toCyr ? kCyr : kLat;
            bool all = true;
            for (size_t k = i; k < j && all; ++k) {
                bool minority = toCyr ? isLatinLetter(b.t[k]) : isCyrLetter(b.t[k]);
                if (minority && !std::char_traits<char16_t>::find(from, 18, b.t[k])) all = false;
            }
            if (all) {
                for (size_t k = i; k < j; ++k) {
                    const char16_t* p = std::char_traits<char16_t>::find(from, 18, b.t[k]);
                    if (p) b.t[k] = to[p - from];
                }
                rep.count[(int)Rule::S7MixedScripts]++;
            }
        }
        i = j;
    }
}

// M2: HTML tags and entities that came in as text
void passHtml(Buf& b, bool modeB, CleanupReport& rep) {
    if (b.t.find(u'<') == Text::npos && b.t.find(u'&') == Text::npos) return;
    Buf out;
    out.table = b.table;
    struct Open { char16_t tag; size_t start; };
    std::vector<Open> open;
    size_t n = b.t.size();
    auto lowerAt = [&](size_t k) { char16_t c = b.t[k]; return (c >= u'A' && c <= u'Z') ? (char16_t)(c + 32) : c; };
    for (size_t i = 0; i < n;) {
        char16_t c = b.t[i];
        if (c == u'&') {
            size_t semi = b.t.find(u';', i);
            if (semi != Text::npos && semi - i <= 10) {
                std::string name;
                for (size_t k = i + 1; k < semi; ++k) name.push_back((char)b.t[k]);
                char32_t v = 0;
                if (name == "nbsp") v = ' ';
                else if (name == "amp") v = '&';
                else if (name == "lt") v = '<';
                else if (name == "gt") v = '>';
                else if (name == "quot") v = '"';
                else if (name == "apos" || name == "#39") v = '\'';
                else if (name == "mdash") v = 0x2014;
                else if (name == "ndash") v = 0x2013;
                else if (name == "laquo") v = 0xAB;
                else if (name == "raquo") v = 0xBB;
                else if (name == "hellip") v = 0x2026;
                else if (name.size() > 1 && name[0] == '#') {
                    bool hex = name.size() > 2 && (name[1] == 'x' || name[1] == 'X');
                    const char* s = name.c_str() + (hex ? 2 : 1);
                    char* end = nullptr;
                    unsigned long x = strtoul(s, &end, hex ? 16 : 10);
                    if (end && *end == 0 && x > 0 && x < 0x110000) v = (char32_t)x;
                }
                if (v) {
                    Text tmp;
                    appendCodePoint(tmp, v);
                    for (char16_t u : tmp) out.push(u, b.f[i]);
                    rep.count[(int)Rule::M2Html]++;
                    i = semi + 1;
                    continue;
                }
            }
        }
        if (c == u'<') {
            size_t close = b.t.find(u'>', i);
            if (close != Text::npos && close - i <= 120) {
                size_t k = i + 1;
                bool end = k < close && b.t[k] == u'/';
                if (end) ++k;
                std::string name;
                while (k < close && ((lowerAt(k) >= u'a' && lowerAt(k) <= u'z') || (lowerAt(k) >= u'0' && lowerAt(k) <= u'9')))
                    name.push_back((char)lowerAt(k++));
                static const char* known[] = {"b", "strong", "i", "em", "u", "s", "strike", "del", "p", "span", "div",
                                              "br", "font", "sup", "sub", "a", "li", "ul", "ol", "h1", "h2", "h3", "hr"};
                bool isKnown = false;
                for (auto* kn : known) if (name == kn) isKnown = true;
                bool tail = k == close || b.t[k] == u' ' || b.t[k] == u'/';
                if (isKnown && tail) {
                    rep.count[(int)Rule::M2Html]++;
                    if (name == "br") out.push(kLineBreak, b.f[i]);
                    char16_t tag = 0;
                    if (name == "b" || name == "strong") tag = u'b';
                    else if (name == "i" || name == "em") tag = u'i';
                    else if (name == "u") tag = u'u';
                    else if (name == "s" || name == "strike" || name == "del") tag = u's';
                    if (modeB && tag) {
                        if (!end) open.push_back({tag, out.t.size()});
                        else {
                            for (size_t q = open.size(); q-- > 0;) {
                                if (open[q].tag != tag) continue;
                                CharFmt add;
                                if (tag == u'b') add.bold = 1;
                                if (tag == u'i') add.italic = 1;
                                if (tag == u'u') add.underline = 1;
                                if (tag == u's') add.strike = 1;
                                for (size_t z = open[q].start; z < out.t.size(); ++z) out.f[z] = out.with(out.f[z], add);
                                open.erase(open.begin() + (long)q);
                                break;
                            }
                        }
                    }
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push(c, b.f[i]);
        ++i;
    }
    b = std::move(out);
}

// M1 inline Markdown. Recursive: inner text of **…** can hold *…*.
void mdInline(const Buf& in, size_t a, size_t e, Buf& out, const CharFmt& add, bool modeB, int& count) {
    auto emit = [&](size_t k) {
        uint16_t fi = out.idx(in.table[in.f[k]]);
        if (modeB && !(add == CharFmt{})) fi = out.with(fi, add);
        out.push(in.t[k], fi);
    };
    auto findClose = [&](size_t from, const Text& delim) -> size_t {
        size_t p = in.t.find(delim, from);
        return (p == Text::npos || p + delim.size() > e) ? Text::npos : p;
    };
    for (size_t i = a; i < e;) {
        char16_t c = in.t[i];
        char16_t nx = i + 1 < e ? in.t[i + 1] : 0;
        if (c == u'\\' && nx && Text(u"*_`#[]()~>-+!\\").find(nx) != Text::npos) { emit(i + 1); i += 2; ++count; continue; }
        if (c == u'`') {
            size_t j = findClose(i + 1, u"`");
            if (j != Text::npos && j > i + 1) {
                CharFmt code = add;
                code.font = "JetBrains Mono";
                for (size_t k = i + 1; k < j; ++k) {
                    uint16_t fi = out.idx(in.table[in.f[k]]);
                    if (modeB) fi = out.with(fi, code);
                    out.push(in.t[k], fi);
                }
                i = j + 1;
                ++count;
                continue;
            }
        }
        if (c == u'!' && nx == u'[') {
            size_t rb = findClose(i + 2, u"](");
            size_t rp = rb == Text::npos ? Text::npos : findClose(rb + 2, u")");
            if (rp != Text::npos && in.t.substr(rb + 2, rp - rb - 2).find(u' ') == Text::npos) { i = rp + 1; ++count; continue; }
        }
        if (c == u'[') {
            size_t rb = findClose(i + 1, u"](");
            size_t rp = rb == Text::npos ? Text::npos : findClose(rb + 2, u")");
            if (rp != Text::npos && rb > i + 1 && in.t.substr(rb + 2, rp - rb - 2).find(u' ') == Text::npos) {
                CharFmt link = add;
                link.link = utf8Of(in.t.substr(rb + 2, rp - rb - 2));
                mdInline(in, i + 1, rb, out, link, modeB, count);
                i = rp + 1;
                ++count;
                continue;
            }
        }
        if ((c == u'*' || c == u'_') && nx == c) {
            Text delim(2, c);
            size_t j = findClose(i + 2, delim);
            bool ok = j != Text::npos && j > i + 2 && in.t[i + 2] != u' ' && in.t[j - 1] != u' ';
            if (ok && c == u'_' && i > a && isAlnum(in.t[i - 1])) ok = false;
            if (ok) {
                CharFmt bold = add;
                bold.bold = 1;
                mdInline(in, i + 2, j, out, bold, modeB, count);
                i = j + 2;
                ++count;
                continue;
            }
        }
        if (c == u'~' && nx == u'~') {
            size_t j = findClose(i + 2, u"~~");
            if (j != Text::npos && j > i + 2) {
                CharFmt st = add;
                st.strike = 1;
                mdInline(in, i + 2, j, out, st, modeB, count);
                i = j + 2;
                ++count;
                continue;
            }
        }
        if ((c == u'*' || c == u'_') && nx && nx != u' ' && nx != c) {
            bool okOpen = !(c == u'_' && i > a && isAlnum(in.t[i - 1]));
            if (okOpen) {
                size_t j = i + 1;
                while (true) {
                    j = in.t.find(c, j);
                    if (j == Text::npos || j >= e) { j = Text::npos; break; }
                    bool closeOk = in.t[j - 1] != u' ' && !(j + 1 < e && in.t[j + 1] == c) && !(c == u'_' && j + 1 < e && isAlnum(in.t[j + 1]));
                    if (closeOk) break;
                    ++j;
                }
                if (j != Text::npos && j > i + 1) {
                    CharFmt it = add;
                    it.italic = 1;
                    mdInline(in, i + 1, j, out, it, modeB, count);
                    i = j + 1;
                    ++count;
                    continue;
                }
            }
        }
        emit(i);
        ++i;
    }
}

void passSpaces(Buf& b, const CleanupOptions& o, CleanupReport& rep) {
    bool w1 = o.on[(int)Rule::W1MultiSpace], w2 = o.on[(int)Rule::W2EdgeSpace], w3 = o.on[(int)Rule::W3PunctSpace];
    bool w4 = o.modeA && o.on[(int)Rule::W4TabToSpace], w5 = !o.modeA && o.on[(int)Rule::W5MultiTab];
    bool w6 = o.on[(int)Rule::W6LineBreaks];
    Buf out;
    out.table = b.table;
    size_t n = b.t.size();
    for (size_t i = 0; i < n; ++i) {
        char16_t c = b.t[i];
        if (w6 && c == kLineBreak) { c = u' '; rep.count[(int)Rule::W6LineBreaks]++; }
        if (w4 && c == u'\t') { c = u' '; rep.count[(int)Rule::W4TabToSpace]++; }
        if (w5 && c == u'\t' && !out.t.empty() && out.t.back() == u'\t') { rep.count[(int)Rule::W5MultiTab]++; continue; }
        if (w1 && c == u' ' && !out.t.empty() && out.t.back() == u' ') { rep.count[(int)Rule::W1MultiSpace]++; continue; }
        out.push(c, b.f[i]);
    }
    if (w2) {
        size_t s = 0;
        while (s < out.t.size() && isSpaceLike(out.t[s])) ++s;
        size_t e = out.t.size();
        while (e > s && isSpaceLike(out.t[e - 1])) --e;
        if (s > 0 || e < out.t.size()) {
            rep.count[(int)Rule::W2EdgeSpace] += (int)(s + out.t.size() - e);
            out.t = out.t.substr(s, e - s);
            out.f = std::vector<uint16_t>(out.f.begin() + (long)s, out.f.begin() + (long)e);
        }
    }
    if (w3) {
        Buf o2;
        o2.table = out.table;
        size_t m = out.t.size();
        // skip anything inside an address
        auto inUrl = [&](size_t k) {
            size_t ws = out.t.rfind(u' ', k);
            ws = ws == Text::npos ? 0 : ws + 1;
            Text word = out.t.substr(ws, k - ws);
            return word.find(u"://") != Text::npos || word.rfind(u"www.", 0) == 0 || word.find(u'@') != Text::npos;
        };
        for (size_t i = 0; i < m; ++i) {
            char16_t c = out.t[i];
            if (c == u' ' && i + 1 < m && Text(u",.;:!?)]»…").find(out.t[i + 1]) != Text::npos && i > 0 && out.t[i - 1] != u' ') {
                // keep "1 . 2"-like math and an ellipsis that starts a phrase
                bool digits = (out.t[i + 1] == u'.' || out.t[i + 1] == u',') && i + 2 < m && out.t[i + 2] >= u'0' && out.t[i + 2] <= u'9';
                if (!digits && !inUrl(i)) { rep.count[(int)Rule::W3PunctSpace]++; continue; }
            }
            if (c == u' ' && !o2.t.empty() && Text(u"([«").find(o2.t.back()) != Text::npos) { rep.count[(int)Rule::W3PunctSpace]++; continue; }
            o2.push(c, out.f[i]);
        }
        out = std::move(o2);
    }
    b = std::move(out);
}

void passTypography(Buf& b, const CleanupOptions& o, CleanupReport& rep) {
    bool t1 = o.on[(int)Rule::T1EmDash], t2 = o.on[(int)Rule::T2SpacedHyphen], t3 = o.on[(int)Rule::T3Quotes], t4 = o.on[(int)Rule::T4Ellipsis];
    if (!(t1 || t2 || t3 || t4)) return;
    int cyr = 0, lat = 0;
    for (char16_t c : b.t) { if (isCyrLetter(c)) ++cyr; else if (isLatinLetter(c)) ++lat; }
    Buf out;
    out.table = b.table;
    size_t n = b.t.size();
    for (size_t i = 0; i < n; ++i) {
        char16_t c = b.t[i];
        if (t1 && c == 0x2014) { out.push(0x2013, b.f[i]); rep.count[(int)Rule::T1EmDash]++; continue; }
        if (t2 && c == u'-' && i > 0 && i + 1 < n && b.t[i - 1] == u' ' && b.t[i + 1] == u' ') { out.push(0x2013, b.f[i]); rep.count[(int)Rule::T2SpacedHyphen]++; continue; }
        if (t4 && o.ellipsisToDots && c == 0x2026) { for (int k = 0; k < 3; ++k) out.push(u'.', b.f[i]); rep.count[(int)Rule::T4Ellipsis]++; continue; }
        if (t4 && !o.ellipsisToDots && c == u'.' && i + 2 < n && b.t[i + 1] == u'.' && b.t[i + 2] == u'.' && (i + 3 >= n || b.t[i + 3] != u'.')) {
            out.push(0x2026, b.f[i]); i += 2; rep.count[(int)Rule::T4Ellipsis]++; continue;
        }
        if (t3 && (c == u'"' || c == 0x201C || c == 0x201D || c == 0x201E || c == 0xAB || c == 0xBB)) {
            bool opening = i == 0 || Text(u" \t([{–— ").find(b.t[i - 1]) != Text::npos;
            char16_t r;
            if (cyr >= lat) r = opening ? 0xAB : 0xBB;
            else r = o.latinCurly ? (opening ? 0x201C : 0x201D) : u'"';
            if (r != c) rep.count[(int)Rule::T3Quotes]++;
            out.push(r, b.f[i]);
            continue;
        }
        out.push(c, b.f[i]);
    }
    b = std::move(out);
}

bool blank(const Text& t) {
    for (char16_t c : t)
        if (!(isSpaceLike(c) || isOddSpace(c) || c == kLineBreak || c == 0x200B || c == 0xFEFF || c == 0x00AD)) return false;
    return true;
}

bool endsSentence(const Text& t) {
    size_t e = t.size();
    while (e > 0 && isSpaceLike(t[e - 1])) --e;
    if (e == 0) return true;
    char16_t c = t[e - 1];
    if (Text(u"»\"”)'").find(c) != Text::npos && e >= 2) c = t[e - 2];
    return Text(u".!?:;…").find(c) != Text::npos;
}

}  // namespace

const RuleInfo& ruleInfo(Rule r) { return kRules[(int)r]; }

CleanupOptions cleanupDefaults(bool modeA) {
    CleanupOptions o;
    o.modeA = modeA;
    for (int i = 0; i < (int)Rule::Count; ++i) o.on[i] = (modeA ? kRules[i].inA : kRules[i].inB) == 1;
    return o;
}

int CleanupReport::total() const {
    int t = 0;
    for (int i = 0; i < (int)Rule::Count; ++i)
        if (i != (int)Rule::F2KeepSupSub && i != (int)Rule::F4KeepHeadings && i != (int)Rule::F11Classic) t += count[i];
    return t;
}

CleanupResult runCleanup(const std::vector<Block>& in, const CleanupOptions& o, uint64_t (*newId)(void*), void* ctx,
                         uint32_t& nextListId) {
    CleanupResult res;
    CleanupReport& rep = res.report;
    std::vector<Block> blocks = in;
    auto on = [&](Rule r) { return o.on[(int)r]; };

    // block-level Markdown: headings, quotes, horizontal rules (M1)
    if (on(Rule::M1Markdown)) {
        std::vector<Block> next;
        for (auto& b : blocks) {
            if (!b.isText() || b.style == StyleId::Code) { next.push_back(b); continue; }
            Text& t = b.text;
            size_t i = 0;
            while (i < t.size() && t[i] == u' ' && i < 3) ++i;
            Text body = t.substr(i);
            bool rule = body.size() >= 3 && (body.find_first_not_of(u'-') == Text::npos || body.find_first_not_of(u'*') == Text::npos ||
                                             body.find_first_not_of(u'_') == Text::npos);
            if (rule) {
                rep.count[(int)Rule::M1Markdown]++;
                if (!o.modeA) {
                    Block sep;
                    sep.id = newId(ctx);
                    sep.kind = BlockKind::Separator;
                    next.push_back(sep);
                }
                continue;
            }
            size_t h = 0;
            while (i + h < t.size() && t[i + h] == u'#' && h < 7) ++h;
            if (h >= 1 && h <= 6 && i + h < t.size() && t[i + h] == u' ') {
                eraseText(b, 0, (int)(i + h + 1));
                if (!o.modeA) b.style = (StyleId)((int)StyleId::H1 + (int)h - 1);
                rep.count[(int)Rule::M1Markdown]++;
            } else if (i < t.size() && t[i] == u'>' && (i + 1 >= t.size() || t[i + 1] == u' ')) {
                eraseText(b, 0, (int)std::min(t.size(), i + 2));
                if (!o.modeA) b.style = StyleId::Quote;
                rep.count[(int)Rule::M1Markdown]++;
            }
            next.push_back(b);
        }
        blocks = std::move(next);
        if (!o.modeA) rep.count[(int)Rule::M1Markdown] += typedToRealLists(blocks, nextListId);
    }

    // character passes, paragraph by paragraph
    for (auto& b : blocks) {
        if (!b.isText()) continue;
        Buf buf = Buf::of(b);
        passInvisible(buf, o, rep, true);
        bool code = b.style == StyleId::Code;
        if (on(Rule::S7MixedScripts) && !code) passMixedScripts(buf, rep);
        if (on(Rule::M2Html) && !code) passHtml(buf, !o.modeA, rep);
        if (on(Rule::M1Markdown) && !code) {
            Buf out;
            out.table = buf.table;
            int cnt = 0;
            mdInline(buf, 0, buf.t.size(), out, CharFmt{}, !o.modeA, cnt);
            if (cnt) { rep.count[(int)Rule::M1Markdown] += cnt; buf = std::move(out); }
        }
        buf.store(b);
    }

    // P2 / P3: lines broken inside a sentence (text from PDF)
    if (on(Rule::P2JoinLines)) {
        std::vector<Block> next;
        for (auto& b : blocks) {
            if (!next.empty()) {
                Block& prev = next.back();
                bool ok = prev.isText() && b.isText() && prev.cell.sameCell(b.cell) && prev.style == StyleId::Normal && b.style == StyleId::Normal &&
                          prev.list.kind == ListKind::None && b.list.kind == ListKind::None && !blank(prev.text) && !blank(b.text) &&
                          !endsSentence(prev.text) && typedMarker(b.text) == 0;
                size_t fs = b.text.find_first_not_of(u" \t");
                if (ok && fs != Text::npos && isLower(b.text[fs])) {
                    // trim the joint
                    int pe = prev.length();
                    while (pe > 0 && isSpaceLike(prev.text[(size_t)pe - 1])) --pe;
                    eraseText(prev, pe, prev.length());
                    Block tail = sliceBlock(b, (int)fs, b.length());
                    bool hyph = on(Rule::P3Dehyphen) && pe >= 2 && prev.text[(size_t)pe - 1] == u'-' &&
                                isWordChar(prev.text[(size_t)pe - 2]);
                    if (hyph) { eraseText(prev, pe - 1, pe); rep.count[(int)Rule::P3Dehyphen]++; }
                    else insertText(prev, prev.length(), u" ", fmtAt(prev, prev.length()));
                    appendBlock(prev, tail);
                    rep.count[(int)Rule::P2JoinLines]++;
                    continue;
                }
            }
            next.push_back(b);
        }
        blocks = std::move(next);
    }

    // whitespace and typography per paragraph
    for (auto& b : blocks) {
        if (!b.isText() || b.style == StyleId::Code) continue;
        Buf buf = Buf::of(b);
        passSpaces(buf, o, rep);
        passTypography(buf, o, rep);
        buf.store(b);
    }

    // lists to dashes (M3 typed, M4 real) in mode A
    if (o.modeA && (on(Rule::M3TypedMarkers) || on(Rule::M4RealLists))) {
        ListOptions lo = o.lists;
        lo.typed = on(Rule::M3TypedMarkers);
        std::vector<Block> work = blocks;
        if (!on(Rule::M4RealLists))
            for (auto& b : work) if (b.list.kind != ListKind::None) b.list.id |= 0x80000000u;   // marker: leave real lists
        if (on(Rule::M4RealLists)) {
            ListResult lr = listsToDashes(work, lo);
            rep.count[(int)Rule::M4RealLists] += lr.converted - lr.typed;
            rep.count[(int)Rule::M3TypedMarkers] += lr.typed;
        } else {
            // only typed markers: hide real lists from the converter
            std::vector<ListRef> saved;
            for (auto& b : work) { saved.push_back(b.list); }
            for (auto& b : work) if (b.list.kind != ListKind::None) b.list.kind = ListKind::None, b.style = StyleId::Title;
            ListResult lr = listsToDashes(work, lo);
            for (size_t i = 0; i < work.size(); ++i)
                if (saved[i].kind != ListKind::None) { work[i].list = saved[i]; work[i].list.id &= 0x7FFFFFFFu; work[i].style = blocks[i].style; }
            rep.count[(int)Rule::M3TypedMarkers] += lr.typed;
        }
        blocks = std::move(work);
    }

    // P1: empty paragraphs
    if (on(Rule::P1Empty)) {
        std::vector<Block> next;
        for (size_t bi = 0; bi < blocks.size(); ++bi) {
            Block& b = blocks[bi];
            bool empty = b.isText() && blank(b.text) && b.list.kind == ListKind::None;
            if (empty && b.cell.in()) {
                // a cell always keeps its first paragraph; later empty ones go
                bool prevSameCell = !next.empty() && next.back().cell.sameCell(b.cell);
                if (prevSameCell) { rep.count[(int)Rule::P1Empty]++; continue; }
                if (!b.text.empty()) { b.text.clear(); b.runs.clear(); }
                next.push_back(b);
                continue;
            }
            if (empty) {
                if (o.modeA) { rep.count[(int)Rule::P1Empty]++; continue; }
                bool prevEmpty = !next.empty() && next.back().isText() && blank(next.back().text);
                if (next.empty() || prevEmpty) { rep.count[(int)Rule::P1Empty]++; continue; }
                if (!b.text.empty()) { b.text.clear(); b.runs.clear(); }
            }
            next.push_back(b);
        }
        if (!o.modeA)
            while (!next.empty() && next.back().isText() && blank(next.back().text) && !next.back().cell.in() && next.size() > 1) {
                next.pop_back();
                rep.count[(int)Rule::P1Empty]++;
            }
        blocks = std::move(next);
    }

    // formatting (mode A)
    if (o.modeA) {
        for (auto& b : blocks) {
            if (!b.isText()) continue;
            if (on(Rule::F1CharFmt)) {
                for (auto& r : b.runs) {
                    CharFmt keep;
                    if (on(Rule::F2KeepSupSub)) keep.vert = r.fmt.vert;
                    if (!on(Rule::F6Links)) keep.link = r.fmt.link;
                    if (!(r.fmt == keep)) { if (r.len > 0) rep.count[(int)Rule::F1CharFmt]++; r.fmt = keep; }
                }
                normalizeRuns(b);
            }
            if (on(Rule::F6Links)) {
                Block nb = b;
                bool any = false;
                for (auto& r : nb.runs) if (!r.fmt.link.empty()) { any = true; break; }
                if (any) {
                    Text out;
                    std::vector<Run> runs;
                    int p = 0;
                    for (auto& r : b.runs) {
                        Text part = b.text.substr((size_t)p, (size_t)r.len);
                        p += r.len;
                        CharFmt f = r.fmt;
                        if (!f.link.empty()) {
                            if (o.linkKeepUrl) part += u" (" + textOf(f.link) + u")";
                            f.link.clear();
                            rep.count[(int)Rule::F6Links]++;
                        }
                        out += part;
                        runs.push_back({(int32_t)part.size(), f});
                    }
                    b.text = out;
                    b.runs = runs;
                    normalizeRuns(b);
                }
            }
            if (on(Rule::F3Styles) && b.style != StyleId::Normal) {
                bool heading = b.style == StyleId::Title || (b.style >= StyleId::H1 && b.style <= StyleId::H6);
                if (!(heading && on(Rule::F4KeepHeadings))) { b.style = StyleId::Normal; rep.count[(int)Rule::F3Styles]++; }
            }
            if (on(Rule::F5ParaFmt) && !b.pf.empty()) {
                ParaFmt keep;
                if (b.pf.indentL != kUnset && b.list.kind == ListKind::None && on(Rule::M4RealLists)) keep.indentL = b.pf.indentL;   // nesting of dash lines
                bool dashLine = !b.text.empty() && (b.text[0] == o.lists.dash);
                if (!dashLine) keep.indentL = kUnset;
                if (!(keep == b.pf)) { rep.count[(int)Rule::F5ParaFmt]++; b.pf = keep; }
            }
        }
        res.applyClassic = on(Rule::F11Classic);
    }

    if (blocks.empty()) {
        Block b;
        b.id = in.empty() ? newId(ctx) : in.front().id;
        blocks.push_back(b);
    }
    res.blocks = std::move(blocks);
    return res;
}

}  // namespace sc::doc
