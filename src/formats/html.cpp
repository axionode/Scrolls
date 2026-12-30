// HTML import (files, clipboard from browsers, Word, Google Docs) and export (ADR-0009). Tolerant of broken markup.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "doc/lists.h"
#include "doc/profile.h"
#include "formats/formats.h"
#include "formats/image.h"

namespace sc::fmt {

using namespace doc;

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

struct Tag {
    std::string name;
    bool end = false, selfClose = false;
    std::map<std::string, std::string> attrs;
};

bool parseTag(const std::string& s, size_t& i, Tag& t) {
    // s[i] == '<'
    size_t k = i + 1;
    if (k < s.size() && s[k] == '/') { t.end = true; ++k; }
    size_t ns = k;
    while (k < s.size() && (isalnum((unsigned char)s[k]) || s[k] == ':' || s[k] == '-')) ++k;
    if (k == ns) return false;
    t.name = lower(s.substr(ns, k - ns));
    while (k < s.size() && s[k] != '>') {
        if (s[k] == '/' && k + 1 < s.size() && s[k + 1] == '>') { t.selfClose = true; ++k; break; }
        if (isspace((unsigned char)s[k])) { ++k; continue; }
        size_t as = k;
        while (k < s.size() && !isspace((unsigned char)s[k]) && s[k] != '=' && s[k] != '>' && s[k] != '/') ++k;
        std::string an = lower(s.substr(as, k - as));
        std::string av;
        while (k < s.size() && isspace((unsigned char)s[k])) ++k;
        if (k < s.size() && s[k] == '=') {
            ++k;
            while (k < s.size() && isspace((unsigned char)s[k])) ++k;
            if (k < s.size() && (s[k] == '"' || s[k] == '\'')) {
                char q = s[k++];
                size_t vs = k;
                while (k < s.size() && s[k] != q) ++k;
                av = s.substr(vs, k - vs);
                if (k < s.size()) ++k;
            } else {
                size_t vs = k;
                while (k < s.size() && !isspace((unsigned char)s[k]) && s[k] != '>') ++k;
                av = s.substr(vs, k - vs);
            }
        }
        if (!an.empty()) t.attrs[an] = av;
        if (k == as) ++k;
    }
    if (k >= s.size()) return false;
    i = k + 1;
    return true;
}

std::string decodeEntities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { o += s[i]; continue; }
        size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { o += s[i]; continue; }
        std::string n = s.substr(i + 1, semi - i - 1);
        char32_t cp = 0;
        static const std::pair<const char*, char32_t> ents[] = {
            {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0}, {"mdash", 0x2014},
            {"ndash", 0x2013}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"hellip", 0x2026}, {"copy", 0xA9}, {"reg", 0xAE},
            {"trade", 0x2122}, {"bull", 0x2022}, {"middot", 0xB7}, {"euro", 0x20AC}, {"ldquo", 0x201C}, {"rdquo", 0x201D},
            {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"bdquo", 0x201E}, {"shy", 0xAD}, {"deg", 0xB0}, {"times", 0xD7}};
        for (auto& [k, v] : ents) if (n == k) cp = v;
        if (!cp && n.size() > 1 && n[0] == '#') {
            bool hex = n[1] == 'x' || n[1] == 'X';
            cp = (char32_t)strtoul(n.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
        }
        if (!cp) { o += s[i]; continue; }
        Text t;
        appendCodePoint(t, cp);
        o += utf8Of(t);
        i = semi;
    }
    return o;
}

int64_t parseColor(std::string v) {
    v = lower(v);
    while (!v.empty() && v[0] == ' ') v.erase(v.begin());
    if (v.rfind("#", 0) == 0) {
        std::string h = v.substr(1, 6);
        if (h.size() == 3) h = {h[0], h[0], h[1], h[1], h[2], h[2]};
        if (h.size() == 6) return (int64_t)strtoul(h.c_str(), nullptr, 16);
    }
    if (v.rfind("rgb", 0) == 0) {
        int r = 0, g = 0, b = 0;
        size_t p = v.find('(');
        if (p != std::string::npos && sscanf(v.c_str() + p + 1, "%d , %d , %d", &r, &g, &b) == 3) return (r << 16) | (g << 8) | b;
    }
    static const std::pair<const char*, int64_t> named[] = {{"black", 0}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000},
                                                            {"blue", 0x0000FF}, {"yellow", 0xFFFF00}, {"gray", 0x808080}, {"grey", 0x808080},
                                                            {"navy", 0x000080}, {"maroon", 0x800000}, {"purple", 0x800080}, {"orange", 0xFFA500}};
    for (auto& [k, c] : named) if (v == k) return c;
    return -1;
}

std::map<std::string, std::string> parseStyle(const std::string& s) {
    std::map<std::string, std::string> m;
    size_t p = 0;
    while (p < s.size()) {
        size_t semi = s.find(';', p);
        std::string decl = s.substr(p, semi == std::string::npos ? std::string::npos : semi - p);
        size_t c = decl.find(':');
        if (c != std::string::npos) {
            std::string k = lower(decl.substr(0, c)), v = decl.substr(c + 1);
            auto trim = [](std::string x) {
                size_t a = x.find_first_not_of(" \t\r\n"), b = x.find_last_not_of(" \t\r\n");
                return a == std::string::npos ? std::string() : x.substr(a, b - a + 1);
            };
            m[trim(k)] = trim(v);
        }
        if (semi == std::string::npos) break;
        p = semi + 1;
    }
    return m;
}

// One CSS border value ("1.5pt solid #000", "none", ".5pt solid windowtext") as a line (ADR-0028).
struct CssBorder { bool set = false; BorderLine line; int64_t color = -1; };
CssBorder parseCssBorder(const std::string& value) {
    CssBorder r;
    std::string v = lower(value);
    std::vector<std::string> tok;
    std::string cur;
    int paren = 0;
    for (char c : v) {
        if (c == '(') ++paren;
        if (c == ')') --paren;
        if ((c == ' ' || c == '\t' || c == '\n' || c == '\r') && paren <= 0) { if (!cur.empty()) tok.push_back(cur); cur.clear(); }
        else if (c != '!') cur += c;
        else break;
    }
    if (!cur.empty()) tok.push_back(cur);
    if (tok.empty()) return r;
    r.set = true;
    double pt = 0.75;
    int kind = -1;   // -1: no style named
    bool off = false;
    for (auto& t : tok) {
        if (t == "none" || t == "hidden" || t == "0") off = true;
        else if (t == "solid" || t == "inset" || t == "outset" || t == "groove" || t == "ridge") kind = 0;
        else if (t == "double") kind = 1;
        else if (t == "dashed") kind = 2;
        else if (t == "dotted") kind = 3;
        else if (t == "thin") pt = 0.75;
        else if (t == "medium") pt = 1.5;
        else if (t == "thick") pt = 2.25;
        else if ((t[0] >= '0' && t[0] <= '9') || t[0] == '.') {
            char* end = nullptr;
            double n = strtod(t.c_str(), &end);
            std::string unit = end ? end : "";
            pt = unit == "pt" ? n : unit == "px" || unit.empty() ? n * 0.75 : unit == "mm" ? n * 2.835 : unit == "cm" ? n * 28.35 : unit == "in" ? n * 72 : n * 0.75;
            if (n <= 0) off = true;
        } else if (t != "windowtext" && t != "currentcolor" && t != "black") {
            int64_t c = parseColor(t);
            if (c > 0) r.color = c;
        }
    }
    if (off || kind < 0) return r;   // CSS draws no border without a style
    // a double line names its whole width: two lines and a gap
    double one = kind == 1 ? pt / 3 : pt;
    r.line = {(uint8_t)std::clamp((int)(one * 8 + 0.5), 2, 96), (uint8_t)kind};
    return r;
}
// the four sides out of a set of declarations: top, left, bottom, right; false when none of them is named
bool cssBorders(const std::map<std::string, std::string>& st, CssBorder out[4]) {
    bool any = false;
    auto it = st.find("border");
    if (it != st.end()) { CssBorder b = parseCssBorder(it->second); if (b.set) { for (int k = 0; k < 4; ++k) out[k] = b; any = true; } }
    it = st.find("border-style");
    if (it != st.end() && lower(it->second).find("none") == 0) { for (int k = 0; k < 4; ++k) { out[k] = {}; out[k].set = true; } any = true; }
    static const char* names[4] = {"border-top", "border-left", "border-bottom", "border-right"};
    for (int k = 0; k < 4; ++k) {
        it = st.find(names[k]);
        if (it == st.end()) continue;
        CssBorder b = parseCssBorder(it->second);
        if (b.set) { out[k] = b; any = true; }
    }
    return any;
}

struct HtmlBuilder {
    Document& d;
    ImportReport& rep;
    struct Frame { std::string tag; CharFmt fmt; bool block; bool skipping = false; size_t blockStart = 0; CssBorder rT, rB; };
    // rules of <style> blocks for plain selectors: "td", ".name", "td.name" (Excel and Word put cell borders there)
    std::map<std::string, std::map<std::string, std::string>> css;
    void addCss(const std::string& sheet) {
        size_t p = 0;
        while (p < sheet.size()) {
            size_t o = sheet.find('{', p);
            if (o == std::string::npos) break;
            size_t c = sheet.find('}', o);
            if (c == std::string::npos) break;
            std::string sel = lower(sheet.substr(p, o - p));
            auto decls = parseStyle(sheet.substr(o + 1, c - o - 1));
            size_t s0 = 0;
            while (s0 <= sel.size()) {
                size_t comma = sel.find(',', s0);
                std::string one = sel.substr(s0, comma == std::string::npos ? std::string::npos : comma - s0);
                size_t a = one.find_first_not_of(" \t\r\n"), b = one.find_last_not_of(" \t\r\n");
                if (a != std::string::npos) {
                    one = one.substr(a, b - a + 1);
                    if (one.find_first_of(" >+~:[#*@") == std::string::npos)
                        for (auto& [k, v] : decls) css[one][k] = v;
                }
                if (comma == std::string::npos) break;
                s0 = comma + 1;
            }
            p = c + 1;
        }
    }
    // the declarations that reach an element: its tag rule, its class rules, its own style attribute
    std::map<std::string, std::string> cascade(const Tag& t, const std::map<std::string, std::string>& own) const {
        if (css.empty()) return own;
        std::map<std::string, std::string> m;
        auto take = [&](const std::string& sel) { auto it = css.find(sel); if (it != css.end()) for (auto& [k, v] : it->second) m[k] = v; };
        take(t.name);
        auto ci = t.attrs.find("class");
        if (ci != t.attrs.end()) {
            std::string cls = lower(ci->second), one;
            for (size_t i = 0; i <= cls.size(); ++i) {
                if (i < cls.size() && cls[i] != ' ') { one += cls[i]; continue; }
                if (!one.empty()) { take("." + one); take(t.name + "." + one); }
                one.clear();
            }
        }
        for (auto& [k, v] : own) m[k] = v;
        return m;
    }
    std::vector<Frame> stack;
    struct ListCtx { ListKind kind; uint32_t id; };
    std::vector<ListCtx> lists;
    int pre = 0, skip = 0, quote = 0;
    bool needBlock = true;          // next text starts a new paragraph
    // tables: blocks made inside <td> get the cell; nested tables stay text inside the outer cell
    struct TableState {
        uint32_t id; int row = -1; int col = 0; size_t cellStart = 0; bool inCell = false; int span = 1; bool header = false; std::vector<int> busy;
        int border = -1;                 // the table's border attribute: 0 = no lines, -1 = not given
        bool cellLines = false;          // the open cell names its lines
        CssBorder cb[4];
        int64_t shade = -1;
    };
    std::vector<TableState> tables;
    uint32_t nextTable = 1;
    StyleId pendingStyle = StyleId::Normal;
    Align pendingAlign = Align::Unset;
    bool pendingListItem = false;
    uint32_t nextList = 1;
    bool cellOpen = false, rowHasCell = false;
    std::map<std::string, uint32_t> wordLists;   // mso-list ids

    HtmlBuilder(Document& doc, ImportReport& r) : d(doc), rep(r) { stack.push_back({"", {}, true}); }

    CharFmt fmt() const { return stack.back().fmt; }

    void newBlock() {
        Block b = d.makeParagraph({}, pendingStyle);
        if (quote && pendingStyle == StyleId::Normal) b.style = StyleId::Quote;
        if (pre) b.style = StyleId::Code;
        b.pf.align = pendingAlign;
        if (pendingListItem && !lists.empty()) b.list = {lists.back().kind, (uint8_t)std::min<size_t>(8, lists.size() - 1), lists.back().id, 1};
        pendingListItem = false;
        d.blocks.push_back(b);
        needBlock = false;
    }
    void breakBlock(StyleId next = StyleId::Normal) {
        needBlock = true;
        pendingStyle = next;
        pendingAlign = Align::Unset;
    }
    void text(std::string s) {
        if (skip) return;
        s = decodeEntities(s);
        Text t = textOf(s);
        if (!pre) {
            Text c;
            bool sp = false;
            for (char16_t ch : t) {
                bool ws = ch == u' ' || ch == u'\n' || ch == u'\r' || ch == u'\t';
                if (ws) { sp = true; continue; }
                if (sp) c += u' ';
                sp = false;
                c += ch;
            }
            if (sp) c += u' ';
            t = c;
            if (t.empty()) return;
            if (needBlock) {
                if (t == u" ") return;     // whitespace between blocks
                if (t[0] == u' ') t.erase(0, 1);
                newBlock();
            }
            Block& b = d.blocks.back();
            if (!b.text.empty() && b.text.back() == u' ' && t[0] == u' ') t.erase(0, 1);
            if (b.text.empty() && !t.empty() && t[0] == u' ') t.erase(0, 1);
            insertText(b, b.length(), t, fmt());
        } else {
            // <pre>: every line is a paragraph
            size_t p = 0;
            while (true) {
                size_t nl = t.find(u'\n', p);
                if (needBlock) newBlock();
                Block& b = d.blocks.back();
                Text part = t.substr(p, nl == Text::npos ? Text::npos : nl - p);
                for (auto& ch : part) if (ch == u'\r') ch = u' ';
                insertText(b, b.length(), part, fmt());
                if (nl == Text::npos) break;
                needBlock = true;
                pendingStyle = StyleId::Code;
                p = nl + 1;
            }
        }
    }

    void applyStyle(CharFmt& f, const std::map<std::string, std::string>& st) {
        for (auto& [k, v] : st) {
            std::string lv = lower(v);
            if (k == "font-weight") f.bold = (lv == "bold" || lv == "bolder" || atoi(lv.c_str()) >= 600) ? 1 : 0;
            else if (k == "font-style") f.italic = lv.find("italic") != std::string::npos ? 1 : 0;
            else if (k == "text-decoration" || k == "text-decoration-line") {
                if (lv.find("underline") != std::string::npos) f.underline = 1;
                if (lv.find("line-through") != std::string::npos) f.strike = 1;
                if (lv == "none") f.underline = 0;
            } else if (k == "color") {
                int64_t c = parseColor(v);
                if (c >= 0 && c != 0) f.color = c;   // black is the default text colour, keep it "auto"
            } else if (k == "background-color" || k == "background" || k == "mso-highlight") {
                int64_t c = parseColor(v);
                if (c >= 0 && c != 0xFFFFFF) f.highlight = c;
            } else if (k == "font-family") {
                std::string fam = v.substr(0, v.find(','));
                fam.erase(std::remove(fam.begin(), fam.end(), '"'), fam.end());
                fam.erase(std::remove(fam.begin(), fam.end(), '\''), fam.end());
                while (!fam.empty() && fam[0] == ' ') fam.erase(fam.begin());
                if (!fam.empty() && lower(fam) != "inherit" && lower(fam) != "sans-serif" && lower(fam) != "serif") f.font = fam;
            } else if (k == "font-size") {
                double n = atof(lv.c_str());
                if (lv.find("pt") != std::string::npos) f.size = (int32_t)std::lround(n * 20);
                else if (lv.find("px") != std::string::npos) f.size = (int32_t)std::lround(n * 15);
            } else if (k == "vertical-align") {
                if (lv == "super") f.vert = 1;
                else if (lv == "sub") f.vert = 2;
            }
        }
    }

    void startTag(const Tag& t) {
        const std::string& n = t.name;
        if (n == "script" || n == "style" || n == "head" || n == "title" || n == "noscript" || n == "template") { skip++; stack.push_back({n, fmt(), false, true}); return; }
        auto st = t.attrs.count("style") ? parseStyle(t.attrs.at("style")) : std::map<std::string, std::string>{};
        if (st.count("display") && lower(st["display"]) == "none") { skip++; stack.push_back({n, fmt(), false, true}); return; }
        if (st.count("mso-list") && lower(st["mso-list"]) == "ignore") { skip++; stack.push_back({n, fmt(), false, true}); return; }
        CharFmt f = fmt();
        bool block = false;
        if (n == "b" || n == "strong") f.bold = 1;
        else if (n == "i" || n == "em" || n == "cite") f.italic = 1;
        else if (n == "u" || n == "ins") f.underline = 1;
        else if (n == "s" || n == "strike" || n == "del") f.strike = 1;
        else if (n == "sup") f.vert = 1;
        else if (n == "sub") f.vert = 2;
        else if (n == "code" || n == "tt" || n == "kbd") f.font = "JetBrains Mono";
        else if (n == "a" && t.attrs.count("href")) {
            std::string href = t.attrs.at("href");
            if (href.rfind("javascript:", 0) != 0 && href.rfind("#", 0) != 0) f.link = decodeEntities(href);
        } else if (n == "font") {
            if (t.attrs.count("color")) { int64_t c = parseColor(t.attrs.at("color")); if (c > 0) f.color = c; }
            if (t.attrs.count("face")) f.font = t.attrs.at("face").substr(0, t.attrs.at("face").find(','));
        } else if (n == "br") {
            if (needBlock) newBlock();
            Block& b = d.blocks.back();
            insertText(b, b.length(), Text(1, kLineBreak), fmt());
            return;
        } else if (n == "hr") {
            Block s;
            s.id = d.newId();
            s.kind = BlockKind::Separator;
            d.blocks.push_back(s);
            breakBlock();
            return;
        } else if (n == "img") {
            // embedded pictures (data: URLs) come in; addresses on the network are never fetched (ADR-0019)
            std::string src = t.attrs.count("src") ? t.attrs.at("src") : std::string();
            size_t comma = src.find(',');
            if (src.rfind("data:image/", 0) == 0 && comma != std::string::npos && src.find(";base64") < comma) {
                Bytes data = img::unbase64(std::string_view(src).substr(comma + 1));
                img::Info info;
                if (img::probe(data, info) && info.w > 0) {
                    Media m;
                    m.mime = info.mime;
                    m.data = std::move(data);
                    m.pxW = info.w;
                    m.pxH = info.h;
                    uint64_t id = d.addMedia(std::move(m));
                    auto px = [&](const char* attr, const char* css) -> double {
                        if (t.attrs.count(attr)) { double v = atof(t.attrs.at(attr).c_str()); if (v > 0) return v; }
                        std::string st = t.attrs.count("style") ? lower(t.attrs.at("style")) : std::string();
                        size_t k = st.find(css);
                        if (k != std::string::npos) { double v = atof(st.c_str() + k + strlen(css)); if (v > 0) return st.find("pt", k) == st.find_first_of(";", k) - 2 ? v * 4 / 3 : v; }
                        return 0;
                    };
                    double w = px("width", "width:"), h = px("height", "height:");
                    if (w <= 0 && h <= 0) { w = info.w; h = info.h; }
                    else if (w <= 0) w = h * info.w / std::max(1, info.h);
                    else if (h <= 0) h = w * info.h / std::max(1, info.w);
                    CharFmt f = fmt();
                    f.img = id;
                    f.imgW = (int32_t)std::lround(w * 15);
                    f.imgH = (int32_t)std::lround(h * 15);
                    f.link.clear();
                    if (needBlock) newBlock();
                    insertText(d.blocks.back(), d.blocks.back().length(), Text(1, kObject), f);
                    return;
                }
            }
            rep.add("images");
            return;
        }
        static const char* blocks[] = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "ul", "ol", "blockquote", "pre",
                                       "table", "tr", "td", "th", "section", "article", "header", "footer", "main", "nav", "aside",
                                       "dl", "dt", "dd", "figure", "figcaption", "address", "center"};
        for (auto* bn : blocks) if (n == bn) block = true;
        if (block) {
            StyleId s = StyleId::Normal;
            if (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') s = (StyleId)((int)StyleId::H1 + (n[1] - '1'));
            if (n == "blockquote") quote++;
            if (n == "pre") pre++;
            if (n == "ul" || n == "ol") lists.push_back({n == "ul" ? ListKind::Bullet : ListKind::Decimal, nextList++});
            bool nested = tables.size() > 1 || (tables.size() == 1 && n == "table" && tables.back().inCell);
            if (n == "table") {
                breakBlock();
                tables.push_back({nextTable++});
                auto ba = t.attrs.find("border");
                if (ba != t.attrs.end()) tables.back().border = atoi(ba->second.c_str()) > 0 ? 1 : 0;
            } else if (n == "tr" && !nested && !tables.empty()) {
                breakBlock();
                tables.back().row++;
                tables.back().col = 0;
            } else if ((n == "td" || n == "th") && !nested && !tables.empty()) {
                TableState& ts = tables.back();
                if (ts.row < 0) ts.row = 0;
                breakBlock();
                ts.inCell = true;
                ts.cellStart = d.blocks.size();
                auto at = t.attrs.find("colspan");
                ts.span = at == t.attrs.end() ? 1 : std::clamp(atoi(at->second.c_str()), 1, 40);
                ts.header = n == "th";
                if (n == "th") f.bold = 1;
                // the cell's own lines and background (ADR-0028); a cell that names none keeps thin lines
                auto cs = cascade(t, st);
                for (auto& b : ts.cb) b = {};
                ts.cellLines = cssBorders(cs, ts.cb);
                if (!ts.cellLines && ts.border == 0) { ts.cellLines = true; for (auto& b : ts.cb) b.set = true; }
                ts.shade = -1;
                for (const char* key : {"background", "background-color"}) {
                    auto bi = cs.find(key);
                    if (bi == cs.end()) continue;
                    int64_t c = parseColor(bi->second.substr(0, bi->second.find(' ')));
                    if (c >= 0 && c != 0xFFFFFF) ts.shade = c;
                }
                if (auto bg = t.attrs.find("bgcolor"); bg != t.attrs.end() && ts.shade < 0) {
                    int64_t c = parseColor(bg->second);
                    if (c >= 0 && c != 0xFFFFFF) ts.shade = c;
                }
            } else if (n == "tr" || n == "td" || n == "th") {
                // nested table: the old way, a row as text with tabs
                if (n == "tr") { breakBlock(); rowHasCell = false; }
                else {
                    if (rowHasCell && !needBlock) { Block& b = d.blocks.back(); insertText(b, b.length(), u"\t", fmt()); }
                    rowHasCell = true;
                    if (n == "th") f.bold = 1;
                }
            } else {
                breakBlock(s);
            }
            if (n == "li") pendingListItem = true;
            // Word lists: <p style="mso-list:l0 level2 lfo1">
            if (st.count("mso-list") && n == "p") {
                std::string ml = lower(st["mso-list"]);
                int level = 0;
                size_t lp = ml.find("level");
                if (lp != std::string::npos) level = std::clamp(atoi(ml.c_str() + lp + 5) - 1, 0, 8);
                std::string key = ml.substr(0, ml.find(' '));
                if (!wordLists.count(key)) wordLists[key] = nextList++;
                Block b = d.makeParagraph({}, StyleId::Normal);
                b.list = {ListKind::Bullet, (uint8_t)level, wordLists[key], 1};
                d.blocks.push_back(b);
                needBlock = false;
                rep.add("word_lists");
            }
            std::string al = st.count("text-align") ? lower(st["text-align"]) : (t.attrs.count("align") ? lower(t.attrs.at("align")) : "");
            if (n == "center") al = "center";
            if (al == "center") pendingAlign = Align::Center;
            else if (al == "right") pendingAlign = Align::Right;
            else if (al == "justify") pendingAlign = Align::Justify;
            if (!needBlock && al.size() && !d.blocks.empty()) d.blocks.back().pf.align = pendingAlign;
        }
        // the background of a cell, a row or a table is the cell's background, not a highlight of its text
        if (n == "td" || n == "th" || n == "tr" || n == "table" || n == "tbody" || n == "thead" || n == "tfoot") {
            auto own = st;
            own.erase("background");
            own.erase("background-color");
            applyStyle(f, own);
        } else {
            applyStyle(f, st);
        }
        if (!t.selfClose) {
            stack.push_back({n, f, block});
            // a line above or below a paragraph: border-top and border-bottom of p, h1..h6 and of the div Word wraps them in
            if (block && (n == "p" || n == "div" || (n.size() == 2 && n[0] == 'h')) && (tables.empty() || tables.back().inCell)) {
                CssBorder cb[4];
                if (cssBorders(cascade(t, st), cb) && !(cb[1].line.on() && cb[3].line.on())) {   // a full box is not a rule
                    stack.back().blockStart = d.blocks.size();
                    stack.back().rT = cb[0];
                    stack.back().rB = cb[2];
                }
            }
        }
    }

    void endTag(const Tag& t) {
        // close up to the matching open tag (tolerates missing end tags)
        for (size_t k = stack.size(); k-- > 1;) {
            if (stack[k].tag != t.name) continue;
            while (stack.size() > k) {
                const std::string& n = stack.back().tag;
                if (stack.back().skipping) skip = std::max(0, skip - 1);
                else if (stack.back().block) {
                    if (stack.back().rT.line.on() || stack.back().rB.line.on()) {
                        const Frame& fr = stack.back();
                        Block* first = nullptr;
                        Block* last = nullptr;
                        for (size_t q = fr.blockStart; q < d.blocks.size(); ++q)
                            if (d.blocks[q].isText()) { if (!first) first = &d.blocks[q]; last = &d.blocks[q]; }
                        if (first && fr.rT.line.on()) { first->pf.ruleTop = fr.rT.line; first->pf.ruleColor = fr.rT.color; }
                        if (last && fr.rB.line.on()) { last->pf.ruleBottom = fr.rB.line; last->pf.ruleColor = fr.rB.color; }
                    }
                    if (n == "blockquote") quote = std::max(0, quote - 1);
                    if (n == "pre") pre = std::max(0, pre - 1);
                    if ((n == "ul" || n == "ol") && !lists.empty()) lists.pop_back();
                    if ((n == "td" || n == "th") && !tables.empty() && tables.back().inCell && tables.size() == 1) {
                        TableState& ts = tables.back();
                        breakBlock();
                        if (d.blocks.size() == ts.cellStart) d.blocks.push_back(d.makeParagraph());
                        for (size_t k = ts.cellStart; k < d.blocks.size(); ++k) {
                            if (!d.blocks[k].isText()) continue;
                            CellRef& cr = d.blocks[k].cell;
                            cr = {ts.id, (uint16_t)ts.row, (uint16_t)ts.col, (uint16_t)ts.span, 0, 0, ts.shade, ts.header};
                            if (ts.cellLines) {
                                BorderLine* to[4] = {&cr.bT, &cr.bL, &cr.bB, &cr.bR};
                                for (int q = 0; q < 4; ++q) {
                                    *to[q] = ts.cb[q].line;
                                    if (ts.cb[q].line.on() && ts.cb[q].color > 0) to[q]->color = (int32_t)ts.cb[q].color;
                                }
                            }
                            d.blocks[k].list = ListRef{};
                        }
                        ts.col += ts.span;
                        ts.inCell = false;
                    } else if (n == "table" && !tables.empty()) {
                        tables.pop_back();
                        breakBlock();
                    } else if (n != "td" && n != "th") breakBlock();
                }
                stack.pop_back();
            }
            // ignored spans with mso-list:Ignore use skip too
            break;
        }
        if (skip && (t.name == "span" || t.name == "div")) {
            // a skipped span closes without being on the stack as block
        }
    }
};

}  // namespace

std::string htmlFromClipboard(const std::string& cf) {
    // CF_HTML: "Version:..\r\nStartHTML:..\r\n...StartFragment:000123\r\nEndFragment:000456"
    auto num = [&](const char* key) -> long {
        size_t p = cf.find(key);
        return p == std::string::npos ? -1 : atol(cf.c_str() + p + strlen(key));
    };
    long s = num("StartFragment:"), e = num("EndFragment:");
    if (s >= 0 && e > s && (size_t)e <= cf.size()) return cf.substr((size_t)s, (size_t)(e - s));
    size_t h = cf.find('<');
    return h == std::string::npos ? cf : cf.substr(h);
}

ImportResult importHtml(const std::string& src) {
    ImportResult r;
    HtmlBuilder b(r.doc, r.report);
    std::string s = src;
    if (s.rfind("\xEF\xBB\xBF", 0) == 0) s.erase(0, 3);
    size_t i = 0, textStart = 0;
    auto flush = [&](size_t end) {
        if (end > textStart) b.text(s.substr(textStart, end - textStart));
    };
    // <title> and <meta> -> source properties (ADR-0010)
    {
        std::string ls = lower(s.substr(0, std::min<size_t>(s.size(), 20000)));
        size_t tp = ls.find("<title>");
        if (tp != std::string::npos) {
            size_t te = ls.find("</title>", tp);
            if (te != std::string::npos) r.sourceProps["title"] = decodeEntities(s.substr(tp + 7, te - tp - 7));
        }
        size_t mp = 0;
        while ((mp = ls.find("<meta", mp)) != std::string::npos) {
            size_t k = mp;
            Tag t;
            if (parseTag(s, k, t) && t.attrs.count("name") && t.attrs.count("content")) r.sourceProps["meta:" + lower(t.attrs["name"])] = t.attrs["content"];
            mp += 5;
        }
    }
    // <style> blocks: the rules for plain selectors (cell borders of Excel and Word live there)
    {
        std::string ls = lower(s);
        size_t sp = 0;
        while ((sp = ls.find("<style", sp)) != std::string::npos) {
            size_t open = ls.find('>', sp), close = ls.find("</style", sp);
            if (open == std::string::npos || close == std::string::npos || close < open) break;
            std::string sheet = s.substr(open + 1, close - open - 1);
            for (const char* mark : {"<!--", "-->"})
                for (size_t m; (m = sheet.find(mark)) != std::string::npos;) sheet.erase(m, strlen(mark));
            b.addCss(sheet);
            sp = close + 7;
        }
    }
    while (i < s.size()) {
        if (s[i] == '<') {
            if (s.compare(i, 4, "<!--") == 0) {
                flush(i);
                size_t e = s.find("-->", i + 4);
                i = e == std::string::npos ? s.size() : e + 3;
                textStart = i;
                continue;
            }
            if (i + 1 < s.size() && (s[i + 1] == '!' || s[i + 1] == '?')) {
                flush(i);
                size_t e = s.find('>', i);
                i = e == std::string::npos ? s.size() : e + 1;
                textStart = i;
                continue;
            }
            Tag t;
            size_t k = i;
            if (parseTag(s, k, t)) {
                flush(i);
                if (t.end) b.endTag(t);
                else b.startTag(t);
                i = k;
                textStart = i;
                continue;
            }
        }
        ++i;
    }
    flush(s.size());
    // trim trailing spaces of paragraphs
    for (auto& bl : r.doc.blocks) {
        if (!bl.isText() || bl.style == StyleId::Code) continue;
        int e = bl.length();
        while (e > 0 && bl.text[(size_t)e - 1] == u' ') --e;
        eraseText(bl, e, bl.length());
    }
    // ADR-0010: the source title is shown in the properties, the document metadata stays empty
    (void)0;
    r.doc.ensureNotEmpty();
    for (auto& bl : r.doc.blocks) bl.version = ++r.doc.verSeq;
    r.ok = true;
    return r;
}

std::string exportHtml(const Document& d, const ExportStyle& es) {
    Profile pr = exportProfile(d, es);
    auto col = [&](uint32_t c) {
        if (!es.themeColors) c = printColor(pr, c);
        char b[8];
        snprintf(b, sizeof(b), "#%06X", c & 0xFFFFFF);
        return std::string(b);
    };
    auto css = [&](StyleId s) {
        const StyleDef& sd = pr.styles[(int)s];
        std::string o = "font-family:'" + sd.font + "';font-size:" + std::to_string(sd.size / 20.0).substr(0, 4) + "pt;";
        if (sd.bold) o += "font-weight:bold;";
        if (sd.italic) o += "font-style:italic;";
        o += "margin:" + std::to_string(sd.spaceBefore / 20) + "pt 0 " + std::to_string(sd.spaceAfter / 20) + "pt 0;";
        o += "line-height:" + std::to_string(sd.lineSpacing / 100.0).substr(0, 4) + ";";
        if (sd.color >= 0) o += "color:" + col((uint32_t)sd.color) + ";";
        return o;
    };
    std::string lang = d.meta.get("language");
    std::string out = "<!DOCTYPE html>\n<html" + (lang.empty() ? std::string() : " lang=\"" + xmlEscape(lang) + "\"") + ">\n<head>\n<meta charset=\"utf-8\">\n";
    if (!d.meta.get("title").empty()) out += "<title>" + xmlEscape(d.meta.get("title")) + "</title>\n";
    static const std::pair<const char*, const char*> metas[] = {{"author", "author"}, {"description", "description"}, {"keywords", "keywords"},
                                                                {"application", "generator"}, {"created", "dcterms.created"}, {"modified", "dcterms.modified"}};
    for (auto& [k, n] : metas)
        if (!d.meta.get(k).empty()) out += "<meta name=\"" + std::string(n) + "\" content=\"" + xmlEscape(d.meta.get(k)) + "\">\n";
    uint32_t paper = es.themeColors ? pr.paper : 0xFFFFFF;
    out += "<style>\nbody{max-width:46em;margin:2em auto;padding:0 1em;background:" + col(paper) + ";color:" + col(pr.text) + ";" +
           css(StyleId::Normal) + "}\n";
    static const char* tags[] = {"p", "h1", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre"};
    for (int s = 1; s < (int)StyleId::Count; ++s) out += std::string(tags[s]) + (s == 1 ? ".title" : "") + "{" + css((StyleId)s) + "}\n";
    out += "a{color:" + col(pr.link) + "}hr{border:0;border-top:1px solid " + col(pr.separator) + "}\n</style>\n</head>\n<body>\n";
    std::vector<Text> labels = listLabels(d.blocks);
    std::vector<ListKind> open;
    auto closeLists = [&](size_t depth) {
        while (open.size() > depth) { out += open.back() == ListKind::Bullet ? "</ul>\n" : "</ol>\n"; open.pop_back(); }
    };
    auto runsHtml = [&](const Block& b) {
        std::string inner;
        int p = 0;
        // "only here" floats sit at the start of their paragraph: HTML has no pages (ADR-0012)
        for (auto& fl : d.floats) {
            if (fl.rule != FloatRule::Here || fl.anchor != b.id) continue;
            auto m = d.media.find(fl.media);
            if (m == d.media.end()) continue;
            inner += "<img src=\"data:" + m->second.mime + ";base64," + img::base64(m->second.data) + "\" width=\"" + std::to_string(fl.w / 15) +
                     "\" height=\"" + std::to_string(fl.h / 15) + "\" alt=\"\" style=\"float:right\">";
        }
        for (auto& r : b.runs) {
            if (r.len <= 0) continue;   // the format mark of an empty paragraph
            if (r.fmt.img) {
                auto m = d.media.find(r.fmt.img);
                if (m != d.media.end())
                    for (int k = 0; k < r.len; ++k)
                        inner += "<img src=\"data:" + m->second.mime + ";base64," + img::base64(m->second.data) + "\" width=\"" +
                                 std::to_string(r.fmt.imgW / 15) + "\" height=\"" + std::to_string(r.fmt.imgH / 15) + "\" alt=\"\">";
                p += r.len;
                continue;
            }
            std::string t = xmlEscape(utf8Of(b.text.substr((size_t)p, (size_t)r.len)));
            p += r.len;
            std::string lb = "\xE2\x80\xA8";
            for (size_t k; (k = t.find(lb)) != std::string::npos;) t.replace(k, lb.size(), "<br>");
            std::string style;
            if (!r.fmt.font.empty()) style += "font-family:'" + r.fmt.font + "';";
            if (r.fmt.size > 0) style += "font-size:" + std::to_string(r.fmt.size / 20.0).substr(0, 4) + "pt;";
            if (r.fmt.color >= 0) style += "color:" + col((uint32_t)r.fmt.color) + ";";
            if (r.fmt.highlight >= 0) style += "background:" + col((uint32_t)r.fmt.highlight) + ";";
            if (!style.empty()) t = "<span style=\"" + style + "\">" + t + "</span>";
            if (r.fmt.bold == 1) t = "<b>" + t + "</b>";
            if (r.fmt.italic == 1) t = "<i>" + t + "</i>";
            if (r.fmt.underline == 1) t = "<u>" + t + "</u>";
            if (r.fmt.strike == 1) t = "<s>" + t + "</s>";
            if (r.fmt.vert == 1) t = "<sup>" + t + "</sup>";
            if (r.fmt.vert == 2) t = "<sub>" + t + "</sub>";
            if (!r.fmt.link.empty()) t = "<a href=\"" + xmlEscape(r.fmt.link) + "\">" + t + "</a>";
            inner += t;
        }
        return inner;
    };
    // one border line in CSS (ADR-0028): "1.5pt solid #000000"
    auto cssLine = [&](const BorderLine& l, int64_t color) {
        if (!l.on()) return std::string("none");
        static const char* kinds[] = {"solid", "double", "dashed", "dotted"};
        double pt = l.w / 8.0 * (l.kind == 1 ? 3 : 1);
        char w[24];
        snprintf(w, sizeof(w), "%.4g", pt);
        return std::string(w) + "pt " + kinds[l.kind & 3] + " " + col(color >= 0 ? (uint32_t)color : pr.text);
    };
    auto cellBorders = [&](const CellRef& c) {
        if (c.bT == c.bL && c.bT == c.bB && c.bT == c.bR) return "border:" + cssLine(c.bT, c.lineColor(c.bT)) + ";";
        return "border-top:" + cssLine(c.bT, c.lineColor(c.bT)) + ";border-left:" + cssLine(c.bL, c.lineColor(c.bL)) + ";border-bottom:" +
               cssLine(c.bB, c.lineColor(c.bB)) + ";border-right:" + cssLine(c.bR, c.lineColor(c.bR)) + ";";
    };
    for (size_t i = 0; i < d.blocks.size(); ++i) {
        const Block& b = d.blocks[i];
        if (b.list.kind == ListKind::None) closeLists(0);
        if (b.cell.in() && b.isText()) {
            closeLists(0);
            TableOut t = collectTable(d, i, std::max(1000, d.firstSection.width() - d.firstSection.marginL - d.firstSection.marginR));
            out += "<table style=\"border-collapse:collapse;width:100%\">\n";
            for (auto& row : t.rows) {
                out += "<tr>";
                for (auto& c : row.cells) {
                    if (c.vmerge == 2) continue;
                    std::string tag = row.header ? "th" : "td";
                    out += "<" + tag + " style=\"" + cellBorders(c.ref) + "padding:2pt 5pt;vertical-align:top";
                    if (c.shade >= 0) out += ";background:" + col((uint32_t)c.shade);
                    out += "\"";
                    if (c.span > 1) out += " colspan=\"" + std::to_string(c.span) + "\"";
                    if (c.rowspan > 1) out += " rowspan=\"" + std::to_string(c.rowspan) + "\"";
                    out += ">";
                    for (size_t k = 0; k < c.blocks.size(); ++k) {
                        if (k) out += "<br>";
                        out += runsHtml(d.blocks[c.blocks[k]]);
                    }
                    out += "</" + tag + ">";
                }
                out += "</tr>\n";
            }
            out += "</table>\n";
            i = t.end - 1;
            continue;
        }
        if (b.kind == BlockKind::Separator) { out += "<hr>\n"; continue; }
        if (b.kind == BlockKind::PageBreak) { out += "<div style=\"page-break-after:always\"></div>\n"; continue; }
        if (!b.isText()) continue;
        std::string inner = runsHtml(b);
        std::string attr;
        if (b.pf.align == Align::Center) attr = " style=\"text-align:center\"";
        else if (b.pf.align == Align::Right) attr = " style=\"text-align:right\"";
        else if (b.pf.align == Align::Justify) attr = " style=\"text-align:justify\"";
        if (b.pf.ruleTop.on() || b.pf.ruleBottom.on()) {
            std::string rs;
            if (b.pf.ruleTop.on()) rs += "border-top:" + cssLine(b.pf.ruleTop, b.pf.ruleColor) + ";padding-top:1pt;";
            if (b.pf.ruleBottom.on()) rs += "border-bottom:" + cssLine(b.pf.ruleBottom, b.pf.ruleColor) + ";padding-bottom:1pt;";
            if (attr.empty()) attr = " style=\"" + rs + "\"";
            else attr.insert(attr.size() - 1, ";" + rs);
        }
        if (b.list.kind != ListKind::None) {
            size_t depth = (size_t)b.list.level + 1;
            if (open.size() > depth) closeLists(depth);
            while (open.size() < depth) { out += b.list.kind == ListKind::Bullet ? "<ul>\n" : "<ol>\n"; open.push_back(b.list.kind); }
            out += "<li" + attr + ">" + inner + "</li>\n";
            continue;
        }
        const char* tag = tags[(int)b.style];
        std::string cls = b.style == StyleId::Title ? " class=\"title\"" : "";
        if (inner.empty()) inner = "<br>";
        out += std::string("<") + tag + cls + attr + ">" + inner + "</" + tag + ">\n";
    }
    closeLists(0);
    out += "</body>\n</html>\n";
    return out;
}

// ---------------------------------------------------------------- .scroll

}  // namespace sc::fmt
