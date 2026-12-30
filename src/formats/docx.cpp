// DOCX import and export (ADR-0009, ADR-0010, ADR-0013, ADR-0014). Portable: miniz + pugixml, no Windows headers.
// Import resolves the file's styles into the fixed style set plus direct formatting, so the Classic profile shows the
// document as it was made, and cleanup mode A brings it to the plain classic look. Export writes only our own model:
// nothing from the source file (rsid, template, comments, custom XML) and only the metadata the user filled.
#include <algorithm>
#include <cstring>
#include <set>

#include "doc/lists.h"
#include "doc/profile.h"
#include "formats/formats.h"
#include "formats/image.h"
#include "pugixml.hpp"

namespace sc::fmt {

using namespace doc;

namespace {

// ---------------------------------------------------------------- XML helpers (prefix independent)

const char* lname(const char* n) {
    const char* c = strchr(n, ':');
    return c ? c + 1 : n;
}
bool is(const pugi::xml_node& n, const char* l) { return n.type() == pugi::node_element && strcmp(lname(n.name()), l) == 0; }
pugi::xml_node child(const pugi::xml_node& n, const char* l) {
    for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling())
        if (is(c, l)) return c;
    return {};
}
const char* attr(const pugi::xml_node& n, const char* l) {
    if (!n) return nullptr;
    for (pugi::xml_attribute a = n.first_attribute(); a; a = a.next_attribute())
        if (strcmp(lname(a.name()), l) == 0) return a.value();
    return nullptr;
}
std::string attrS(const pugi::xml_node& n, const char* l) {
    const char* v = attr(n, l);
    return v ? v : "";
}
int32_t attrI(const pugi::xml_node& n, const char* l, int32_t def = kUnset) {
    const char* v = attr(n, l);
    if (!v || !*v) return def;
    return (int32_t)strtol(v, nullptr, 10);
}
int8_t onoff(const pugi::xml_node& n) {
    if (!n) return -1;
    const char* v = attr(n, "val");
    if (!v) return 1;
    return (strcmp(v, "0") == 0 || strcmp(v, "false") == 0 || strcmp(v, "off") == 0 || strcmp(v, "none") == 0) ? 0 : 1;
}
int64_t hexColor(const char* v) {
    if (!v || strlen(v) != 6) return -1;
    char* end = nullptr;
    long c = strtol(v, &end, 16);
    return end && *end == 0 ? (int64_t)c : -1;
}
bool loadXml(const Bytes& zip, const std::string& name, pugi::xml_document& x) {
    std::string s;
    if (!zipRead(zip, name, s)) return false;
    return (bool)x.load_buffer(s.data(), s.size(), pugi::parse_default | pugi::parse_ws_pcdata_single);
}
std::string textOfNode(const pugi::xml_node& n) {
    std::string s;
    for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling())
        if (c.type() == pugi::node_pcdata || c.type() == pugi::node_cdata) s += c.value();
    return s;
}

// Relationship targets are relative to the part's folder.
std::string resolveTarget(const std::string& base, const std::string& target) {
    if (!target.empty() && target[0] == '/') return target.substr(1);
    std::string dir = base.substr(0, base.find_last_of('/') + 1);
    std::string t = target;
    while (t.rfind("../", 0) == 0) {
        t.erase(0, 3);
        if (!dir.empty()) dir.pop_back();
        dir = dir.substr(0, dir.find_last_of('/') + 1);
    }
    return dir + t;
}

struct Rel { std::string type, target; bool external = false; };
std::map<std::string, Rel> readRels(const Bytes& zip, const std::string& part) {
    std::map<std::string, Rel> out;
    size_t sl = part.find_last_of('/');
    std::string relsName = (sl == std::string::npos ? std::string() : part.substr(0, sl + 1)) + "_rels/" +
                           (sl == std::string::npos ? part : part.substr(sl + 1)) + ".rels";
    pugi::xml_document x;
    if (!loadXml(zip, relsName, x)) return out;
    for (pugi::xml_node r = x.document_element().first_child(); r; r = r.next_sibling()) {
        if (!is(r, "Relationship")) continue;
        Rel rel;
        rel.type = attrS(r, "Type");
        rel.type = rel.type.substr(rel.type.find_last_of('/') + 1);
        rel.external = attrS(r, "TargetMode") == "External";
        rel.target = rel.external ? attrS(r, "Target") : resolveTarget(part, attrS(r, "Target"));
        out[attrS(r, "Id")] = rel;
    }
    return out;
}

char16_t upper16(char16_t c) {
    if (c >= u'a' && c <= u'z') return (char16_t)(c - 32);
    if (c >= 0x430 && c <= 0x44F) return (char16_t)(c - 0x20);
    if (c >= 0x450 && c <= 0x45F) return (char16_t)(c - 0x50);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (char16_t)(c - 0x20);
    return c;
}

char16_t symbolChar(const std::string& font, const std::string& hex) {
    unsigned v = (unsigned)strtoul(hex.c_str(), nullptr, 16);
    if (v >= 0xF000) v -= 0xF000;
    std::string f = font;
    for (auto& ch : f) ch = (char)tolower((unsigned char)ch);
    static const std::pair<unsigned, char16_t> sym[] = {{0xB7, 0x2022}, {0xD7, 0x00D7}, {0xB1, 0x00B1}, {0xA3, 0x2264}, {0xB3, 0x2265},
                                                        {0xBB, 0x2248}, {0xB0, 0x00B0}, {0xAE, 0x2192}, {0xAC, 0x2190}, {0xE0, 0x25CA},
                                                        {0xB9, 0x2260}, {0xA5, 0x221E}, {0xD6, 0x221A}, {0x2D, 0x2212}};
    static const std::pair<unsigned, char16_t> wing[] = {{0xA7, 0x25AA}, {0xD8, 0x27A2}, {0xFC, 0x2713}, {0x76, 0x2756}, {0x6C, 0x25CF},
                                                         {0x6E, 0x25A0}, {0xA8, 0x25FB}, {0xFE, 0x2611}, {0x6F, 0x25A1}, {0xE0, 0x2192}};
    if (f.find("wingdings") != std::string::npos) {
        for (auto& [k, c] : wing) if (k == v) return c;
        return 0x2022;
    }
    if (f == "symbol") {
        for (auto& [k, c] : sym) if (k == v) return c;
    }
    return v < 0x20 ? u' ' : (char16_t)v;
}

int64_t highlightName(const std::string& n) {
    static const std::pair<const char*, uint32_t> m[] = {
        {"yellow", 0xFFFF00}, {"green", 0x00FF00}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"blue", 0x0000FF}, {"red", 0xFF0000},
        {"darkBlue", 0x000080}, {"darkCyan", 0x008080}, {"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000},
        {"darkYellow", 0x808000}, {"darkGray", 0x808080}, {"lightGray", 0xC0C0C0}, {"black", 0x000000}, {"white", 0xFFFFFF}};
    for (auto& [k, v] : m) if (n == k) return v;
    return -1;
}

// ---------------------------------------------------------------- properties as found in the file

struct RProps {
    int8_t b = -1, i = -1, u = -1, strike = -1, caps = -1, vanish = -1, vert = -1;
    int32_t sz = 0;                 // half points
    int64_t color = -1;             // -1 unset, -2 auto
    int64_t hl = -1;                // -1 unset, -2 none
    std::string font, fontTheme;
    std::string rStyle;
    void over(const RProps& o) {
        if (o.b >= 0) b = o.b;
        if (o.i >= 0) i = o.i;
        if (o.u >= 0) u = o.u;
        if (o.strike >= 0) strike = o.strike;
        if (o.caps >= 0) caps = o.caps;
        if (o.vanish >= 0) vanish = o.vanish;
        if (o.vert >= 0) vert = o.vert;
        if (o.sz > 0) sz = o.sz;
        if (o.color != -1) color = o.color;
        if (o.hl != -1) hl = o.hl;
        if (!o.font.empty() || !o.fontTheme.empty()) { font = o.font; fontTheme = o.fontTheme; }
    }
};

// One border line of WordprocessingML (w:top, w:bottom, w:insideH...): val, sz in eighths of a point, colour.
struct Bdr {
    bool set = false;       // the element is there (a "nil" one is set and has no line)
    BorderLine line;
    int64_t color = -1;
};
Bdr parseBdr(const pugi::xml_node& n) {
    Bdr b;
    if (!n) return b;
    b.set = true;
    std::string v = attrS(n, "val");
    if (v.empty() || v == "nil" || v == "none") return b;
    int sz = std::clamp(attrI(n, "sz", 4), 2, 96);
    uint8_t kind = 0;
    if (v == "double" || v == "triple" || v.find("thinThick") == 0 || v.find("thickThin") == 0) kind = 1;
    else if (v == "dotted") kind = 3;
    else if (v.find("dash") != std::string::npos || v.find("dot") == 0) kind = 2;
    b.line = {(uint8_t)sz, kind};
    b.color = hexColor(attr(n, "color"));
    return b;
}
// the borders of a table or of a table style: top, left, bottom, right, insideH, insideV
struct TblBorders {
    Bdr s[6];
    void parse(const pugi::xml_node& n) {
        if (!n) return;
        static const char* names[6][2] = {{"top", "top"}, {"left", "start"}, {"bottom", "bottom"}, {"right", "end"}, {"insideH", "insideH"}, {"insideV", "insideV"}};
        for (int k = 0; k < 6; ++k)
            for (const char* nm : names[k])
                if (pugi::xml_node c = child(n, nm)) { s[k] = parseBdr(c); break; }
    }
    void over(const TblBorders& o) { for (int k = 0; k < 6; ++k) if (o.s[k].set) s[k] = o.s[k]; }
};

struct PProps {
    Align jc = Align::Unset;
    int32_t indL = kUnset, indR = kUnset, first = kUnset, before = kUnset, after = kUnset;
    int32_t line = kUnset;          // percent
    int32_t lineTw = kUnset;        // exact or at least, twips
    int8_t keepNext = -1, keepLines = -1, pbb = -1;
    int8_t ctx = -1;                // contextualSpacing: no space between paragraphs of the same style
    int32_t numId = kUnset, ilvl = kUnset;
    int8_t border = -1;             // bottom border -> separator kind
    Bdr bTop, bBottom;              // the line above and below the paragraph
    int32_t outline = kUnset;
    std::vector<TabStop> tabs;
    bool hasTabs = false;
    void over(const PProps& o) {
        if (o.jc != Align::Unset) jc = o.jc;
        if (o.indL != kUnset) indL = o.indL;
        if (o.indR != kUnset) indR = o.indR;
        if (o.first != kUnset) first = o.first;
        if (o.before != kUnset) before = o.before;
        if (o.after != kUnset) after = o.after;
        if (o.line != kUnset) { line = o.line; lineTw = kUnset; }
        if (o.lineTw != kUnset) { lineTw = o.lineTw; line = kUnset; }
        if (o.keepNext >= 0) keepNext = o.keepNext;
        if (o.keepLines >= 0) keepLines = o.keepLines;
        if (o.pbb >= 0) pbb = o.pbb;
        if (o.ctx >= 0) ctx = o.ctx;
        if (o.numId != kUnset) numId = o.numId;
        if (o.ilvl != kUnset) ilvl = o.ilvl;
        if (o.border >= 0) border = o.border;
        if (o.bTop.set) bTop = o.bTop;
        if (o.bBottom.set) bBottom = o.bBottom;
        if (o.outline != kUnset) outline = o.outline;
        if (o.hasTabs) { tabs = o.tabs; hasTabs = true; }
    }
};

void parseRPr(const pugi::xml_node& rp, RProps& r) {
    if (!rp) return;
    for (pugi::xml_node c = rp.first_child(); c; c = c.next_sibling()) {
        const char* n = lname(c.name());
        if (!strcmp(n, "rStyle")) r.rStyle = attrS(c, "val");
        else if (!strcmp(n, "b")) r.b = onoff(c);
        else if (!strcmp(n, "i")) r.i = onoff(c);
        else if (!strcmp(n, "caps")) r.caps = onoff(c);
        else if (!strcmp(n, "strike") || !strcmp(n, "dstrike")) { int8_t v = onoff(c); if (v >= 0) r.strike = (r.strike == 1) ? 1 : v; }
        else if (!strcmp(n, "vanish")) r.vanish = onoff(c);
        else if (!strcmp(n, "u")) r.u = onoff(c);
        else if (!strcmp(n, "sz")) r.sz = attrI(c, "val", 0);
        else if (!strcmp(n, "color")) {
            std::string v = attrS(c, "val");
            r.color = v == "auto" ? -2 : hexColor(v.c_str());
        } else if (!strcmp(n, "highlight")) {
            std::string v = attrS(c, "val");
            r.hl = v == "none" ? -2 : highlightName(v);
        } else if (!strcmp(n, "shd")) {
            int64_t f = hexColor(attr(c, "fill"));
            if (f >= 0 && f != 0xFFFFFF && r.hl == -1) r.hl = f;
        } else if (!strcmp(n, "vertAlign")) {
            std::string v = attrS(c, "val");
            r.vert = v == "superscript" ? 1 : v == "subscript" ? 2 : 0;
        } else if (!strcmp(n, "rFonts")) {
            std::string f = attrS(c, "hAnsi");
            if (f.empty()) f = attrS(c, "ascii");
            std::string th = attrS(c, "hAnsiTheme");
            if (th.empty()) th = attrS(c, "asciiTheme");
            if (!f.empty()) { r.font = f; r.fontTheme.clear(); }
            else if (!th.empty()) { r.fontTheme = th; r.font.clear(); }
        }
    }
}

void parsePPr(const pugi::xml_node& pp, PProps& p) {
    if (!pp) return;
    for (pugi::xml_node c = pp.first_child(); c; c = c.next_sibling()) {
        const char* n = lname(c.name());
        if (!strcmp(n, "jc")) {
            std::string v = attrS(c, "val");
            if (v == "center") p.jc = Align::Center;
            else if (v == "right" || v == "end") p.jc = Align::Right;
            else if (v == "both" || v == "distribute" || v == "lowKashida" || v == "mediumKashida" || v == "highKashida") p.jc = Align::Justify;
            else p.jc = Align::Left;
        } else if (!strcmp(n, "contextualSpacing")) {
            std::string v = attrS(c, "val");
            p.ctx = (v == "0" || v == "false" || v == "off") ? 0 : 1;
        } else if (!strcmp(n, "ind")) {
            int32_t l = attrI(c, "left");
            if (l == kUnset) l = attrI(c, "start");
            int32_t r = attrI(c, "right");
            if (r == kUnset) r = attrI(c, "end");
            if (l != kUnset) p.indL = l;
            if (r != kUnset) p.indR = r;
            int32_t h = attrI(c, "hanging"), f = attrI(c, "firstLine");
            if (h != kUnset) p.first = -h;
            else if (f != kUnset) p.first = f;
        } else if (!strcmp(n, "spacing")) {
            int32_t b = attrI(c, "before"), a = attrI(c, "after"), ln = attrI(c, "line");
            auto autoOn = [&](const char* k) { const char* v = attr(c, k); return v && strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off"); };
            if (autoOn("beforeAutospacing")) b = 280;
            if (autoOn("afterAutospacing")) a = 280;
            if (b != kUnset) p.before = b;
            if (a != kUnset) p.after = a;
            if (ln != kUnset) {
                std::string rule = attrS(c, "lineRule");
                if (rule.empty() || rule == "auto") { p.line = std::clamp(ln * 100 / 240, 50, 500); p.lineTw = kUnset; }
                else { p.lineTw = ln; p.line = kUnset; }
            }
        } else if (!strcmp(n, "keepNext")) p.keepNext = onoff(c);
        else if (!strcmp(n, "keepLines")) p.keepLines = onoff(c);
        else if (!strcmp(n, "pageBreakBefore")) p.pbb = onoff(c);
        else if (!strcmp(n, "outlineLvl")) p.outline = attrI(c, "val");
        else if (!strcmp(n, "numPr")) {
            pugi::xml_node id = child(c, "numId"), lv = child(c, "ilvl");
            if (id) p.numId = attrI(id, "val", 0);
            if (lv) p.ilvl = attrI(lv, "val", 0);
        } else if (!strcmp(n, "pBdr")) {
            pugi::xml_node b = child(c, "bottom");
            std::string v = attrS(b, "val");
            if (b && v != "nil" && v != "none") {
                int sz = attrI(b, "sz", 4);
                p.border = v == "double" ? 2 : (sz >= 12 || v == "thick") ? 1 : 0;
            } else if (b) {
                p.border = -1;
            }
            if (pugi::xml_node t = child(c, "top")) p.bTop = parseBdr(t);
            if (b) p.bBottom = parseBdr(b);
        } else if (!strcmp(n, "tabs")) {
            p.hasTabs = true;
            p.tabs.clear();
            for (pugi::xml_node t = c.first_child(); t; t = t.next_sibling()) {
                if (!is(t, "tab")) continue;
                std::string v = attrS(t, "val");
                if (v == "clear" || v == "bar") continue;
                TabStop ts;
                ts.pos = attrI(t, "pos", 0);
                ts.kind = (int8_t)(v == "center" ? 1 : (v == "right" || v == "end") ? 2 : v == "decimal" ? 3 : 0);
                p.tabs.push_back(ts);
            }
        }
    }
}

struct StyleInfo {
    std::string type, name, basedOn;
    RProps r;
    PProps p;
    TblBorders tbl;                 // table styles
    bool isDefault = false;
};

struct LevelDef { std::string fmt = "decimal"; int32_t start = 1; PProps ppr; };
struct NumDef { std::string abstractId; std::map<int, int32_t> startOverride; };

// ---------------------------------------------------------------- reader

struct Reader {
    const Bytes& zip;
    ImportResult& res;
    std::string mainPart;
    std::map<std::string, Rel> rels;            // of the part being read
    std::map<std::string, StyleInfo> styles;
    std::string defaultParaStyle, defaultTableStyle;
    RProps defR;
    PProps defP;
    std::string themeMinor, themeMajor;
    std::map<std::string, std::vector<LevelDef>> abstracts;
    std::map<int32_t, NumDef> nums;
    std::map<int32_t, uint32_t> listIds;        // numId -> our list id
    uint32_t nextListId = 1;
    Profile prof = classicProfile();

    std::vector<Block>* out = nullptr;
    std::vector<Block> pendingAfter;            // text boxes found inside the current paragraph
    int fieldDepth = 0;
    std::vector<bool> fieldInResult;
    std::vector<std::string> fieldInstr;        // the instruction of each open field, as far as it is read
    std::vector<bool> fieldSkip;                // its cached result is not text (a page number in a header)
    bool skipFieldResults = false;
    int hiddenChars = 0;
    std::set<std::string> revisionAuthors;
    // notes
    pugi::xml_document footnotesXml, endnotesXml;
    bool footnotesLoaded = false, endnotesLoaded = false;
    std::vector<std::pair<int, pugi::xml_node>> notes;   // number, note element
    int noteNumber = 0;
    bool inNote = false;
    // sections
    struct SectEnd { size_t index; SectionProps sp; };
    std::vector<SectEnd> sectEnds;
    int images = 0, textboxes = 0, fields = 0, shapes = 0, tables = 0, revisions = 0;
    int depth = 0;                               // table nesting

    Reader(const Bytes& z, ImportResult& r) : zip(z), res(r) {}

    // ---- styles, theme, numbering
    void loadTheme(const std::map<std::string, Rel>& docRels) {
        for (auto& [id, rel] : docRels) {
            if (rel.type != "theme") continue;
            pugi::xml_document x;
            if (!loadXml(zip, rel.target, x)) return;
            pugi::xml_node fs = child(child(child(x.document_element(), "themeElements"), "fontScheme"), "minorFont");
            themeMinor = attrS(child(fs, "latin"), "typeface");
            fs = child(child(child(x.document_element(), "themeElements"), "fontScheme"), "majorFont");
            themeMajor = attrS(child(fs, "latin"), "typeface");
        }
    }
    void loadStyles(const std::string& part) {
        pugi::xml_document x;
        if (!loadXml(zip, part, x)) return;
        pugi::xml_node root = x.document_element();
        pugi::xml_node dd = child(root, "docDefaults");
        parseRPr(child(child(dd, "rPrDefault"), "rPr"), defR);
        parsePPr(child(child(dd, "pPrDefault"), "pPr"), defP);
        for (pugi::xml_node s = root.first_child(); s; s = s.next_sibling()) {
            if (!is(s, "style")) continue;
            StyleInfo si;
            si.type = attrS(s, "type");
            si.name = attrS(child(s, "name"), "val");
            for (auto& ch : si.name) ch = (char)tolower((unsigned char)ch);
            si.basedOn = attrS(child(s, "basedOn"), "val");
            parseRPr(child(s, "rPr"), si.r);
            parsePPr(child(s, "pPr"), si.p);
            si.tbl.parse(child(child(s, "tblPr"), "tblBorders"));
            si.isDefault = attrS(s, "default") == "1" || attrS(s, "default") == "true" || attrS(s, "default") == "on";
            std::string id = attrS(s, "styleId");
            if (si.type == "paragraph" && si.isDefault) defaultParaStyle = id;
            if (si.type == "table" && si.isDefault) defaultTableStyle = id;
            styles[id] = si;
        }
    }
    void loadNumbering(const std::string& part) {
        pugi::xml_document x;
        if (!loadXml(zip, part, x)) return;
        pugi::xml_node root = x.document_element();
        for (pugi::xml_node a = root.first_child(); a; a = a.next_sibling()) {
            if (is(a, "abstractNum")) {
                std::vector<LevelDef> lv(9);
                for (pugi::xml_node l = a.first_child(); l; l = l.next_sibling()) {
                    if (!is(l, "lvl")) continue;
                    int k = attrI(l, "ilvl", 0);
                    if (k < 0 || k > 8) continue;
                    lv[(size_t)k].fmt = attrS(child(l, "numFmt"), "val");
                    if (lv[(size_t)k].fmt.empty()) lv[(size_t)k].fmt = "decimal";
                    if (child(l, "start")) lv[(size_t)k].start = attrI(child(l, "start"), "val", 1);
                    // the level's own indent (left 720, hanging 360 and so on); numId inside it would loop
                    parsePPr(child(l, "pPr"), lv[(size_t)k].ppr);
                    lv[(size_t)k].ppr.numId = kUnset;
                    lv[(size_t)k].ppr.ilvl = kUnset;
                }
                abstracts[attrS(a, "abstractNumId")] = lv;
            } else if (is(a, "num")) {
                NumDef nd;
                nd.abstractId = attrS(child(a, "abstractNumId"), "val");
                for (pugi::xml_node o = a.first_child(); o; o = o.next_sibling()) {
                    if (!is(o, "lvlOverride")) continue;
                    pugi::xml_node so = child(o, "startOverride");
                    if (so) nd.startOverride[attrI(o, "ilvl", 0)] = attrI(so, "val", 1);
                }
                nums[attrI(a, "numId", 0)] = nd;
            }
        }
    }
    // style chain resolution (guarded against loops)
    void styleR(const std::string& id, RProps& r, int guard = 0) {
        auto it = styles.find(id);
        if (it == styles.end() || guard > 20) return;
        if (!it->second.basedOn.empty()) styleR(it->second.basedOn, r, guard + 1);
        r.over(it->second.r);
    }
    void styleP(const std::string& id, PProps& p, int guard = 0) {
        auto it = styles.find(id);
        if (it == styles.end() || guard > 20) return;
        if (!it->second.basedOn.empty()) styleP(it->second.basedOn, p, guard + 1);
        p.over(it->second.p);
    }
    StyleId mapStyle(const std::string& id) {
        std::string cur = id;
        for (int guard = 0; guard < 20 && !cur.empty(); ++guard) {
            auto it = styles.find(cur);
            if (it == styles.end()) break;
            const std::string& n = it->second.name;
            if (n == "title") return StyleId::Title;
            if (n.rfind("heading ", 0) == 0) {
                int k = atoi(n.c_str() + 8);
                if (k >= 1) return (StyleId)((int)StyleId::H1 + std::min(k, 6) - 1);
            }
            if (n == "quote" || n == "intense quote") return StyleId::Quote;
            if (n.find("code") != std::string::npos || n == "html preformatted" || n.find("source") != std::string::npos) return StyleId::Code;
            if (it->second.p.outline != kUnset && it->second.p.outline >= 0 && it->second.p.outline <= 5)
                return (StyleId)((int)StyleId::H1 + it->second.p.outline);
            cur = it->second.basedOn;
        }
        return StyleId::Normal;
    }
    std::string fontOf(const RProps& r) const {
        if (!r.font.empty()) return r.font;
        if (r.fontTheme.find("major") == 0) return themeMajor.empty() ? "Calibri Light" : themeMajor;
        if (!r.fontTheme.empty()) return themeMinor.empty() ? "Calibri" : themeMinor;
        return "Times New Roman";
    }

    // ---- formatting relative to the profile style
    CharFmt charFmt(StyleId sid, const RProps& e, const std::string& link) const {
        const StyleDef& sd = prof.styles[(int)sid];
        CharFmt f;
        std::string font = fontOf(e);
        if (font != sd.font) f.font = font;
        int32_t size = e.sz > 0 ? e.sz * 10 : 200;
        if (size != sd.size) f.size = size;
        bool b = e.b == 1, i = e.i == 1, u = e.u == 1;
        if (b != sd.bold) f.bold = b;
        if (i != sd.italic) f.italic = i;
        if (!link.empty()) { if (!u) f.underline = 0; }
        else if (u != sd.underline) f.underline = u;
        if (e.strike == 1) f.strike = 1;
        if (e.vert > 0) f.vert = e.vert;
        if (e.color >= 0) {
            uint32_t base = link.empty() ? (sd.color >= 0 ? (uint32_t)sd.color : prof.text) : prof.link;
            if ((uint32_t)e.color != base) f.color = e.color;
        }
        if (e.hl >= 0) f.highlight = e.hl;
        f.link = link;
        return f;
    }
    void paraFmt(Block& b, const PProps& e, bool list) const {
        const StyleDef& sd = prof.styles[(int)b.style];
        ParaFmt& pf = b.pf;
        Align al = e.jc == Align::Unset ? Align::Left : e.jc;
        if (al != sd.align) pf.align = al;
        // a list indent equal to the one our profile gives the level stays implicit (our own files)
        bool ownGeometry = list && e.indL == sd.indentL + prof.listIndent * (b.list.level + 1) &&
                           (e.first == kUnset || e.first == -prof.listIndent);
        if ((!list || e.indL != kUnset) && !ownGeometry) {
            int32_t l = e.indL == kUnset ? 0 : e.indL;
            if (l != sd.indentL) pf.indentL = l;
            int32_t f = e.first == kUnset ? 0 : e.first;
            if (f != sd.firstLine) pf.firstLine = f;
        }
        if (e.indR != kUnset && e.indR != 0) pf.indentR = e.indR;
        int32_t before = e.before == kUnset ? 0 : e.before, after = e.after == kUnset ? 0 : e.after;
        if (before != sd.spaceBefore) pf.spaceBefore = before;
        int32_t refAfter = list ? std::min(sd.spaceAfter, (int32_t)60) : sd.spaceAfter;
        if (after != refAfter) pf.spaceAfter = after;
        int32_t line = 100;
        if (e.line != kUnset) line = e.line;
        else if (e.lineTw != kUnset) {
            int32_t sizeTw = sd.size;   // 1/20 pt == twips
            line = std::clamp((int32_t)((double)e.lineTw * 100.0 / (sizeTw * 1.15) + 0.5), 60, 300);
        }
        if (line != sd.lineSpacing) pf.lineSpacing = line;
        bool kn = e.keepNext == 1;
        if (kn != sd.keepNext) pf.keepNext = kn;
        if (e.keepLines == 1) pf.keepLines = 1;
        if (e.pbb == 1) pf.pageBreakBefore = 1;
        pf.ruleTop = e.bTop.line;
        pf.ruleBottom = e.bBottom.line;
        pf.ruleColor = e.bBottom.line.on() ? e.bBottom.color : e.bTop.color;
        if (e.hasTabs) {
            int32_t ind = e.indL == kUnset ? 0 : e.indL;
            for (auto t : e.tabs) { t.pos = std::max(0, t.pos - ind); pf.tabs.push_back(t); }
        }
    }
    const std::vector<Block>* ctxOut = nullptr;   // last paragraph with contextual spacing
    size_t ctxIdx = 0;
    std::string ctxStyle;
    const PProps* levelPPr(const PProps& e) const {
        if (e.numId == kUnset || e.numId <= 0) return nullptr;
        auto nit = nums.find(e.numId);
        if (nit == nums.end()) return nullptr;
        auto ait = abstracts.find(nit->second.abstractId);
        if (ait == abstracts.end()) return nullptr;
        int lv = std::clamp(e.ilvl == kUnset ? 0 : e.ilvl, 0, 8);
        return &ait->second[(size_t)lv].ppr;
    }
    ListRef listRef(const PProps& e) {
        ListRef lr;
        if (e.numId == kUnset || e.numId <= 0) return lr;
        auto nit = nums.find(e.numId);
        if (nit == nums.end()) return lr;
        auto ait = abstracts.find(nit->second.abstractId);
        int lv = std::clamp(e.ilvl == kUnset ? 0 : e.ilvl, 0, 8);
        LevelDef ld;
        if (ait != abstracts.end()) ld = ait->second[(size_t)lv];
        auto so = nit->second.startOverride.find(lv);
        int32_t start = so != nit->second.startOverride.end() ? so->second : ld.start;
        const std::string& f = ld.fmt;
        if (f == "none") return lr;
        if (f == "bullet") lr.kind = ListKind::Bullet;
        else if (f == "lowerLetter") lr.kind = ListKind::LowerLetter;
        else if (f == "upperLetter") lr.kind = ListKind::UpperLetter;
        else if (f == "lowerRoman") lr.kind = ListKind::LowerRoman;
        else if (f == "upperRoman") lr.kind = ListKind::UpperRoman;
        else lr.kind = ListKind::Decimal;
        lr.level = (uint8_t)lv;
        auto lid = listIds.find(e.numId);
        if (lid == listIds.end()) lid = listIds.emplace(e.numId, nextListId++).first;
        lr.id = lid->second;
        lr.start = std::max(0, start);
        return lr;
    }

    // ---- paragraph building
    struct ParaCtx {
        Block cur;
        StyleId sid = StyleId::Normal;
        std::string pStyle;
        bool brokeAtEnd = false;    // a page break was the last thing seen
        bool any = false;           // the paragraph produced text or a break
    };
    bool emitting() const {
        if (fieldDepth == 0) return true;
        if (skipFieldResults) return false;
        for (size_t i = 0; i < fieldInResult.size(); ++i)
            if (!fieldInResult[i] || (i < fieldSkip.size() && fieldSkip[i])) return false;
        return true;
    }
    // A page number or page count field of a header or footer: it becomes "{PAGE}" or "{PAGES}" in the text,
    // because the number comes from the layout and not from the result Word cached in the file.
    bool pageFieldToken(ParaCtx& pc, const CharFmt& f) {
        if (!inHeaderPart_ || fieldInstr.empty()) return false;
        int k = pageFieldKind(fieldInstr.back());
        fieldInstr.back().clear();
        if (!k) return false;
        for (size_t i = 0; i + 1 < fieldInResult.size(); ++i)      // not inside the code of an outer field
            if (!fieldInResult[i] || (i < fieldSkip.size() && fieldSkip[i])) return false;
        appendText(pc, k == 1 ? Text(kPageField) : Text(kPagesField), f);
        return true;
    }
    void appendText(ParaCtx& pc, const Text& t, const CharFmt& f) {
        if (t.empty()) return;
        pc.cur.text += t;
        if (!pc.cur.runs.empty() && pc.cur.runs.back().fmt == f) pc.cur.runs.back().len += (int32_t)t.size();
        else pc.cur.runs.push_back({(int32_t)t.size(), f});
        pc.brokeAtEnd = false;
        pc.any = true;
    }
    void pageBreak(ParaCtx& pc) {
        if (!out || depth > 0 || inNote) return;
        if (!pc.cur.text.empty()) {
            out->push_back(pc.cur);
            Block next;
            next.style = pc.cur.style;
            next.pf = pc.cur.pf;
            pc.cur = next;
        }
        Block pb;
        pb.kind = BlockKind::PageBreak;
        out->push_back(pb);
        pc.brokeAtEnd = true;
        pc.any = true;
    }

    void runContent(ParaCtx& pc, const pugi::xml_node& r, const std::string& link) {
        RProps e = defR;
        RProps direct;
        parseRPr(child(r, "rPr"), direct);
        // paragraph style, then character style, then direct
        styleR(pc.pStyle, e);
        if (!direct.rStyle.empty()) styleR(direct.rStyle, e);
        e.over(direct);
        CharFmt f = charFmt(pc.sid, e, link);
        bool hidden = e.vanish == 1;
        for (pugi::xml_node c = r.first_child(); c; c = c.next_sibling()) {
            if (c.type() != pugi::node_element) continue;
            const char* n = lname(c.name());
            if (!strcmp(n, "rPr")) continue;
            if (!strcmp(n, "fldChar")) {
                std::string t = attrS(c, "fldCharType");
                if (t == "begin") {
                    ++fieldDepth;
                    fieldInResult.push_back(false);
                    fieldInstr.emplace_back();
                    fieldSkip.push_back(false);
                    ++fields;
                } else if (t == "separate" && !fieldInResult.empty()) {
                    bool token = pageFieldToken(pc, f);
                    fieldInResult.back() = true;
                    if (token && !fieldSkip.empty()) fieldSkip.back() = true;
                } else if (t == "end" && fieldDepth > 0) {
                    if (!fieldInResult.back()) pageFieldToken(pc, f);      // a field without a cached result
                    --fieldDepth;
                    fieldInResult.pop_back();
                    if (!fieldInstr.empty()) fieldInstr.pop_back();
                    if (!fieldSkip.empty()) fieldSkip.pop_back();
                }
                continue;
            }
            if (!strcmp(n, "instrText")) {
                if (!fieldInstr.empty() && !fieldInResult.empty() && !fieldInResult.back()) fieldInstr.back() += textOfNode(c);
                continue;
            }
            if (!emitting()) continue;
            if (!strcmp(n, "t")) {
                Text t = textOf(textOfNode(c));
                if (hidden) { hiddenChars += (int)t.size(); continue; }
                if (e.caps == 1) for (auto& ch : t) ch = upper16(ch);
                appendText(pc, t, f);
            } else if (!strcmp(n, "tab") || !strcmp(n, "ptab")) {
                if (!hidden) appendText(pc, u"\t", f);
            } else if (!strcmp(n, "br")) {
                std::string t = attrS(c, "type");
                if (t == "page") pageBreak(pc);
                else if (!hidden) appendText(pc, Text(1, kLineBreak), f);
            } else if (!strcmp(n, "cr")) {
                if (!hidden) appendText(pc, Text(1, kLineBreak), f);
            } else if (!strcmp(n, "noBreakHyphen")) {
                appendText(pc, Text(1, (char16_t)0x2011), f);
            } else if (!strcmp(n, "softHyphen")) {
                appendText(pc, Text(1, (char16_t)0x00AD), f);
            } else if (!strcmp(n, "sym")) {
                appendText(pc, Text(1, symbolChar(attrS(c, "font"), attrS(c, "char"))), f);
            } else if (!strcmp(n, "footnoteReference") || !strcmp(n, "endnoteReference")) {
                noteReference(pc, c, !strcmp(n, "endnoteReference"), f);
            } else if (!strcmp(n, "drawing") || !strcmp(n, "pict") || !strcmp(n, "object")) {
                graphic(pc, c, f);
            } else if (!strcmp(n, "AlternateContent")) {
                pugi::xml_node ch = child(c, "Choice");
                if (!ch) ch = child(c, "Fallback");
                for (pugi::xml_node g = ch.first_child(); g; g = g.next_sibling()) graphic(pc, g, f);
            } else if (!strcmp(n, "delText")) {
                ++revisions;
            }
        }
    }

    // a picture part by relationship id -> media id (0 when it cannot be shown: EMF, WMF, missing)
    std::map<std::string, uint64_t> mediaOfTarget_;
    uint64_t mediaFor(const std::string& rid) {
        auto it = rels.find(rid);
        if (it == rels.end() || it->second.external) return 0;
        const std::string& target = it->second.target;
        auto m = mediaOfTarget_.find(target);
        if (m != mediaOfTarget_.end()) return m->second;
        std::string data;
        uint64_t id = 0;
        if (zipRead(zip, target, data)) {
            img::Info info;
            Bytes b(data.begin(), data.end());
            if (img::probe(b, info) && !info.mime.empty() && info.mime != "image/heic") {
                Media md;
                md.mime = info.mime;
                md.data = std::move(b);
                md.pxW = info.w;
                md.pxH = info.h;
                id = res.doc.addMedia(std::move(md));
            }
        }
        mediaOfTarget_[target] = id;
        return id;
    }
    static int32_t emuToTw(const std::string& s) { return (int32_t)(atoll(s.c_str()) / 635); }
    // VML size "width:120pt;height:40pt" -> twips
    static int32_t vmlLen(const std::string& style, const char* key) {
        size_t p = style.find(key);
        if (p == std::string::npos) return 0;
        p += strlen(key);
        double v = atof(style.c_str() + p);
        size_t u = p;
        while (u < style.size() && (isdigit((unsigned char)style[u]) || style[u] == '.' || style[u] == '-')) ++u;
        std::string unit = style.substr(u, 2);
        if (unit == "pt") return (int32_t)(v * 20);
        if (unit == "in") return (int32_t)(v * 1440);
        if (unit == "cm") return (int32_t)(v / 2.54 * 1440);
        if (unit == "mm") return (int32_t)(v / 25.4 * 1440);
        return (int32_t)(v * 15);   // px
    }
    struct PendingFloat { uint64_t tempAnchor; Float f; };
    std::vector<PendingFloat> pendingFloats_;
    std::vector<Float> hdrFloats_;   // anchored in a header that is being read
    bool inHeaderPart_ = false;
    uint64_t tempIds_ = 1ULL << 40;

    bool picture(ParaCtx& pc, const pugi::xml_node& g, const CharFmt& f) {
        // DrawingML: wp:inline (in the line) or wp:anchor (floating)
        pugi::xml_node frame;
        for (pugi::xml_node c = g.first_child(); c; c = c.next_sibling())
            if (is(c, "inline") || is(c, "anchor")) { frame = c; break; }
        if (frame) {
            pugi::xml_node blip;
            std::vector<pugi::xml_node> st{frame};
            while (!st.empty() && !blip) {
                pugi::xml_node n = st.back();
                st.pop_back();
                for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
                    if (is(c, "blip")) { blip = c; break; }
                    if (c.type() == pugi::node_element) st.push_back(c);
                }
            }
            if (!blip) return false;
            uint64_t media = mediaFor(attrS(blip, "embed"));
            if (!media) return false;
            pugi::xml_node ext = child(frame, "extent");
            int32_t w = std::max(15, emuToTw(attrS(ext, "cx"))), h = std::max(15, emuToTw(attrS(ext, "cy")));
            if (is(frame, "inline") || (depth > 0 && !inHeaderPart_)) {
                CharFmt imf = f;
                imf.img = media;
                imf.imgW = w;
                imf.imgH = h;
                appendText(pc, Text(1, kObject), imf);
                return true;
            }
            Float fl;
            fl.media = media;
            fl.w = w;
            fl.h = h;
            fl.behind = attrS(frame, "behindDoc") == "1";
            pugi::xml_node ph = child(frame, "positionH"), pv = child(frame, "positionV");
            std::string hr = attrS(ph, "relativeFrom"), vr = attrS(pv, "relativeFrom");
            int32_t x = emuToTw(textOfNode(child(ph, "posOffset"))), y = emuToTw(textOfNode(child(pv, "posOffset")));
            std::string align = textOfNode(child(ph, "align"));
            const SectionProps& sp = curSect_;
            int32_t contentW = sp.width() - sp.marginL - sp.marginR;
            if (!align.empty()) x = align == "center" ? (contentW - w) / 2 : align == "right" ? contentW - w : 0;
            if (hr != "page") x += sp.marginL;
            if (hr == "page" && !align.empty()) x += 0;
            fl.x = x;
            fl.y = y + (vr == "margin" || vr == "topMargin" ? sp.marginT : 0);
            fl.yFromPage = vr == "page" || vr == "margin" || vr == "topMargin";
            fl.kind = 0;
            if (inHeaderPart_) {
                fl.rule = FloatRule::All;
                if (!fl.yFromPage) fl.y += sp.headerDist;
                hdrFloats_.push_back(fl);
                return true;
            }
            fl.rule = FloatRule::Here;
            if (!pc.cur.id) pc.cur.id = tempIds_++;
            pendingFloats_.push_back({pc.cur.id, fl});
            return true;
        }
        // VML: v:shape with v:imagedata (old documents and the Fallback of new ones)
        pugi::xml_node shape, data;
        std::vector<pugi::xml_node> st{g};
        while (!st.empty() && !data) {
            pugi::xml_node n = st.back();
            st.pop_back();
            for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
                if (is(c, "imagedata")) { data = c; break; }
                if (is(c, "shape")) shape = c;
                if (c.type() == pugi::node_element) st.push_back(c);
            }
        }
        if (!data) return false;
        uint64_t media = mediaFor(attrS(data, "id"));
        if (!media) return false;
        std::string style = attrS(shape, "style");
        int32_t w = vmlLen(style, "width:"), h = vmlLen(style, "height:");
        auto m = res.doc.media.find(media);
        if (w <= 0 && m != res.doc.media.end()) w = m->second.pxW * 15;
        if (h <= 0 && m != res.doc.media.end()) h = m->second.pxH * 15;
        CharFmt imf = f;
        imf.img = media;
        imf.imgW = std::max(15, w);
        imf.imgH = std::max(15, h);
        appendText(pc, Text(1, kObject), imf);
        return true;
    }
    SectionProps curSect_;

    void graphic(ParaCtx& pc, const pugi::xml_node& g, const CharFmt& f) {
        // pictures come in (inline or floating), text boxes become paragraphs after the anchor, other shapes are dropped
        if (picture(pc, g, f)) return;
        std::vector<pugi::xml_node> boxes;
        bool picture = false, hr = false;
        std::vector<pugi::xml_node> stack{g};
        while (!stack.empty()) {
            pugi::xml_node n = stack.back();
            stack.pop_back();
            for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
                if (c.type() != pugi::node_element) continue;
                if (is(c, "txbxContent")) { boxes.push_back(c); continue; }
                if (is(c, "Fallback")) continue;   // VML duplicate of the drawing
                if (is(c, "blip") || is(c, "imagedata")) picture = true;
                if (is(c, "rect") && attrS(c, "hr") == "t") hr = true;
                stack.push_back(c);
            }
        }
        if (hr && depth == 0 && out) {
            Block s;
            s.kind = BlockKind::Separator;
            pendingAfter.push_back(s);
            return;
        }
        if (!boxes.empty()) {
            ++textboxes;
            std::vector<Block>* keep = out;
            std::vector<Block> tmp;
            out = &tmp;
            std::vector<Block> savedPending;
            savedPending.swap(pendingAfter);
            for (auto& b : boxes) bodyContent(b);
            savedPending.swap(pendingAfter);
            out = keep;
            for (auto& b : tmp) if (b.kind == BlockKind::Paragraph) pendingAfter.push_back(std::move(b));
            return;
        }
        if (picture) ++images;
        else ++shapes;
        (void)pc;
    }

    void noteReference(ParaCtx& pc, const pugi::xml_node& c, bool endnote, const CharFmt& f) {
        if (inNote) return;
        pugi::xml_document& x = endnote ? endnotesXml : footnotesXml;
        bool& loaded = endnote ? endnotesLoaded : footnotesLoaded;
        if (!loaded) {
            loaded = true;
            for (auto& [id, rel] : docRels())
                if (rel.type == (endnote ? "endnotes" : "footnotes")) loadXml(zip, rel.target, x);
        }
        std::string id = attrS(c, "id");
        for (pugi::xml_node n = x.document_element().first_child(); n; n = n.next_sibling()) {
            if (attrS(n, "id") != id) continue;
            ++noteNumber;
            notes.push_back({noteNumber, n});
            CharFmt sup = f;
            sup.vert = 1;
            appendText(pc, textOf(std::to_string(noteNumber)), sup);
            break;
        }
    }

    std::map<std::string, Rel> docRels_;
    const std::map<std::string, Rel>& docRels() const { return docRels_; }

    void inlineContent(ParaCtx& pc, const pugi::xml_node& parent, const std::string& link) {
        for (pugi::xml_node c = parent.first_child(); c; c = c.next_sibling()) {
            if (c.type() != pugi::node_element) continue;
            const char* n = lname(c.name());
            if (!strcmp(n, "r")) runContent(pc, c, link);
            else if (!strcmp(n, "hyperlink")) {
                std::string url = link;
                std::string rid = attrS(c, "id");
                auto it = rels.find(rid);
                if (it != rels.end() && it->second.external) url = it->second.target;
                inlineContent(pc, c, url);
            } else if (!strcmp(n, "ins") || !strcmp(n, "moveTo")) {
                ++revisions;
                std::string a = attrS(c, "author");
                if (!a.empty()) revisionAuthors.insert(a);
                inlineContent(pc, c, link);
            } else if (!strcmp(n, "del") || !strcmp(n, "moveFrom")) {
                ++revisions;
                std::string a = attrS(c, "author");
                if (!a.empty()) revisionAuthors.insert(a);
            } else if (!strcmp(n, "smartTag") || !strcmp(n, "customXml") || !strcmp(n, "dir") || !strcmp(n, "bdo")) {
                inlineContent(pc, c, link);
            } else if (!strcmp(n, "sdt")) {
                inlineContent(pc, child(c, "sdtContent"), link);
            } else if (!strcmp(n, "fldSimple")) {
                ++fields;
                int k = inHeaderPart_ ? pageFieldKind(attrS(c, "instr")) : 0;
                if (k) { if (emitting()) appendText(pc, k == 1 ? Text(kPageField) : Text(kPagesField), CharFmt{}); }
                else if (!skipFieldResults) inlineContent(pc, c, link);
            } else if (!strcmp(n, "oMath") || !strcmp(n, "oMathPara")) {
                std::string s;
                std::vector<pugi::xml_node> st{c};
                while (!st.empty()) {
                    pugi::xml_node m = st.back();
                    st.pop_back();
                    std::vector<pugi::xml_node> kids;
                    for (pugi::xml_node k = m.first_child(); k; k = k.next_sibling()) kids.push_back(k);
                    for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                        if (is(*it, "t")) s += textOfNode(*it);
                        else if (it->type() == pugi::node_element) st.push_back(*it);
                    }
                }
                CharFmt f;
                f.italic = 1;
                appendText(pc, textOf(s), f);
            }
        }
    }

    SectionProps sectProps(const pugi::xml_node& s) {
        SectionProps sp;
        pugi::xml_node sz = child(s, "pgSz");
        if (sz) {
            int32_t w = attrI(sz, "w", 11906), h = attrI(sz, "h", 16838);
            bool land = attrS(sz, "orient") == "landscape" || w > h;
            sp.landscape = land;
            sp.pageW = std::min(w, h);
            sp.pageH = std::max(w, h);
        }
        pugi::xml_node m = child(s, "pgMar");
        if (m) {
            auto g = [&](const char* k, int32_t def) { int32_t v = attrI(m, k, def); return v == kUnset ? def : std::abs(v); };
            sp.marginT = g("top", sp.marginT);
            sp.marginB = g("bottom", sp.marginB);
            sp.marginL = g("left", sp.marginL);
            sp.marginR = g("right", sp.marginR);
            sp.headerDist = g("header", sp.headerDist);
            sp.footerDist = g("footer", sp.footerDist);
        }
        sp.firstDifferent = onoff(child(s, "titlePg")) == 1;
        for (pugi::xml_node c = s.first_child(); c; c = c.next_sibling()) {
            bool hdr = is(c, "headerReference"), ftr = is(c, "footerReference");
            if (!hdr && !ftr) continue;
            if (attrS(c, "type") != "default" && !attrS(c, "type").empty()) continue;
            auto it = docRels_.find(attrS(c, "id"));
            if (it == docRels_.end()) continue;
            std::vector<HfPara> paras;
            hfColor_ = -1;
            inHeaderPart_ = true;
            curSect_ = sp;
            hdrFloats_.clear();
            headerFooterText(it->second.target, paras);
            inHeaderPart_ = false;
            for (auto& fl : hdrFloats_) {
                bool dup = false;
                for (auto& e : res.doc.floats) if (e.media == fl.media && e.x == fl.x && e.y == fl.y && e.rule == FloatRule::All) dup = true;
                if (!dup) { fl.id = tempIds_++; res.doc.floats.push_back(fl); }
            }
            for (auto& p : paras)
                for (auto& ch : p.text) if (ch == kObject) ch = u' ';
            if (hfColor_ >= 0 && hfColor_ != 0 && sp.hfColor < 0) sp.hfColor = hfColor_;
            applyHeaderFooter(sp, hdr, paras);
            if (paras.size() > 4) res.report.add("headers");
        }
        return sp;
    }
    int64_t hfColor_ = -1;

    // The paragraphs of a header or footer part: plain text, page fields as "{PAGE}" and "{PAGES}".
    void headerFooterText(const std::string& part, std::vector<HfPara>& paras) {
        pugi::xml_document x;
        if (!loadXml(zip, part, x)) return;
        auto savedRels = rels;
        rels = readRels(zip, part);
        std::vector<Block>* keep = out;
        std::vector<Block> tmp;
        out = &tmp;
        int savedFields = fields, savedImages = images, savedShapes = shapes, savedTables = tables;
        int savedDepth = depth;
        depth = 1;   // no page breaks or sections from here
        for (pugi::xml_node c = x.document_element().first_child(); c; c = c.next_sibling()) {
            if (is(c, "p")) paragraph(c);
            else if (is(c, "tbl") || is(c, "sdt")) bodyContent(c);
        }
        depth = savedDepth;
        fields = savedFields;
        images = savedImages;
        shapes = savedShapes;
        tables = savedTables;
        out = keep;
        rels = savedRels;
        for (auto& b : tmp) {
            if (hfColor_ < 0)
                for (auto& r : b.runs)
                    if (r.fmt.color >= 0) { hfColor_ = r.fmt.color; break; }
            Text t = b.text;
            for (auto& ch : t) {
                if (ch == u'\t') ch = u' ';
                else if (ch == kLineBreak) ch = u'\n';
            }
            size_t s = t.find_first_not_of(u" \n"), e = t.find_last_not_of(u" \n");
            if (s == Text::npos) continue;
            Align al = b.pf.align == Align::Unset ? prof.styles[(int)b.style].align : b.pf.align;
            paras.push_back({t.substr(s, e - s + 1), al});
        }
    }

    void paragraph(const pugi::xml_node& p) {
        pugi::xml_node ppr = child(p, "pPr");
        PProps direct;
        parsePPr(ppr, direct);
        ParaCtx pc;
        pc.pStyle = attrS(child(ppr, "pStyle"), "val");
        if (pc.pStyle.empty() || !styles.count(pc.pStyle)) pc.pStyle = defaultParaStyle;
        PProps e = defP;
        styleP(pc.pStyle, e);
        e.over(direct);
        // Word's order: style, then the numbering level, then direct formatting. The level carries the
        // list indent (left 720, hanging 360) that Google Docs and Word show and that we lost before.
        if (const PProps* lp = inNote ? nullptr : levelPPr(e)) {
            PProps e2 = defP;
            styleP(pc.pStyle, e2);
            e2.over(*lp);
            e2.over(direct);
            e2.numId = e.numId;
            e2.ilvl = e.ilvl;
            e = e2;
        }
        pc.sid = inNote ? StyleId::Normal : mapStyle(pc.pStyle);
        pc.cur.style = pc.sid;
        ListRef lr = inNote ? ListRef{} : listRef(e);
        pc.cur.list = lr;
        paraFmt(pc.cur, e, lr.kind != ListKind::None);
        if (lr.kind != ListKind::None && pc.sid == StyleId::Normal) {
            // list paragraphs carry Word's "List Paragraph" indent; ours comes from the list level
        }
        inlineContent(pc, p, std::string());
        pugi::xml_node sect = child(ppr, "sectPr");
        bool empty = pc.cur.text.empty();
        if (empty && !pc.any && e.border >= 0 && depth == 0) {
            Block s;
            s.kind = BlockKind::Separator;
            s.sepKind = e.border;
            out->push_back(s);
        } else if (!(empty && pc.brokeAtEnd) && !(empty && sect && depth == 0)) {
            out->push_back(pc.cur);
            // Word, LibreOffice and Google Docs drop the space between neighbours of one style with
            // contextualSpacing (list paragraphs): compact lists instead of a gap after every item
            if (e.ctx == 1) {
                if (ctxOut == out && ctxIdx + 2 == out->size() && ctxStyle == pc.pStyle) {
                    (*out)[ctxIdx].pf.spaceAfter = 0;
                    out->back().pf.spaceBefore = 0;
                }
                ctxOut = out;
                ctxIdx = out->size() - 1;
                ctxStyle = pc.pStyle;
            } else {
                ctxOut = nullptr;
            }
        }
        for (auto& b : pendingAfter) out->push_back(std::move(b));
        pendingAfter.clear();
        if (sect && depth == 0 && !inNote) sectEnds.push_back({out->size(), sectProps(sect)});
    }

    void flatTable(const pugi::xml_node& t) {
        ++depth;
        for (pugi::xml_node tr = t.first_child(); tr; tr = tr.next_sibling()) {
            if (!is(tr, "tr")) continue;
            Block row;
            row.style = StyleId::Normal;
            bool firstCell = true;
            for (pugi::xml_node tc = tr.first_child(); tc; tc = tc.next_sibling()) {
                pugi::xml_node cell = tc;
                if (is(tc, "sdt")) cell = child(child(tc, "sdtContent"), "tc");
                if (!is(cell, "tc")) continue;
                pugi::xml_node vm = child(child(cell, "tcPr"), "vMerge");
                bool continued = vm && attrS(vm, "val") != "restart";
                std::vector<Block>* keep = out;
                std::vector<Block> tmp;
                out = &tmp;
                if (!continued) bodyContent(cell);
                out = keep;
                if (!firstCell) {
                    CharFmt sepFmt = row.runs.empty() ? CharFmt{} : row.runs.back().fmt;
                    sepFmt.link.clear();
                    insertText(row, row.length(), u"\t", sepFmt);
                }
                firstCell = false;
                bool firstPara = true;
                for (auto& b : tmp) {
                    if (!b.isText()) continue;
                    if (row.runs.empty() && row.text.empty()) { row.pf = b.pf; }
                    if (!firstPara && !b.text.empty()) insertText(row, row.length(), u" ", CharFmt{});
                    if (!b.text.empty()) { appendBlock(row, b); firstPara = false; }
                }
            }
            normalizeRuns(row);
            row.pf.align = Align::Unset;
            out->push_back(row);
        }
        --depth;
    }

    uint32_t nextTableId = 1;
    // real tables: every cell paragraph keeps its cell (nested tables become text rows inside the cell)
    void table(const pugi::xml_node& t) {
        ++tables;
        if (depth > 0 || inNote || !out) { flatTable(t); return; }
        ++depth;
        uint32_t tid = nextTableId++;
        std::vector<int32_t> grid;
        for (pugi::xml_node gc = child(t, "tblGrid").first_child(); gc; gc = gc.next_sibling())
            if (is(gc, "gridCol")) grid.push_back(std::max(0, attrI(gc, "w", 0)));
        // The lines of the table (ADR-0028): its style, then its own tblBorders, then every cell's tcBorders.
        // A table that names none has none, as in Word.
        TblBorders tb;
        {
            pugi::xml_node tpr = child(t, "tblPr");
            std::string sid = attrS(child(tpr, "tblStyle"), "val");
            if (sid.empty()) sid = defaultTableStyle;
            std::vector<const StyleInfo*> chain;
            for (int guard = 0; guard < 12 && !sid.empty(); ++guard) {
                auto it = styles.find(sid);
                if (it == styles.end()) break;
                chain.push_back(&it->second);
                sid = it->second.basedOn;
            }
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) tb.over((*it)->tbl);
            TblBorders own;
            own.parse(child(tpr, "tblBorders"));
            tb.over(own);
        }
        int rows = 0;
        for (pugi::xml_node tr = t.first_child(); tr; tr = tr.next_sibling()) rows += is(tr, "tr");
        uint16_t r = 0;
        for (pugi::xml_node tr = t.first_child(); tr; tr = tr.next_sibling()) {
            if (!is(tr, "tr")) continue;
            bool header = onoff(child(child(tr, "trPr"), "tblHeader")) == 1;
            int cellsInRow = 0, cellNo = 0;
            for (pugi::xml_node tc = tr.first_child(); tc; tc = tc.next_sibling())
                cellsInRow += is(tc, "tc") || (is(tc, "sdt") && child(child(tc, "sdtContent"), "tc"));
            int gridBefore = attrI(child(child(tr, "trPr"), "gridBefore"), "val", 0);
            uint16_t col = (uint16_t)std::max(0, gridBefore);
            for (pugi::xml_node tc = tr.first_child(); tc; tc = tc.next_sibling()) {
                pugi::xml_node cell = tc;
                if (is(tc, "sdt")) cell = child(child(tc, "sdtContent"), "tc");
                if (!is(cell, "tc")) continue;
                pugi::xml_node pr = child(cell, "tcPr");
                int span = std::max(1, attrI(child(pr, "gridSpan"), "val", 1));
                pugi::xml_node vm = child(pr, "vMerge");
                int8_t vmerge = !vm ? 0 : (attrS(vm, "val") == "restart" ? 1 : 2);
                int32_t width = 0;
                if (!grid.empty() && (size_t)col + span <= grid.size()) for (int k = 0; k < span; ++k) width += grid[(size_t)col + k];
                else if (attrS(child(pr, "tcW"), "type") == "dxa") width = attrI(child(pr, "tcW"), "w", 0);
                int64_t shade = -1;
                pugi::xml_node shd = child(pr, "shd");
                if (shd) {
                    int64_t f = hexColor(attr(shd, "fill"));
                    if (f >= 0 && f != 0xFFFFFF) shade = f;
                }
                CellRef ref{tid, r, col, (uint16_t)span, vmerge, std::max(0, width), shade, header};
                {
                    TblBorders own;
                    own.parse(child(pr, "tcBorders"));
                    ++cellNo;
                    // a side on the edge of the table takes the outer line, any other the inside one
                    int from[4] = {r == 0 ? 0 : 4, cellNo == 1 ? 1 : 5, r + 1 == rows ? 2 : 4, cellNo == cellsInRow ? 3 : 5};
                    BorderLine* to[4] = {&ref.bT, &ref.bL, &ref.bB, &ref.bR};
                    for (int k = 0; k < 4; ++k) {
                        const Bdr& b = own.s[k].set ? own.s[k] : tb.s[from[k]];
                        *to[k] = b.line;
                        if (b.line.on() && b.color > 0) to[k]->color = (int32_t)b.color;   // every side has its own colour
                    }
                }
                std::vector<Block>* keep = out;
                std::vector<Block> tmp;
                out = &tmp;
                bodyContent(cell);
                out = keep;
                bool any = false;
                for (auto& b : tmp) {
                    if (!b.isText()) continue;
                    b.cell = ref;
                    out->push_back(std::move(b));
                    any = true;
                }
                if (!any) {
                    Block b;
                    b.cell = ref;
                    out->push_back(b);
                }
                col = (uint16_t)(col + span);
            }
            ++r;
        }
        --depth;
    }

    void bodyContent(const pugi::xml_node& parent) {
        for (pugi::xml_node c = parent.first_child(); c; c = c.next_sibling()) {
            if (c.type() != pugi::node_element) continue;
            if (is(c, "p")) paragraph(c);
            else if (is(c, "tbl")) table(c);
            else if (is(c, "sdt")) bodyContent(child(c, "sdtContent"));
            else if (is(c, "customXml")) bodyContent(c);
            else if (is(c, "altChunk")) ++shapes;
        }
    }

    // ---- metadata and traces (ADR-0010)
    void properties() {
        static const std::pair<const char*, const char*> coreMap[] = {
            {"title", "title"}, {"subject", "subject"}, {"creator", "author"}, {"keywords", "keywords"}, {"description", "description"},
            {"category", "category"}, {"contentStatus", "status"}, {"language", "language"}, {"lastModifiedBy", "lastModifiedBy"},
            {"revision", "revision"}, {"version", "version"}, {"created", "created"}, {"modified", "modified"},
            {"lastPrinted", "printed"}, {"identifier", "identifier"}};
        static const std::pair<const char*, const char*> appMap[] = {
            {"Company", "company"}, {"Manager", "manager"}, {"Template", "template"}, {"Application", "application"}, {"AppVersion", "appVersion"}};
        auto pkg = readRels(zip, "");
        std::string coreName = "docProps/core.xml", appName = "docProps/app.xml", customName = "docProps/custom.xml";
        for (auto& [id, r] : pkg) {
            if (r.type == "core-properties") coreName = r.target;
            else if (r.type == "extended-properties") appName = r.target;
            else if (r.type == "custom-properties") customName = r.target;
            else if (r.type == "thumbnail") res.traces.push_back("thumbnail");
        }
        pugi::xml_document x;
        if (loadXml(zip, coreName, x)) {
            for (pugi::xml_node c = x.document_element().first_child(); c; c = c.next_sibling()) {
                if (c.type() != pugi::node_element) continue;
                std::string v = textOfNode(c), key = std::string("core:") + lname(c.name());
                for (auto& [k, m] : coreMap) if (!strcmp(lname(c.name()), k)) key = m;
                if (!v.empty()) res.sourceProps[key] = v;
            }
        }
        pugi::xml_document a;
        if (loadXml(zip, appName, a)) {
            for (pugi::xml_node c = a.document_element().first_child(); c; c = c.next_sibling()) {
                if (c.type() != pugi::node_element || c.first_child().type() == pugi::node_element) continue;
                std::string v = textOfNode(c), key = std::string("app:") + lname(c.name());
                for (auto& [k, m] : appMap) if (!strcmp(lname(c.name()), k)) key = m;
                if (!v.empty()) res.sourceProps[key] = v;
            }
            auto tp = res.sourceProps.find("template");
            if (tp != res.sourceProps.end() && !tp->second.empty()) res.traces.push_back("template:" + tp->second);
        }
        pugi::xml_document cu;
        if (loadXml(zip, customName, cu)) {
            int n = 0;
            for (pugi::xml_node c = cu.document_element().first_child(); c; c = c.next_sibling()) {
                if (!is(c, "property")) continue;
                std::string v;
                for (pugi::xml_node vv = c.first_child(); vv; vv = vv.next_sibling()) v += textOfNode(vv);
                res.sourceProps["custom:" + attrS(c, "name")] = v;
                ++n;
            }
            if (n) res.traces.push_back("custom_properties:" + std::to_string(n));
        }
        // settings: rsids, attached template, document variables
        for (auto& [id, r] : docRels_) {
            if (r.type == "settings") {
                pugi::xml_document s;
                if (!loadXml(zip, r.target, s)) continue;
                pugi::xml_node root = s.document_element();
                int rs = 0;
                for (pugi::xml_node k = child(root, "rsids").first_child(); k; k = k.next_sibling()) if (is(k, "rsid")) ++rs;
                if (rs) res.traces.push_back("rsid:" + std::to_string(rs));
                if (child(root, "attachedTemplate")) res.traces.push_back("attached_template");
                if (pugi::xml_node ah = child(root, "autoHyphenation")) {
                    std::string v = attrS(ah, "val");
                    res.doc.autoHyphen = !(v == "0" || v == "false" || v == "off");
                }
                int dv = 0;
                for (pugi::xml_node k = child(root, "docVars").first_child(); k; k = k.next_sibling()) if (k.type() == pugi::node_element) ++dv;
                if (dv) res.traces.push_back("docvars:" + std::to_string(dv));
            } else if (r.type == "comments") {
                pugi::xml_document cm;
                if (!loadXml(zip, r.target, cm)) continue;
                std::set<std::string> authors;
                int n = 0;
                for (pugi::xml_node k = cm.document_element().first_child(); k; k = k.next_sibling()) {
                    if (!is(k, "comment")) continue;
                    ++n;
                    std::string au = attrS(k, "author");
                    if (!au.empty()) authors.insert(au);
                }
                if (n) res.report.add("comments", n);
                for (auto& au : authors) res.traces.push_back("comment_author:" + au);
            } else if (r.type == "people") {
                res.traces.push_back("people");
            } else if (r.type == "vbaProject") {
                res.traces.push_back("macros");
            }
        }
        int customXml = 0;
        for (auto& n : zipNames(zip)) if (n.rfind("customXml/item", 0) == 0 && n.find("Props") == std::string::npos && n.find(".rels") == std::string::npos) ++customXml;
        if (customXml) res.traces.push_back("customxml:" + std::to_string(customXml));
        for (auto& au : revisionAuthors) res.traces.push_back("revision_author:" + au);
        if (hiddenChars) res.traces.push_back("hidden_text:" + std::to_string(hiddenChars));
    }

    // ---- where and with what the file was made (as far as the file tells)
    std::map<std::string, int> langs;
    void countLang(const pugi::xml_node& root) {
        std::vector<pugi::xml_node> st{root};
        int guard = 0;
        while (!st.empty() && guard++ < 400000) {
            pugi::xml_node n = st.back();
            st.pop_back();
            if (is(n, "lang")) {
                // only the main language: eastAsia and bidi carry Word's defaults (zh-CN, ar-SA) and say nothing
                std::string v = attrS(n, "val");
                if (!v.empty() && v != "x-none") langs[v]++;
            }
            for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) if (c.type() == pugi::node_element) st.push_back(c);
        }
    }
    void addOrigin(const std::string& k, const std::string& v) {
        if (v.empty()) return;
        for (auto& [kk, vv] : res.origin) if (kk == k && vv == v) return;
        res.origin.push_back({k, v});
    }
    void pathClues(const std::string& raw) {
        std::string p = raw;
        if (p.rfind("file:///", 0) == 0) p = p.substr(8);
        else if (p.rfind("file://", 0) == 0) p = "\\\\" + p.substr(7);
        bool winPath = p.find(":\\") != std::string::npos || p.find(":/") == 1 || p.rfind("\\\\", 0) == 0;
        if (winPath) for (auto& ch : p) if (ch == '/') ch = '\\';
        bool local = (p.size() > 2 && p[1] == ':') || p.rfind("\\\\", 0) == 0 || p.rfind("/Users/", 0) == 0 || p.rfind("/home/", 0) == 0;
        if (!local) return;
        addOrigin("path", p);
        if (p.size() > 2 && p[1] == ':') addOrigin("os", "Windows");
        if (p.rfind("/Users/", 0) == 0) addOrigin("os", "macOS");
        if (p.rfind("/home/", 0) == 0) addOrigin("os", "Linux");
        for (const char* mark : {"\\Users\\", "\\Documents and Settings\\", "/Users/", "/home/"}) {
            size_t k = p.find(mark);
            if (k == std::string::npos) continue;
            size_t a = k + strlen(mark), e = p.find_first_of("\\/", a);
            std::string user = p.substr(a, e == std::string::npos ? std::string::npos : e - a);
            if (!user.empty() && user != "Public" && user != "Default") addOrigin("user", user);
        }
        if (p.rfind("\\\\", 0) == 0) {
            size_t e = p.find('\\', 2);
            addOrigin("machine", p.substr(2, e == std::string::npos ? std::string::npos : e - 2));
        }
    }
    void origin(const pugi::xml_document& body) {
        // application and operating system
        auto prop = [&](const char* k) { auto it = res.sourceProps.find(k); return it == res.sourceProps.end() ? std::string() : it->second; };
        std::string app = prop("application");
        if (!app.empty()) {
            std::string v = app;
            if (!prop("appVersion").empty()) v += " " + prop("appVersion");
            addOrigin("app", v);
            if (app.find("Macintosh") != std::string::npos || app.find("MacOS") != std::string::npos) addOrigin("os", "macOS");
            else if (app.find("Linux") != std::string::npos) addOrigin("os", "Linux");
            else if (app.find("Windows") != std::string::npos || app.find("Microsoft Office Word") != std::string::npos) addOrigin("os", "Windows");
        }
        // languages of the text and of the editor
        countLang(body.document_element());
        for (auto& [id, r] : docRels_) {
            if (r.type == "styles") {
                pugi::xml_document x;
                if (loadXml(zip, r.target, x)) countLang(x.document_element());
            } else if (r.type == "settings") {
                pugi::xml_document x;
                if (!loadXml(zip, r.target, x)) continue;
                pugi::xml_node root = x.document_element();
                addOrigin("ui_lang", attrS(child(root, "themeFontLang"), "val"));
                std::string dec = attrS(child(root, "decimalSymbol"), "val"), list = attrS(child(root, "listSeparator"), "val");
                if (!dec.empty()) addOrigin("decimal", dec + (list.empty() ? "" : "  " + list));
                for (auto& [rid, rr] : readRels(zip, r.target)) if (rr.type == "attachedTemplate") pathClues(rr.target);
            } else if (r.type == "fontTable") {
                pugi::xml_document x;
                if (!loadXml(zip, r.target, x)) continue;
                std::string list;
                int n = 0;
                for (pugi::xml_node f = x.document_element().first_child(); f && n < 10; f = f.next_sibling()) {
                    if (!is(f, "font")) continue;
                    if (!list.empty()) list += ", ";
                    list += attrS(f, "name");
                    ++n;
                }
                addOrigin("fonts", list);
            }
            if (r.external) pathClues(r.target);
        }
        std::vector<std::pair<int, std::string>> top;
        for (auto& [k, v] : langs) top.push_back({-v, k});
        std::sort(top.begin(), top.end());
        std::string lv;
        for (size_t i = 0; i < top.size() && i < 4; ++i) { if (!lv.empty()) lv += ", "; lv += top[i].second; }
        addOrigin("lang", lv);
        // time zone written into the dates
        for (const char* k : {"created", "modified", "printed"}) {
            std::string v = prop(k);
            size_t t = v.find('T');
            if (t == std::string::npos) continue;
            size_t z = v.find_first_of("+-", t);
            if (z != std::string::npos) addOrigin("tz", "UTC" + v.substr(z));
        }
        // printer, photos with GPS and camera
        for (auto& name : zipNames(zip)) {
            std::string low = name;
            for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
            if (low.find("printersettings") != std::string::npos && low.size() > 4 && low.compare(low.size() - 4, 4, ".bin") == 0) {
                std::string b;
                if (zipRead(zip, name, b) && b.size() >= 64) {
                    std::string dev;
                    for (size_t i = 0; i + 1 < 64; i += 2) {
                        char16_t c = (char16_t)((unsigned char)b[i] | ((unsigned char)b[i + 1] << 8));
                        if (!c) break;
                        appendCodePointUtf8(dev, c);
                    }
                    addOrigin("printer", dev);
                }
            }
            if (low.rfind("word/media/", 0) == 0 && (low.find(".jpg") != std::string::npos || low.find(".jpeg") != std::string::npos)) {
                std::string img;
                ExifInfo ex;
                if (!zipRead(zip, name, img) || !readExif(img, ex)) continue;
                if (ex.gps) {
                    char buf[64];
                    snprintf(buf, sizeof(buf), "%.5f, %.5f", ex.lat, ex.lon);
                    addOrigin("gps", buf);
                }
                std::string cam = ex.make;
                if (!ex.model.empty()) cam += (cam.empty() ? "" : " ") + ex.model;
                addOrigin("camera", cam);
                addOrigin("photo_date", ex.date);
            }
        }
    }

    static void appendCodePointUtf8(std::string& s, char16_t c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 0x3F)); }
        else { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 0x3F)); s += (char)(0x80 | (c & 0x3F)); }
    }

    bool run() {
        auto pkg = readRels(zip, "");
        for (auto& [id, r] : pkg) if (r.type == "officeDocument") mainPart = r.target;
        if (mainPart.empty()) mainPart = "word/document.xml";
        pugi::xml_document x;
        if (!loadXml(zip, mainPart, x)) return false;
        docRels_ = readRels(zip, mainPart);
        rels = docRels_;
        loadTheme(docRels_);
        for (auto& [id, r] : docRels_) {
            if (r.type == "styles") loadStyles(r.target);
            else if (r.type == "numbering") loadNumbering(r.target);
        }
        Document& d = res.doc;
        d.blocks.clear();
        out = &d.blocks;
        pugi::xml_node body = child(x.document_element(), "body");
        {
            // page geometry for floating pictures; headers are read with their own section
            SectionProps probe;
            pugi::xml_node s = child(body, "sectPr");
            if (pugi::xml_node pg = child(s, "pgSz")) { probe.pageW = attrI(pg, "w", probe.pageW); probe.pageH = attrI(pg, "h", probe.pageH); }
            if (pugi::xml_node pm = child(s, "pgMar")) { probe.marginL = attrI(pm, "left", probe.marginL); probe.marginT = attrI(pm, "top", probe.marginT); probe.marginR = attrI(pm, "right", probe.marginR); }
            curSect_ = probe;
        }
        bodyContent(body);
        // notes go to the end under a separator (ADR-0009)
        if (!notes.empty()) {
            Block sep;
            sep.kind = BlockKind::Separator;
            d.blocks.push_back(sep);
            bool cyr = false;
            for (auto& b : d.blocks) {
                for (char16_t ch : b.text) if (ch >= 0x400 && ch <= 0x4FF) { cyr = true; break; }
                if (cyr) break;
            }
            Block head;
            head.text = cyr ? u"Примечания" : u"Notes";
            head.runs.push_back({(int32_t)head.text.size(), CharFmt{}});
            head.runs.back().fmt.bold = 1;
            d.blocks.push_back(head);
            inNote = true;
            for (auto& [num, node] : notes) {
                std::vector<Block> tmp;
                out = &tmp;
                bodyContent(node);
                bool first = true;
                for (auto& b : tmp) {
                    if (!b.isText()) continue;
                    if (first) {
                        Text lead = textOf(std::to_string(num)) + u". ";
                        insertText(b, 0, lead, CharFmt{});
                        first = false;
                    }
                    b.list = ListRef{};
                    d.blocks.push_back(b);
                }
            }
            inNote = false;
            out = &d.blocks;
            res.report.add("footnotes", (int)notes.size());
        }
        // sections: a sectPr in a paragraph describes the section that ends there
        SectionProps last = sectProps(child(body, "sectPr"));
        if (sectEnds.empty()) {
            d.firstSection = last;
        } else {
            d.firstSection = sectEnds[0].sp;
            for (size_t i = sectEnds.size(); i-- > 0;) {
                Block sb;
                sb.kind = BlockKind::SectionBreak;
                sb.sect = i + 1 < sectEnds.size() ? sectEnds[i + 1].sp : last;
                size_t at = std::min(sectEnds[i].index, d.blocks.size());
                d.blocks.insert(d.blocks.begin() + (ptrdiff_t)at, sb);
            }
            // a trailing break with nothing after it is noise
            while (!d.blocks.empty() && d.blocks.back().kind == BlockKind::SectionBreak) {
                SectionProps sp = d.blocks.back().sect;
                d.blocks.pop_back();
                (void)sp;
            }
        }
        properties();
        origin(x);
        (void)tables;   // tables come through as tables now; nothing to report
        if (images) res.report.add("images", images);
        if (textboxes) res.report.add("textboxes", textboxes);
        if (fields) res.report.add("fields", fields);
        if (shapes) res.report.add("shapes", shapes);
        if (revisions) res.report.add("revisions", revisions);
        if (!listIds.empty()) {
            // nothing to report: real lists are kept as lists
        }
        for (auto& b : d.blocks) normalizeRuns(b);
        d.ensureNotEmpty();
        uint64_t id = 1;
        std::map<uint64_t, uint64_t> remap;
        for (auto& b : d.blocks) {
            if (b.id) remap[b.id] = id;
            b.id = id++;
            b.version = ++d.verSeq;
        }
        for (auto& pf : pendingFloats_) {
            Float f = pf.f;
            auto it = remap.find(pf.tempAnchor);
            f.anchor = it != remap.end() ? it->second : (d.blocks.empty() ? 0 : d.blocks.front().id);
            d.floats.push_back(f);
        }
        for (auto& f : d.floats) f.id = id++;
        uint64_t maxMedia = 0;
        for (auto& [mid, m] : d.media) maxMedia = std::max(maxMedia, mid);
        // media ids came from the document's own counter during reading; keep them below nextId
        if (maxMedia >= id) id = maxMedia + 1;
        d.nextId = id;
        d.profile = ProfileMode::Classic;
        return true;
    }
};

// ---------------------------------------------------------------- writer

std::string hex6(uint32_t c) {
    char b[8];
    snprintf(b, sizeof(b), "%06X", c & 0xFFFFFF);
    return b;
}

bool xmlChar(char16_t c) { return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c != 0xFFFE && c != 0xFFFF); }

const char* kXmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n";
const char* kNsW = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const char* kNsR = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const char* kNsDraw = " xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\""
                      " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
                      " xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"";
const char* kRelBase = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";

struct Writer {
    const Document& d;
    const ExportStyle& st;
    Profile pr;
    std::string body;
    struct DocRel { std::string id, type, target; bool external = false; };
    std::vector<DocRel> rels;
    std::map<std::string, std::string> linkRids;
    struct ListDef { uint32_t id; ListKind kinds[9]; int32_t starts[9]; bool seen[9]; int numId; };
    std::vector<ListDef> lists;
    struct HdrFtr { std::string part, xml, rid; bool header; std::set<uint64_t> media; };
    std::vector<HdrFtr> hf;
    // pictures (ADR-0012): one part per picture, one relationship per part that uses it
    std::map<uint64_t, std::string> mediaPart;   // media id -> "media/image1.png"
    std::map<uint64_t, std::string> mediaRid;    // media id -> rId in document.xml.rels
    std::set<uint64_t>* hfMedia = nullptr;       // set while a header or footer is being written
    int docPrId = 1;
    std::set<std::tuple<std::string, bool, bool>> fontsUsed;
    std::set<std::string> families;
    int nextRid = 1;

    Writer(const Document& doc, const ExportStyle& s) : d(doc), st(s), pr(exportProfile(doc, s)) {}

    uint32_t outColor(uint32_t c) const { return st.themeColors ? c : printColor(pr, c); }
    std::string addRel(const std::string& type, const std::string& target, bool external = false) {
        std::string id = "rId" + std::to_string(nextRid++);
        rels.push_back({id, type, target, external});
        return id;
    }
    std::string linkRid(const std::string& url) {
        auto it = linkRids.find(url);
        if (it != linkRids.end()) return it->second;
        std::string id = addRel("hyperlink", url, true);
        linkRids[url] = id;
        return id;
    }
    std::string partOf(uint64_t media) {
        auto it = mediaPart.find(media);
        if (it != mediaPart.end()) return it->second;
        auto m = d.media.find(media);
        std::string ext = m != d.media.end() && m->second.mime == "image/jpeg" ? "jpeg" : "png";
        std::string part = "media/image" + std::to_string(mediaPart.size() + 1) + "." + ext;
        mediaPart[media] = part;
        return part;
    }
    std::string imageRid(uint64_t media) {
        partOf(media);
        if (hfMedia) { hfMedia->insert(media); return "rIdImg" + std::to_string(media); }
        auto it = mediaRid.find(media);
        if (it != mediaRid.end()) return it->second;
        std::string id = addRel("image", partOf(media));
        mediaRid[media] = id;
        return id;
    }
    static std::string emu(int32_t twips) { return std::to_string((int64_t)twips * 635); }
    std::string graphicXml(uint64_t media, int32_t w, int32_t h, int id) {
        std::string rid = imageRid(media);
        return "<a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
               "<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:nvPicPr><pic:cNvPr id=\"" + std::to_string(id) +
               "\" name=\"Picture " + std::to_string(id) + "\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"" + rid +
               "\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"" + emu(w) + "\" cy=\"" + emu(h) +
               "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic>";
    }
    std::string inlineDrawing(uint64_t media, int32_t w, int32_t h) {
        int id = docPrId++;
        return "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"" + emu(w) + "\" cy=\"" + emu(h) +
               "\"/><wp:docPr id=\"" + std::to_string(id) + "\" name=\"Picture " + std::to_string(id) +
               "\"/><wp:cNvGraphicFramePr><a:graphicFrameLocks xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>" +
               graphicXml(media, w, h, id) + "</wp:inline></w:drawing>";
    }
    // a float anchored in a paragraph; yPage: vertical position from the page instead of the paragraph
    std::string anchorDrawing(const Float& f, bool yPage) {
        const SectionProps& s = d.firstSection;
        int32_t x = f.fromRight ? s.width() - f.x - f.w : f.x;
        int32_t y = f.rule == FloatRule::Here ? f.y : (f.fromBottom ? s.height() - f.y - f.h : f.y);
        int id = docPrId++;
        return "<w:r><w:drawing><wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\" relativeHeight=\"" + std::to_string(251658240 + id) +
               "\" behindDoc=\"" + (f.behind ? "1" : "0") + "\" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>"
               "<wp:positionH relativeFrom=\"page\"><wp:posOffset>" + emu(x) + "</wp:posOffset></wp:positionH><wp:positionV relativeFrom=\"" +
               (yPage ? "page" : "paragraph") + "\"><wp:posOffset>" + emu(y) + "</wp:posOffset></wp:positionV><wp:extent cx=\"" + emu(f.w) + "\" cy=\"" + emu(f.h) +
               "\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/><wp:wrapNone/><wp:docPr id=\"" + std::to_string(id) + "\" name=\"" +
               (f.kind == 1 ? "Facsimile " : "Picture ") + std::to_string(id) + "\"/><wp:cNvGraphicFramePr/>" + graphicXml(f.media, f.w, f.h, id) +
               "</wp:anchor></w:drawing></w:r>";
    }
    // floats that belong to block i: "only here" ones and those placed by page number
    std::string floatsFor(const Block& b, long i) {
        std::string o;
        for (auto& f : d.floats) {
            if (!d.media.count(f.media)) continue;
            if (f.rule == FloatRule::Here && f.anchor == b.id) { o += anchorDrawing(f, f.yFromPage); continue; }
            if (f.rule == FloatRule::Here || f.rule == FloatRule::All || f.rule == FloatRule::AllButFirst) continue;
            bool here = false;
            if (!st.placements.empty()) {
                for (auto& pl : st.placements) if (pl.floatId == f.id && (long)pl.anchorBlock == i) here = true;
            } else if (i == firstTextBlock() && (f.rule == FloatRule::First || (f.rule == FloatRule::Page && f.page == 1))) {
                here = true;
            }
            if (here) o += anchorDrawing(f, true);
        }
        return o;
    }
    long firstTextBlock() const {
        for (size_t k = 0; k < d.blocks.size(); ++k) if (d.blocks[k].isText()) return (long)k;
        return -1;
    }
    bool hasAllPageFloats() const {
        for (auto& f : d.floats) if ((f.rule == FloatRule::All || f.rule == FloatRule::AllButFirst) && d.media.count(f.media)) return true;
        return false;
    }
    bool hasAllButFirst() const {
        for (auto& f : d.floats) if (f.rule == FloatRule::AllButFirst && d.media.count(f.media)) return true;
        return false;
    }

    void useFont(const std::string& f, bool b, bool i) {
        families.insert(f);
        fontsUsed.insert({f, b, i});
    }

    std::string runProps(StyleId sid, const CharFmt& f, bool link) {
        std::string s;
        ResolvedChar rc = resolveChar(pr, sid, f);
        useFont(rc.font, rc.bold, rc.italic);
        if (link) s += "<w:rStyle w:val=\"Hyperlink\"/>";
        if (!f.font.empty()) {
            std::string fe = xmlEscape(f.font);
            s += "<w:rFonts w:ascii=\"" + fe + "\" w:hAnsi=\"" + fe + "\" w:eastAsia=\"" + fe + "\" w:cs=\"" + fe + "\"/>";
        }
        if (f.bold >= 0) s += f.bold ? "<w:b/><w:bCs/>" : "<w:b w:val=\"0\"/><w:bCs w:val=\"0\"/>";
        if (f.italic >= 0) s += f.italic ? "<w:i/><w:iCs/>" : "<w:i w:val=\"0\"/><w:iCs w:val=\"0\"/>";
        if (f.strike == 1) s += "<w:strike/>";
        if (f.color >= 0) s += "<w:color w:val=\"" + hex6(outColor((uint32_t)f.color)) + "\"/>";
        if (f.size > 0) {
            std::string hp = std::to_string(std::max(2, (f.size + 5) / 10));
            s += "<w:sz w:val=\"" + hp + "\"/><w:szCs w:val=\"" + hp + "\"/>";
        }
        if (f.underline >= 0) s += f.underline ? "<w:u w:val=\"single\"/>" : "<w:u w:val=\"none\"/>";
        if (f.highlight >= 0) s += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + hex6((uint32_t)f.highlight) + "\"/>";
        if (f.vert == 1) s += "<w:vertAlign w:val=\"superscript\"/>";
        else if (f.vert == 2) s += "<w:vertAlign w:val=\"subscript\"/>";
        return s.empty() ? s : "<w:rPr>" + s + "</w:rPr>";
    }

    static std::string runText(const Text& t) {
        std::string s, cur;
        auto flush = [&] {
            if (cur.empty()) return;
            s += "<w:t xml:space=\"preserve\">" + xmlEscape(cur) + "</w:t>";
            cur.clear();
        };
        for (size_t i = 0; i < t.size(); ++i) {
            char16_t c = t[i];
            if (c == u'\t') { flush(); s += "<w:tab/>"; }
            else if (c == kLineBreak || c == u'\n' || c == u'\r') { flush(); s += "<w:br/>"; }
            else if (c == 0x2011) { flush(); s += "<w:noBreakHyphen/>"; }
            else if (c == 0x00AD) { flush(); s += "<w:softHyphen/>"; }
            else if (c == kObject || !xmlChar(c)) continue;
            else if (isHighSurrogate(c) && i + 1 < t.size() && isLowSurrogate(t[i + 1])) { cur += utf8Of(t.substr(i, 2)); ++i; }
            else if (isHighSurrogate(c) || isLowSurrogate(c)) continue;
            else cur += utf8Of(std::u16string_view(&t[i], 1));
        }
        flush();
        return s;
    }

    int listNum(const ListRef& l) {
        for (auto& x : lists) {
            if (x.id != l.id) continue;
            if (!x.seen[l.level]) { x.seen[l.level] = true; x.kinds[l.level] = l.kind; x.starts[l.level] = l.start; }
            return x.numId;
        }
        ListDef nd{};
        nd.id = l.id;
        for (int i = 0; i < 9; ++i) {
            nd.kinds[i] = l.kind == ListKind::Bullet ? ListKind::Bullet : ListKind::Decimal;
            nd.starts[i] = 1;
            nd.seen[i] = false;
        }
        nd.kinds[l.level] = l.kind;
        nd.starts[l.level] = l.start;
        nd.seen[l.level] = true;
        nd.numId = (int)lists.size() + 1;
        lists.push_back(nd);
        return nd.numId;
    }

    // the attributes of one border line: w:val, w:sz in eighths of a point, w:color
    std::string bdrAttrs(const BorderLine& l, int64_t color, int space) const {
        if (!l.on()) return "w:val=\"nil\"";
        static const char* kinds[] = {"single", "double", "dashed", "dotted"};
        return std::string("w:val=\"") + kinds[l.kind & 3] + "\" w:sz=\"" + std::to_string(l.w) + "\" w:space=\"" + std::to_string(space) +
               "\" w:color=\"" + (color >= 0 ? hex6((uint32_t)color) : hex6(outColor(pr.text))) + "\"";
    }

    void paragraph(const Block& b, const std::string& extraPPr = std::string()) {
        std::string pp;
        const ParaFmt& f = b.pf;
        const StyleDef& sd = pr.styles[(int)b.style];
        static const char* ids[] = {"Normal", "Title", "Heading1", "Heading2", "Heading3", "Heading4", "Heading5", "Heading6", "Quote", "Code"};
        if (b.style != StyleId::Normal) pp += std::string("<w:pStyle w:val=\"") + ids[(int)b.style] + "\"/>";
        if (f.keepNext >= 0) pp += f.keepNext ? "<w:keepNext/>" : "<w:keepNext w:val=\"0\"/>";
        if (f.keepLines == 1) pp += "<w:keepLines/>";
        if (f.pageBreakBefore == 1) pp += "<w:pageBreakBefore/>";
        bool list = b.list.kind != ListKind::None;
        if (list) pp += "<w:numPr><w:ilvl w:val=\"" + std::to_string(b.list.level) + "\"/><w:numId w:val=\"" + std::to_string(listNum(b.list)) + "\"/></w:numPr>";
        if (f.ruleTop.on() || f.ruleBottom.on()) {
            pp += "<w:pBdr>";
            if (f.ruleTop.on()) pp += "<w:top " + bdrAttrs(f.ruleTop, f.ruleColor, 1) + "/>";
            if (f.ruleBottom.on()) pp += "<w:bottom " + bdrAttrs(f.ruleBottom, f.ruleColor, 1) + "/>";
            pp += "</w:pBdr>";
        }
        if (!f.tabs.empty()) {
            int32_t base = resolvePara(pr, b).indentL;
            pp += "<w:tabs>";
            for (auto& t : f.tabs) {
                static const char* k[] = {"left", "center", "right", "decimal"};
                pp += std::string("<w:tab w:val=\"") + k[std::clamp<int>(t.kind, 0, 3)] + "\" w:pos=\"" + std::to_string(base + t.pos) + "\"/>";
            }
            pp += "</w:tabs>";
        }
        std::string sp;
        if (f.spaceBefore != kUnset) sp += " w:before=\"" + std::to_string(f.spaceBefore) + "\"";
        if (f.spaceAfter != kUnset) sp += " w:after=\"" + std::to_string(f.spaceAfter) + "\"";
        else if (list && sd.spaceAfter > 60) sp += " w:after=\"60\"";
        if (f.lineSpacing != kUnset) sp += " w:line=\"" + std::to_string(f.lineSpacing * 240 / 100) + "\" w:lineRule=\"auto\"";
        if (!sp.empty()) pp += "<w:spacing" + sp + "/>";
        std::string in;
        if (f.indentL != kUnset) in += " w:left=\"" + std::to_string(f.indentL) + "\"";
        if (f.indentR != kUnset) in += " w:right=\"" + std::to_string(f.indentR) + "\"";
        if (f.firstLine != kUnset) in += f.firstLine < 0 ? " w:hanging=\"" + std::to_string(-f.firstLine) + "\"" : " w:firstLine=\"" + std::to_string(f.firstLine) + "\"";
        if (!in.empty()) pp += "<w:ind" + in + "/>";
        if (f.align != Align::Unset) {
            static const char* al[] = {"left", "center", "right", "both"};
            pp += std::string("<w:jc w:val=\"") + al[(int)f.align] + "\"/>";
        }
        pp += extraPPr;
        body += "<w:p>";
        if (!pp.empty()) body += "<w:pPr>" + pp + "</w:pPr>";
        long index = (&b >= d.blocks.data() && &b < d.blocks.data() + d.blocks.size()) ? (long)(&b - d.blocks.data()) : -1;
        body += floatsFor(b, index);
        if (b.runs.empty() || b.text.empty()) {
            ResolvedChar rc = resolveChar(pr, b.style, b.runs.empty() ? CharFmt{} : b.runs.front().fmt);
            useFont(rc.font, rc.bold, rc.italic);
        }
        int pos = 0;
        std::string openLink;
        for (auto& r : b.runs) {
            Text t = b.text.substr((size_t)pos, (size_t)r.len);
            pos += r.len;
            if (r.fmt.link != openLink) {
                if (!openLink.empty()) body += "</w:hyperlink>";
                openLink = r.fmt.link;
                if (!openLink.empty()) body += "<w:hyperlink r:id=\"" + linkRid(openLink) + "\" w:history=\"1\">";
            }
            if (r.fmt.img && d.media.count(r.fmt.img)) {
                std::string rp = runProps(b.style, r.fmt, !r.fmt.link.empty());
                for (char16_t ch : t)
                    if (ch == kObject) body += "<w:r>" + rp + inlineDrawing(r.fmt.img, r.fmt.imgW, r.fmt.imgH) + "</w:r>";
                continue;
            }
            std::string rt = runText(t);
            if (rt.empty()) continue;
            body += "<w:r>" + runProps(b.style, r.fmt, !r.fmt.link.empty()) + rt + "</w:r>";
        }
        if (!openLink.empty()) body += "</w:hyperlink>";
        body += "</w:p>";
    }

    void separator(const Block& b) {
        const char* val = b.sepKind == 2 ? "double" : "single";
        int sz = b.sepKind == 1 ? 18 : 6;
        body += std::string("<w:p><w:pPr><w:pBdr><w:bottom w:val=\"") + val + "\" w:sz=\"" + std::to_string(sz) +
                "\" w:space=\"1\" w:color=\"" + hex6(outColor(pr.separator)) +
                "\"/></w:pBdr><w:spacing w:before=\"120\" w:after=\"240\" w:line=\"240\" w:lineRule=\"auto\"/><w:rPr><w:sz w:val=\"8\"/><w:szCs w:val=\"8\"/></w:rPr></w:pPr></w:p>";
    }

    std::set<uint64_t> lastHfMedia_;
    // floats: 0 none, 1 "every page" ones, 2 also "every page except the first"
    // The runs of a header or footer: its lines, with "{PAGE}" and "{PAGES}" written as real fields.
    static std::string hfRuns(const Text& text, const std::string& rpr) {
        if (!hasPageField(text)) return "<w:r>" + rpr + runText(text) + "</w:r>";
        std::string x;
        size_t i = 0;
        while (i <= text.size()) {
            size_t e = text.find(u'\n', i);
            if (e == Text::npos) e = text.size();
            if (i > 0) x += "<w:r>" + rpr + "<w:br/></w:r>";
            for (auto& p : splitPageFields(text.substr(i, e - i))) {
                if (p.field == 0) x += "<w:r>" + rpr + runText(p.text) + "</w:r>";
                else x += std::string("<w:fldSimple w:instr=\"") + (p.field == 1 ? " PAGE " : " NUMPAGES ") + "\"><w:r>" + rpr + "<w:t>1</w:t></w:r></w:fldSimple>";
            }
            i = e + 1;
        }
        return x;
    }
    std::string hfPart(bool header, const Text& text, int8_t pageNumbers, int64_t color = -1, int floats = 0, int8_t align = 1) {
        std::string x = std::string(kXmlHead) + (header ? "<w:hdr" : "<w:ftr") + " xmlns:w=\"" + kNsW + "\" xmlns:r=\"" + kNsR + "\"" + kNsDraw + ">";
        lastHfMedia_.clear();
        if (floats) {
            // "on every page": anchored in the header, positioned from the page (ADR-0012)
            std::string fl;
            hfMedia = &lastHfMedia_;
            for (auto& f : d.floats)
                if ((f.rule == FloatRule::All || (floats == 2 && f.rule == FloatRule::AllButFirst)) && d.media.count(f.media)) fl += anchorDrawing(f, true);
            hfMedia = nullptr;
            if (!fl.empty()) x += "<w:p><w:pPr><w:spacing w:after=\"0\"/></w:pPr>" + fl + "</w:p>";
        }
        char col[40] = "";
        if (color >= 0) snprintf(col, sizeof(col), "<w:color w:val=\"%06X\"/>", (unsigned)(color & 0xFFFFFF));
        std::string rpr = std::string("<w:rPr>") + col + "<w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/></w:rPr>";
        bool pageHere = header ? pageNumbers == 3 : (pageNumbers == 1 || pageNumbers == 2);
        if (!text.empty())
            x += std::string("<w:p><w:pPr><w:spacing w:after=\"0\"/><w:jc w:val=\"") + (align == 0 ? "left" : align == 2 ? "right" : "center") + "\"/></w:pPr>" +
                 hfRuns(text, rpr) + "</w:p>";
        if (pageHere) {
            const char* jc = pageNumbers == 1 ? "center" : "right";
            x += std::string("<w:p><w:pPr><w:spacing w:after=\"0\"/><w:jc w:val=\"") + jc + "\"/></w:pPr><w:fldSimple w:instr=\" PAGE \"><w:r>" + rpr + "<w:t>1</w:t></w:r></w:fldSimple></w:p>";
        }
        if (text.empty() && !pageHere) x += "<w:p><w:pPr><w:spacing w:after=\"0\"/></w:pPr></w:p>";
        x += header ? "</w:hdr>" : "</w:ftr>";
        return x;
    }
    std::string hfRef(bool header, const std::string& xml) {
        for (auto& h : hf) if (h.header == header && h.xml == xml) return h.rid;
        int n = 1;
        for (auto& h : hf) if (h.header == header) ++n;
        std::string part = std::string(header ? "header" : "footer") + std::to_string(n) + ".xml";
        std::string rid = addRel(header ? "header" : "footer", part);
        hf.push_back({part, xml, rid, header, lastHfMedia_});
        return rid;
    }

    std::string sectPr(const SectionProps& s) {
        std::string x = "<w:sectPr>";
        bool flo = hasAllPageFloats(), abf = hasAllButFirst();
        bool hdr = !s.header.empty() || s.pageNumbers == 3 || flo;
        bool ftr = !s.footer.empty() || s.pageNumbers == 1 || s.pageNumbers == 2;
        bool title = s.firstDifferent || abf;
        if (hdr) x += "<w:headerReference w:type=\"default\" r:id=\"" + hfRef(true, hfPart(true, s.header, s.pageNumbers, s.hfColor, 2, s.headerAlign)) + "\"/>";
        if (ftr) x += "<w:footerReference w:type=\"default\" r:id=\"" + hfRef(false, hfPart(false, s.footer, s.pageNumbers, s.hfColor, 0, s.footerAlign)) + "\"/>";
        // first page: no header text when it differs, no "except the first" pictures either way
        if (title && hdr)
            x += "<w:headerReference w:type=\"first\" r:id=\"" +
                 hfRef(true, s.firstDifferent ? hfPart(true, {}, 0, -1, 1) : hfPart(true, s.header, s.pageNumbers, s.hfColor, 1, s.headerAlign)) + "\"/>";
        if (title && ftr)
            x += "<w:footerReference w:type=\"first\" r:id=\"" +
                 hfRef(false, s.firstDifferent ? hfPart(false, {}, 0) : hfPart(false, s.footer, s.pageNumbers, s.hfColor, 0, s.footerAlign)) + "\"/>";
        x += "<w:pgSz w:w=\"" + std::to_string(s.width()) + "\" w:h=\"" + std::to_string(s.height()) + "\"" +
             (s.landscape ? " w:orient=\"landscape\"" : "") + "/>";
        x += "<w:pgMar w:top=\"" + std::to_string(s.marginT) + "\" w:right=\"" + std::to_string(s.marginR) + "\" w:bottom=\"" +
             std::to_string(s.marginB) + "\" w:left=\"" + std::to_string(s.marginL) + "\" w:header=\"" + std::to_string(s.headerDist) +
             "\" w:footer=\"" + std::to_string(s.footerDist) + "\" w:gutter=\"0\"/>";
        x += "<w:cols w:space=\"708\"/>";
        if (title) x += "<w:titlePg/>";
        x += "<w:docGrid w:linePitch=\"360\"/></w:sectPr>";
        return x;
    }

    void table(size_t start, const SectionProps& sp, size_t& endOut) {
        int32_t contentW = std::max(1000, sp.width() - sp.marginL - sp.marginR);
        TableOut t = collectTable(d, start, contentW);
        endOut = t.end;
        std::string bc = hex6(outColor(pr.text));
        std::string border = "w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"" + bc + "\"";
        body += "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/><w:tblBorders><w:top " + border + "/><w:left " + border + "/><w:bottom " + border +
                "/><w:right " + border + "/><w:insideH " + border + "/><w:insideV " + border +
                "/></w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"108\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar><w:tblLook w:val=\"04A0\"/></w:tblPr><w:tblGrid>";
        for (auto w : t.grid) body += "<w:gridCol w:w=\"" + std::to_string(w) + "\"/>";
        body += "</w:tblGrid>";
        for (auto& row : t.rows) {
            body += "<w:tr>";
            if (row.header) body += "<w:trPr><w:tblHeader/></w:trPr>";
            for (auto& c : row.cells) {
                int32_t w = 0;
                for (int k = 0; k < c.span && c.col + k < t.cols; ++k) w += t.grid[(size_t)(c.col + k)];
                body += "<w:tc><w:tcPr><w:tcW w:w=\"" + std::to_string(w) + "\" w:type=\"dxa\"/>";
                if (c.span > 1) body += "<w:gridSpan w:val=\"" + std::to_string(c.span) + "\"/>";
                if (c.vmerge == 1) body += "<w:vMerge w:val=\"restart\"/>";
                else if (c.vmerge == 2) body += "<w:vMerge/>";
                if (!c.ref.plainBorders())
                    body += "<w:tcBorders><w:top " + bdrAttrs(c.ref.bT, c.ref.lineColor(c.ref.bT), 0) + "/><w:left " + bdrAttrs(c.ref.bL, c.ref.lineColor(c.ref.bL), 0) + "/><w:bottom " +
                            bdrAttrs(c.ref.bB, c.ref.lineColor(c.ref.bB), 0) + "/><w:right " + bdrAttrs(c.ref.bR, c.ref.lineColor(c.ref.bR), 0) + "/></w:tcBorders>";
                if (c.shade >= 0) body += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + hex6((uint32_t)c.shade) + "\"/>";
                body += "</w:tcPr>";
                for (size_t k : c.blocks) paragraph(d.blocks[k]);
                if (c.blocks.empty()) body += "<w:p/>";
                body += "</w:tc>";
            }
            body += "</w:tr>";
        }
        body += "</w:tbl>";
        // Word needs a paragraph between a table and the end of the body or the next table
        if (t.end >= d.blocks.size() || d.blocks[t.end].cell.in()) body += "<w:p/>";
    }

    void document() {
        SectionProps cur = d.firstSection;
        for (size_t i = 0; i < d.blocks.size(); ++i) {
            const Block& b = d.blocks[i];
            if (b.cell.in() && b.isText()) {
                size_t end = i + 1;
                table(i, cur, end);
                i = end - 1;
                continue;
            }
            switch (b.kind) {
                case BlockKind::Paragraph: paragraph(b); break;
                case BlockKind::Separator: separator(b); break;
                case BlockKind::PageBreak: body += "<w:p><w:r><w:br w:type=\"page\"/></w:r></w:p>"; break;
                case BlockKind::SectionBreak:
                    // the section that ends here is described by a small carrier paragraph
                    body += "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/><w:rPr><w:sz w:val=\"2\"/><w:szCs w:val=\"2\"/></w:rPr>" +
                            sectPr(cur) + "</w:pPr></w:p>";
                    cur = b.sect;
                    break;
            }
        }
        body += sectPr(cur);
    }

    std::string styleRPr(const StyleDef& s, bool heading) {
        std::string r;
        std::string fe = xmlEscape(s.font);
        r += "<w:rFonts w:ascii=\"" + fe + "\" w:hAnsi=\"" + fe + "\" w:eastAsia=\"" + fe + "\" w:cs=\"" + fe + "\"/>";
        if (s.bold) r += "<w:b/><w:bCs/>";
        if (s.italic) r += "<w:i/><w:iCs/>";
        uint32_t c = s.color >= 0 ? (uint32_t)s.color : (heading ? pr.heading : pr.text);
        if (s.color < 0 && !heading) c = pr.text;
        r += "<w:color w:val=\"" + hex6(outColor(c)) + "\"/>";
        std::string hp = std::to_string(s.size / 10);
        r += "<w:sz w:val=\"" + hp + "\"/><w:szCs w:val=\"" + hp + "\"/>";
        if (s.underline) r += "<w:u w:val=\"single\"/>";
        return "<w:rPr>" + r + "</w:rPr>";
    }
    std::string stylePPr(const StyleDef& s, int outline) {
        std::string p;
        if (s.keepNext) p += "<w:keepNext/><w:keepLines/>";
        if (s.shade >= 0) {
            uint32_t sh = (uint32_t)s.shade;
            if (!st.themeColors && pr.darkPaper()) sh = 0xF2F2F2;
            p += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + hex6(sh) + "\"/>";
        }
        p += "<w:spacing w:before=\"" + std::to_string(s.spaceBefore) + "\" w:after=\"" + std::to_string(s.spaceAfter) + "\" w:line=\"" +
             std::to_string(s.lineSpacing * 240 / 100) + "\" w:lineRule=\"auto\"/>";
        if (s.indentL || s.firstLine) {
            p += "<w:ind w:left=\"" + std::to_string(s.indentL) + "\"";
            if (s.firstLine > 0) p += " w:firstLine=\"" + std::to_string(s.firstLine) + "\"";
            else if (s.firstLine < 0) p += " w:hanging=\"" + std::to_string(-s.firstLine) + "\"";
            p += "/>";
        }
        static const char* al[] = {"left", "center", "right", "both"};
        p += std::string("<w:jc w:val=\"") + al[std::clamp((int)s.align, 0, 3)] + "\"/>";
        if (outline >= 0) p += "<w:outlineLvl w:val=\"" + std::to_string(outline) + "\"/>";
        return "<w:pPr>" + p + "</w:pPr>";
    }

    std::string lang() const {
        std::string l = d.meta.get("language");
        if (!l.empty()) return xmlEscape(l);
        int cyr = 0, cz = 0, lat = 0;
        for (auto& b : d.blocks) {
            for (char16_t c : b.text) {
                if (c >= 0x400 && c <= 0x4FF) ++cyr;
                else if (c == 0x159 || c == 0x158 || c == 0x16F || c == 0x16E || c == 0x11B || c == 0x11A || c == 0x165 || c == 0x10F) ++cz;
                else if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')) ++lat;
            }
        }
        if (cyr > lat / 2 && cyr > 0) return "ru-RU";
        if (cz > 0) return "cs-CZ";
        return "en-US";
    }

    std::string stylesXml() {
        std::string x = std::string(kXmlHead) + "<w:styles xmlns:w=\"" + kNsW + "\" xmlns:r=\"" + kNsR + "\">";
        const StyleDef& n = pr.styles[(int)StyleId::Normal];
        std::string fe = xmlEscape(n.font), hp = std::to_string(n.size / 10), lg = lang();
        x += "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"" + fe + "\" w:hAnsi=\"" + fe + "\" w:eastAsia=\"" + fe + "\" w:cs=\"" + fe +
             "\"/><w:sz w:val=\"" + hp + "\"/><w:szCs w:val=\"" + hp + "\"/><w:lang w:val=\"" + lg + "\"/></w:rPr></w:rPrDefault>"
             "<w:pPrDefault><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>";
        struct S { StyleId id; const char* sid; const char* name; int outline; int prio; };
        const S list[] = {{StyleId::Normal, "Normal", "Normal", -1, 0},     {StyleId::Title, "Title", "Title", -1, 10},
                          {StyleId::H1, "Heading1", "heading 1", 0, 9},     {StyleId::H2, "Heading2", "heading 2", 1, 9},
                          {StyleId::H3, "Heading3", "heading 3", 2, 9},     {StyleId::H4, "Heading4", "heading 4", 3, 9},
                          {StyleId::H5, "Heading5", "heading 5", 4, 9},     {StyleId::H6, "Heading6", "heading 6", 5, 9},
                          {StyleId::Quote, "Quote", "Quote", -1, 29},       {StyleId::Code, "Code", "Code", -1, 30}};
        for (auto& s : list) {
            const StyleDef& sd = pr.styles[(int)s.id];
            bool heading = s.id != StyleId::Normal && s.id != StyleId::Quote && s.id != StyleId::Code;
            x += "<w:style w:type=\"paragraph\"";
            if (s.id == StyleId::Normal) x += " w:default=\"1\"";
            if (s.id == StyleId::Code) x += " w:customStyle=\"1\"";
            x += std::string(" w:styleId=\"") + s.sid + "\"><w:name w:val=\"" + s.name + "\"/>";
            if (s.id != StyleId::Normal) x += "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/>";
            x += "<w:uiPriority w:val=\"" + std::to_string(s.prio) + "\"/><w:qFormat/>";
            x += stylePPr(sd, s.outline) + styleRPr(sd, heading) + "</w:style>";
        }
        x += "<w:style w:type=\"character\" w:default=\"1\" w:styleId=\"DefaultParagraphFont\"><w:name w:val=\"Default Paragraph Font\"/><w:uiPriority w:val=\"1\"/><w:semiHidden/><w:unhideWhenUsed/></w:style>";
        x += "<w:style w:type=\"character\" w:styleId=\"Hyperlink\"><w:name w:val=\"Hyperlink\"/><w:basedOn w:val=\"DefaultParagraphFont\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/><w:rPr><w:color w:val=\"" +
             hex6(outColor(pr.link)) + "\"/><w:u w:val=\"single\"/></w:rPr></w:style>";
        x += "<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/><w:uiPriority w:val=\"99\"/><w:semiHidden/><w:unhideWhenUsed/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar><w:top w:w=\"0\" w:type=\"dxa\"/><w:left w:w=\"108\" w:type=\"dxa\"/><w:bottom w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style>";
        x += "<w:style w:type=\"numbering\" w:default=\"1\" w:styleId=\"NoList\"><w:name w:val=\"No List\"/><w:uiPriority w:val=\"99\"/><w:semiHidden/><w:unhideWhenUsed/></w:style>";
        x += "</w:styles>";
        return x;
    }

    std::string numberingXml() {
        std::string x = std::string(kXmlHead) + "<w:numbering xmlns:w=\"" + kNsW + "\">";
        static const char16_t bullets[] = {0x2022, 0x25E6, 0x25AA};
        for (auto& l : lists) {
            x += "<w:abstractNum w:abstractNumId=\"" + std::to_string(l.numId) + "\"><w:multiLevelType w:val=\"hybridMultilevel\"/>";
            for (int lv = 0; lv < 9; ++lv) {
                ListKind k = l.kinds[lv];
                const char* fmtName = "decimal";
                std::string text = "%" + std::to_string(lv + 1) + ".";
                switch (k) {
                    case ListKind::Bullet: fmtName = "bullet"; text = utf8Of(Text(1, bullets[lv % 3])); break;
                    case ListKind::LowerLetter: fmtName = "lowerLetter"; text = "%" + std::to_string(lv + 1) + ")"; break;
                    case ListKind::UpperLetter: fmtName = "upperLetter"; break;
                    case ListKind::LowerRoman: fmtName = "lowerRoman"; break;
                    case ListKind::UpperRoman: fmtName = "upperRoman"; break;
                    default: break;
                }
                int32_t ind = pr.listIndent * (lv + 1);
                x += "<w:lvl w:ilvl=\"" + std::to_string(lv) + "\"><w:start w:val=\"" + std::to_string(std::max(0, l.starts[lv])) + "\"/><w:numFmt w:val=\"" + fmtName +
                     "\"/><w:lvlText w:val=\"" + xmlEscape(text) + "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"" + std::to_string(ind) +
                     "\" w:hanging=\"" + std::to_string(pr.listIndent) + "\"/></w:pPr></w:lvl>";
            }
            x += "</w:abstractNum>";
        }
        for (auto& l : lists) x += "<w:num w:numId=\"" + std::to_string(l.numId) + "\"><w:abstractNumId w:val=\"" + std::to_string(l.numId) + "\"/></w:num>";
        x += "</w:numbering>";
        return x;
    }

    std::string settingsXml(bool embedded) {
        std::string x = std::string(kXmlHead) + "<w:settings xmlns:w=\"" + kNsW + "\" xmlns:r=\"" + kNsR + "\"><w:zoom w:percent=\"100\"/>";
        if (st.themeColors && pr.darkPaper()) x += "<w:displayBackgroundShape/>";
        if (embedded) x += "<w:embedTrueTypeFonts/>";
        if (d.autoHyphen) x += "<w:autoHyphenation/>";
        x += "<w:defaultTabStop w:val=\"708\"/><w:characterSpacingControl w:val=\"doNotCompress\"/>"
             "<w:compat><w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat>"
             "</w:settings>";
        return x;
    }

    // ---- embedded fonts (ADR-0014): obfuscated per ECMA-376 Part 1, 17.8.1
    static std::string guidFor(const Bytes& data, const std::string& salt) {
        uint64_t h1 = 1469598103934665603ULL, h2 = 1099511628211ULL ^ 0x9E3779B97F4A7C15ULL;
        for (char c : salt) { h1 = (h1 ^ (uint8_t)c) * 1099511628211ULL; h2 = (h2 ^ (uint8_t)c) * 0x100000001B3ULL + 7; }
        for (size_t i = 0; i < data.size(); i += 61) { h1 = (h1 ^ data[i]) * 1099511628211ULL; h2 = (h2 ^ data[i]) * 0x100000001B3ULL + 7; }
        char b[48];
        snprintf(b, sizeof(b), "{%08X-%04X-%04X-%04X-%012llX}", (unsigned)(h1 >> 32), (unsigned)((h1 >> 16) & 0xFFFF), (unsigned)((h1 & 0x0FFF) | 0x4000),
                 (unsigned)((h2 >> 48) & 0x3FFF) | 0x8000, (unsigned long long)(h2 & 0xFFFFFFFFFFFFULL));
        return b;
    }
    static void obfuscate(std::string& font, const std::string& guid) {
        std::string hex;
        for (char c : guid) if (isxdigit((unsigned char)c)) hex += c;
        if (hex.size() != 32 || font.size() < 32) return;
        unsigned char key[16];
        for (int i = 0; i < 16; ++i) key[15 - i] = (unsigned char)strtoul(hex.substr((size_t)i * 2, 2).c_str(), nullptr, 16);
        for (int i = 0; i < 32; ++i) font[(size_t)i] = (char)((unsigned char)font[(size_t)i] ^ key[i % 16]);
    }

    Bytes build() {
        document();
        std::vector<ZipEntry> z;
        bool hasList = !lists.empty();
        // fonts
        std::string fontTable = std::string(kXmlHead) + "<w:fonts xmlns:w=\"" + kNsW + "\" xmlns:r=\"" + kNsR + "\">";
        std::string fontRels;
        int fontN = 0;
        std::vector<ZipEntry> fontFiles;
        for (auto& fam : families) {
            fontTable += "<w:font w:name=\"" + xmlEscape(fam) + "\">";
            if (st.embedFonts && st.fontData) {
                static const char* tags[] = {"embedRegular", "embedBold", "embedItalic", "embedBoldItalic"};
                for (int v = 0; v < 4; ++v) {
                    bool bold = v == 1 || v == 3, italic = v >= 2;
                    if (!fontsUsed.count({fam, bold, italic})) continue;
                    const Bytes* data = st.fontData(fam, bold, italic);
                    if (!data || data->size() < 32) continue;
                    std::string guid = guidFor(*data, fam + tags[v]);
                    std::string blob(data->begin(), data->end());
                    obfuscate(blob, guid);
                    ++fontN;
                    std::string rid = "rId" + std::to_string(fontN);
                    std::string file = "font" + std::to_string(fontN) + ".odttf";
                    fontRels += "<Relationship Id=\"" + rid + "\" Type=\"" + kRelBase + "font\" Target=\"fonts/" + file + "\"/>";
                    fontTable += std::string("<w:") + tags[v] + " r:id=\"" + rid + "\" w:fontKey=\"" + guid + "\"/>";
                    fontFiles.push_back({"word/fonts/" + file, std::move(blob)});
                }
            }
            fontTable += "</w:font>";
        }
        fontTable += "</w:fonts>";
        // metadata (ADR-0010): only filled fields; no parts at all when nothing is filled
        const Meta& m = d.meta;
        static const std::pair<const char*, const char*> coreMap[] = {
            {"title", "dc:title"}, {"subject", "dc:subject"}, {"author", "dc:creator"}, {"keywords", "cp:keywords"},
            {"description", "dc:description"}, {"category", "cp:category"}, {"status", "cp:contentStatus"}, {"language", "dc:language"},
            {"lastModifiedBy", "cp:lastModifiedBy"}, {"revision", "cp:revision"}, {"version", "cp:version"}, {"identifier", "dc:identifier"},
            {"printed", "cp:lastPrinted"}};
        std::string core;
        for (auto& [k, tag] : coreMap) {
            std::string v = m.get(k);
            if (!v.empty()) core += std::string("<") + tag + ">" + xmlEscape(v) + "</" + tag + ">";
        }
        if (!m.get("created").empty()) core += "<dcterms:created xsi:type=\"dcterms:W3CDTF\">" + xmlEscape(m.get("created")) + "</dcterms:created>";
        if (!m.get("modified").empty()) core += "<dcterms:modified xsi:type=\"dcterms:W3CDTF\">" + xmlEscape(m.get("modified")) + "</dcterms:modified>";
        static const std::pair<const char*, const char*> appMap[] = {
            {"template", "Template"}, {"manager", "Manager"}, {"company", "Company"}, {"application", "Application"}, {"appVersion", "AppVersion"}};
        std::string app;
        for (auto& [k, tag] : appMap) {
            std::string v = m.get(k);
            if (!v.empty()) app += std::string("<") + tag + ">" + xmlEscape(v) + "</" + tag + ">";
        }
        if (st.writeStats) {
            int words = 0, chars = 0, paras = 0;
            for (auto& b : d.blocks) {
                if (!b.isText() || b.text.empty()) continue;
                ++paras;
                bool in = false;
                for (char16_t c : b.text) {
                    bool sp = c == u' ' || c == u'\t' || c == kLineBreak || c == 0xA0;
                    if (!sp) ++chars;
                    if (!sp && !in) ++words;
                    in = !sp;
                }
            }
            app += "<Words>" + std::to_string(words) + "</Words><Characters>" + std::to_string(chars) + "</Characters><Paragraphs>" + std::to_string(paras) + "</Paragraphs>";
        }
        std::string custom;
        int pid = 2;
        for (auto& c : m.custom) {
            if (c.name.empty()) continue;
            std::string vt = c.type == "number" ? "vt:r8" : c.type == "bool" ? "vt:bool" : c.type == "date" ? "vt:filetime" : "vt:lpwstr";
            custom += "<property fmtid=\"{D5CDD505-2E9C-101B-9397-08002B2CF9AE}\" pid=\"" + std::to_string(pid++) + "\" name=\"" + xmlEscape(c.name) + "\"><" + vt + ">" +
                      xmlEscape(c.value) + "</" + vt + "></property>";
        }
        // relationships of the main part
        std::string docRelsXml = std::string(kXmlHead) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
        docRelsXml += std::string("<Relationship Id=\"rIdS1\" Type=\"") + kRelBase + "styles\" Target=\"styles.xml\"/>";
        docRelsXml += std::string("<Relationship Id=\"rIdS2\" Type=\"") + kRelBase + "settings\" Target=\"settings.xml\"/>";
        docRelsXml += std::string("<Relationship Id=\"rIdS3\" Type=\"") + kRelBase + "fontTable\" Target=\"fontTable.xml\"/>";
        if (hasList) docRelsXml += std::string("<Relationship Id=\"rIdS4\" Type=\"") + kRelBase + "numbering\" Target=\"numbering.xml\"/>";
        for (auto& r : rels)
            docRelsXml += "<Relationship Id=\"" + r.id + "\" Type=\"" + kRelBase + r.type + "\" Target=\"" + xmlEscape(r.target) + "\"" +
                          (r.external ? " TargetMode=\"External\"" : "") + "/>";
        docRelsXml += "</Relationships>";
        // content types
        std::string ct = std::string(kXmlHead) + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                         "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                         "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
        if (fontN) ct += "<Default Extension=\"odttf\" ContentType=\"application/vnd.openxmlformats-officedocument.obfuscatedFont\"/>";
        bool png = false, jpeg = false;
        for (auto& [mid, part] : mediaPart) (part.find(".jpeg") != std::string::npos ? jpeg : png) = true;
        if (png) ct += "<Default Extension=\"png\" ContentType=\"image/png\"/>";
        if (jpeg) ct += "<Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>";
        const char* wml = "application/vnd.openxmlformats-officedocument.wordprocessingml.";
        ct += std::string("<Override PartName=\"/word/document.xml\" ContentType=\"") + wml + "document.main+xml\"/>";
        ct += std::string("<Override PartName=\"/word/styles.xml\" ContentType=\"") + wml + "styles+xml\"/>";
        ct += std::string("<Override PartName=\"/word/settings.xml\" ContentType=\"") + wml + "settings+xml\"/>";
        ct += std::string("<Override PartName=\"/word/fontTable.xml\" ContentType=\"") + wml + "fontTable+xml\"/>";
        if (hasList) ct += std::string("<Override PartName=\"/word/numbering.xml\" ContentType=\"") + wml + "numbering+xml\"/>";
        for (auto& h : hf) ct += "<Override PartName=\"/word/" + h.part + "\" ContentType=\"" + wml + (h.header ? "header" : "footer") + "+xml\"/>";
        if (!core.empty()) ct += "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>";
        if (!app.empty()) ct += "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>";
        if (!custom.empty()) ct += "<Override PartName=\"/docProps/custom.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.custom-properties+xml\"/>";
        ct += "</Types>";
        std::string pkgRels = std::string(kXmlHead) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                              "<Relationship Id=\"rId1\" Type=\"" + kRelBase + "officeDocument\" Target=\"word/document.xml\"/>";
        if (!core.empty()) pkgRels += "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>";
        if (!app.empty()) pkgRels += std::string("<Relationship Id=\"rId3\" Type=\"") + kRelBase + "extended-properties\" Target=\"docProps/app.xml\"/>";
        if (!custom.empty()) pkgRels += std::string("<Relationship Id=\"rId4\" Type=\"") + kRelBase + "custom-properties\" Target=\"docProps/custom.xml\"/>";
        pkgRels += "</Relationships>";

        std::string docXml = std::string(kXmlHead) + "<w:document xmlns:w=\"" + kNsW + "\" xmlns:r=\"" + kNsR + "\"" + kNsDraw + ">";
        if (st.themeColors && pr.darkPaper()) docXml += "<w:background w:color=\"" + hex6(pr.paper) + "\"/>";
        docXml += "<w:body>" + body + "</w:body></w:document>";

        z.push_back({"[Content_Types].xml", ct});
        z.push_back({"_rels/.rels", pkgRels});
        z.push_back({"word/document.xml", docXml});
        z.push_back({"word/_rels/document.xml.rels", docRelsXml});
        z.push_back({"word/styles.xml", stylesXml()});
        z.push_back({"word/settings.xml", settingsXml(fontN > 0)});
        z.push_back({"word/fontTable.xml", fontTable});
        if (fontN) {
            z.push_back({"word/_rels/fontTable.xml.rels", std::string(kXmlHead) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">" + fontRels + "</Relationships>"});
            for (auto& f : fontFiles) z.push_back(std::move(f));
        }
        if (hasList) z.push_back({"word/numbering.xml", numberingXml()});
        for (auto& h : hf) {
            z.push_back({"word/" + h.part, h.xml});
            if (h.media.empty()) continue;
            std::string r = std::string(kXmlHead) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
            for (uint64_t mid : h.media)
                r += "<Relationship Id=\"rIdImg" + std::to_string(mid) + "\" Type=\"" + kRelBase + "image\" Target=\"" + mediaPart[mid] + "\"/>";
            z.push_back({"word/_rels/" + h.part + ".rels", r + "</Relationships>"});
        }
        for (auto& [mid, part] : mediaPart) {
            const Media& m = d.media.at(mid);
            z.push_back({"word/" + part, std::string(m.data.begin(), m.data.end()), true});
        }
        if (!core.empty())
            z.push_back({"docProps/core.xml", std::string(kXmlHead) +
                                                  "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
                                                  "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
                                                  "xmlns:dcmitype=\"http://purl.org/dc/dcmitype/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">" +
                                                  core + "</cp:coreProperties>"});
        if (!app.empty())
            z.push_back({"docProps/app.xml", std::string(kXmlHead) +
                                                 "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\" "
                                                 "xmlns:vt=\"http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes\">" +
                                                 app + "</Properties>"});
        if (!custom.empty())
            z.push_back({"docProps/custom.xml", std::string(kXmlHead) +
                                                    "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/custom-properties\" "
                                                    "xmlns:vt=\"http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes\">" +
                                                    custom + "</Properties>"});
        return zipWrite(z);
    }
};

}  // namespace

ImportResult importDocx(const Bytes& data) {
    ImportResult r;
    if (!zipHas(data, "[Content_Types].xml")) { r.error = "corrupt"; return r; }
    Reader rd(data, r);
    if (!rd.run()) { r.error = "corrupt"; r.doc = Document{}; return r; }
    r.ok = true;
    return r;
}

Bytes exportDocx(const Document& d, const ExportStyle& st) {
    Writer w(d, st);
    return w.build();
}

}  // namespace sc::fmt
