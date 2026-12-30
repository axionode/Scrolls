// ODT (OpenDocument text) import and export (ADR-0009, ADR-0010, ADR-0012, ADR-0013). Portable: miniz + pugixml.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include "doc/lists.h"
#include "formats/formats.h"
#include "formats/image.h"
#include "pugixml.hpp"

namespace sc::fmt {

using namespace doc;

namespace {

// ---------------------------------------------------------------- XML helpers (namespace prefixes ignored)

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
std::string attr(const pugi::xml_node& n, const char* l) {
    for (pugi::xml_attribute a = n.first_attribute(); a; a = a.next_attribute())
        if (strcmp(lname(a.name()), l) == 0) return a.value();
    return {};
}
bool loadXml(const Bytes& zip, const std::string& name, pugi::xml_document& x) {
    std::string s;
    if (!zipRead(zip, name, s)) return false;
    return (bool)x.load_buffer(s.data(), s.size(), pugi::parse_default | pugi::parse_ws_pcdata);
}

// "2.5cm", "0.5in", "12pt", "20mm", "1pc", "96px" -> twips
int32_t lenTw(const std::string& s) {
    if (s.empty()) return kUnset;
    double v = atof(s.c_str());
    if (s.find("cm") != std::string::npos) return (int32_t)std::lround(v / 2.54 * 1440);
    if (s.find("mm") != std::string::npos) return (int32_t)std::lround(v / 25.4 * 1440);
    if (s.find("in") != std::string::npos) return (int32_t)std::lround(v * 1440);
    if (s.find("pt") != std::string::npos) return (int32_t)std::lround(v * 20);
    if (s.find("pc") != std::string::npos) return (int32_t)std::lround(v * 240);
    if (s.find("px") != std::string::npos) return (int32_t)std::lround(v * 15);
    return (int32_t)std::lround(v * 1440 / 2.54);   // bare numbers: centimetres
}
std::string cm(int32_t tw) {
    char b[32];
    snprintf(b, sizeof(b), "%.3fcm", tw * 2.54 / 1440.0);
    return b;
}
int64_t colorOf(const std::string& s) {
    if (s.size() == 7 && s[0] == '#') return (int64_t)strtoul(s.c_str() + 1, nullptr, 16);
    return -1;
}
// A border in XSL-FO words, "0.5pt solid #000000" or "none", as a line (ADR-0028); the colour comes back apart.
BorderLine foLine(const std::string& v, int64_t& color) {
    color = -1;
    if (v.empty() || v.find("none") != std::string::npos || v.find("hidden") != std::string::npos) return {};
    int32_t tw = lenTw(v);
    if (tw == kUnset || tw <= 0) return {};
    uint8_t kind = v.find("double") != std::string::npos ? 1 : v.find("dash") != std::string::npos ? 2 : v.find("dot") != std::string::npos ? 3 : 0;
    double eighths = tw * 8 / 20.0;
    if (kind == 1) eighths /= 3;   // a double border names its whole width
    size_t h = v.find('#');
    if (h != std::string::npos) { int64_t c = colorOf(v.substr(h, 7)); if (c > 0) color = c; }
    return {(uint8_t)std::clamp((int)(eighths + 0.5), 2, 96), kind};
}
struct CellLines { BorderLine s[4]; int64_t color = -1; };   // top, left, bottom, right
std::string hexColor(uint32_t c) {
    char b[8];
    snprintf(b, sizeof(b), "#%06x", c & 0xFFFFFF);
    return b;
}

// ---------------------------------------------------------------- reader

struct OStyle {
    std::string parent, display, family, masterPage, listStyle, hrel, vrel;
    int outline = 0;
    // paragraph
    Align align = Align::Unset;
    int32_t ml = kUnset, mr = kUnset, ti = kUnset, mt = kUnset, mb = kUnset, line = kUnset;
    int8_t keepNext = -1, keepLines = -1, breakBefore = -1, breakAfter = -1;
    bool borderBottom = false;
    int borderWidth = 0;
    BorderLine ruleTop, ruleBottom;      // fo:border-top and fo:border-bottom of the paragraph (ADR-0028)
    int64_t ruleColor = -1;
    // text
    int8_t bold = -1, italic = -1, underline = -1, strike = -1, vert = -1;
    int32_t size = 0;
    int64_t color = -1, bg = -1;
    std::string font;
};

struct PageLayout {
    SectionProps sp;
};

class Reader {
public:
    Reader(const Bytes& z, ImportResult& r) : zip_(z), res_(r), d_(r.doc) {}

    bool run() {
        pugi::xml_document content, styles;
        if (!loadXml(zip_, "content.xml", content)) { res_.error = "corrupt"; return false; }
        std::string mime;
        if (zipRead(zip_, "mimetype", mime) && mime.find("opendocument.text") == std::string::npos) { res_.error = "unsupported"; return false; }
        if (zipHas(zip_, "META-INF/manifest.xml")) {
            std::string man;
            zipRead(zip_, "META-INF/manifest.xml", man);
            if (man.find("encryption-data") != std::string::npos) { res_.error = "encrypted"; return false; }
        }
        if (loadXml(zip_, "styles.xml", styles)) {
            pugi::xml_node root = styles.document_element();
            fontFaces(child(root, "font-face-decls"));
            readStyles(child(root, "styles"), false);
            readStyles(child(root, "automatic-styles"), true);
            masterPages(child(root, "master-styles"));
        }
        pugi::xml_node croot = content.document_element();
        fontFaces(child(croot, "font-face-decls"));
        readStyles(child(croot, "automatic-styles"), true);
        meta();
        d_.firstSection = sectionOf(firstMaster_);
        curMaster_ = firstMaster_;
        pugi::xml_node text = child(child(croot, "body"), "text");
        container(text);
        for (auto& pf : pendingFloats_) {
            Float f = pf.second;
            f.anchor = pf.first < d_.blocks.size() ? d_.blocks[pf.first].id : (d_.blocks.empty() ? 0 : d_.blocks.back().id);
            d_.floats.push_back(f);
        }
        for (auto& b : d_.blocks) { normalizeRuns(b); }
        d_.ensureNotEmpty();
        uint64_t id = d_.nextId;
        std::map<uint64_t, uint64_t> remap;
        for (auto& b : d_.blocks) { if (b.id) remap[b.id] = id; b.id = id++; b.version = ++d_.verSeq; }
        for (auto& f : d_.floats) {
            auto it = remap.find(f.anchor);
            if (it != remap.end()) f.anchor = it->second;
            f.id = id++;
        }
        d_.nextId = id;
        d_.profile = ProfileMode::Classic;
        if (notes_) res_.report.add("footnotes", notes_);
        if (images_) res_.report.add("images", images_);
        return true;
    }

private:
    const Bytes& zip_;
    ImportResult& res_;
    Document& d_;
    std::map<std::string, std::string> fontFamily_;
    std::map<std::string, OStyle> pStyles_, tStyles_, gStyles_;
    std::map<std::string, std::vector<ListKind>> listStyles_;
    std::map<std::string, PageLayout> layouts_;
    struct Master { std::string layout; Text header, footer; int8_t page = 0, headerAlign = 1, footerAlign = 1; bool firstEmpty = false; int64_t color = -1; };
    std::map<std::string, Master> masters_;
    std::string firstMaster_, curMaster_;
    uint32_t nextList_ = 1, tableId_ = 0;
    int notes_ = 0, images_ = 0;
    std::vector<std::pair<size_t, Float>> pendingFloats_;
    bool pendingPageBreak_ = false;

    void fontFaces(const pugi::xml_node& n) {
        for (pugi::xml_node f = n.first_child(); f; f = f.next_sibling())
            if (is(f, "font-face")) {
                std::string fam = attr(f, "font-family");
                fam.erase(std::remove(fam.begin(), fam.end(), '\''), fam.end());
                fontFamily_[attr(f, "name")] = fam.empty() ? attr(f, "name") : fam;
            }
    }

    void props(OStyle& s, const pugi::xml_node& st) {
        for (pugi::xml_node p = st.first_child(); p; p = p.next_sibling()) {
            if (is(p, "paragraph-properties")) {
                std::string al = attr(p, "text-align");
                if (al == "center") s.align = Align::Center;
                else if (al == "end" || al == "right") s.align = Align::Right;
                else if (al == "justify") s.align = Align::Justify;
                else if (al == "start" || al == "left") s.align = Align::Left;
                if (!attr(p, "margin-left").empty()) s.ml = lenTw(attr(p, "margin-left"));
                if (!attr(p, "margin-right").empty()) s.mr = lenTw(attr(p, "margin-right"));
                if (!attr(p, "text-indent").empty()) s.ti = lenTw(attr(p, "text-indent"));
                if (!attr(p, "margin-top").empty()) s.mt = lenTw(attr(p, "margin-top"));
                if (!attr(p, "margin-bottom").empty()) s.mb = lenTw(attr(p, "margin-bottom"));
                std::string lh = attr(p, "line-height");
                if (!lh.empty() && lh.back() == '%') s.line = atoi(lh.c_str());
                if (attr(p, "keep-with-next") == "always") s.keepNext = 1;
                if (attr(p, "keep-together") == "always") s.keepLines = 1;
                if (attr(p, "break-before") == "page") s.breakBefore = 1;
                if (attr(p, "break-after") == "page") s.breakAfter = 1;
                {
                    int64_t c1 = -1, c2 = -1;
                    s.ruleTop = foLine(attr(p, "border-top"), c1);
                    s.ruleBottom = foLine(attr(p, "border-bottom"), c2);
                    s.ruleColor = s.ruleBottom.on() ? c2 : c1;
                }
                std::string bb = attr(p, "border-bottom");
                if (!bb.empty() && bb != "none") { s.borderBottom = true; s.borderWidth = bb.find("double") != std::string::npos ? 2 : lenTw(bb) >= 30 ? 1 : 0; }
            } else if (is(p, "text-properties")) {
                if (attr(p, "hyphenate") == "true") res_.doc.autoHyphen = true;   // a style that hyphenates: the document does
                std::string fw = attr(p, "font-weight");
                if (!fw.empty()) s.bold = (fw == "bold" || atoi(fw.c_str()) >= 600) ? 1 : 0;
                std::string fs = attr(p, "font-style");
                if (!fs.empty()) s.italic = fs == "italic" || fs == "oblique" ? 1 : 0;
                std::string ul = attr(p, "text-underline-style");
                if (!ul.empty()) s.underline = ul != "none" ? 1 : 0;
                std::string lt = attr(p, "text-line-through-style");
                if (!lt.empty()) s.strike = lt != "none" ? 1 : 0;
                std::string pos = attr(p, "text-position");
                if (!pos.empty()) s.vert = pos.rfind("super", 0) == 0 ? 1 : pos.rfind("sub", 0) == 0 ? 2 : (pos[0] == '-' ? 2 : atoi(pos.c_str()) > 0 ? 1 : 0);
                std::string sz = attr(p, "font-size");
                if (!sz.empty() && sz.find('%') == std::string::npos) s.size = lenTw(sz);
                int64_t c = colorOf(attr(p, "color"));
                if (c >= 0) s.color = c;
                int64_t bg = colorOf(attr(p, "background-color"));
                if (bg >= 0) s.bg = bg;
                std::string fn = attr(p, "font-name");
                if (!fn.empty()) { auto it = fontFamily_.find(fn); s.font = it != fontFamily_.end() ? it->second : fn; }
            }
        }
    }

    void readStyles(const pugi::xml_node& n, bool automatic) {
        for (pugi::xml_node st = n.first_child(); st; st = st.next_sibling()) {
            if (is(st, "style")) {
                OStyle s;
                s.family = attr(st, "family");
                s.parent = attr(st, "parent-style-name");
                s.display = attr(st, "display-name");
                if (s.display.empty()) s.display = attr(st, "name");
                s.masterPage = attr(st, "master-page-name");
                s.listStyle = attr(st, "list-style-name");
                s.outline = atoi(attr(st, "default-outline-level").c_str());
                props(s, st);
                std::string name = attr(st, "name");
                if (s.family == "paragraph") pStyles_[name] = s;
                else if (s.family == "text") tStyles_[name] = s;
                else if (s.family == "graphic") gStyles_[name] = s;
                if (s.family == "graphic") {
                    pugi::xml_node gp = child(st, "graphic-properties");
                    gStyles_[name].strike = attr(gp, "run-through") == "background" ? 1 : 0;   // reuse: behind text
                    gStyles_[name].hrel = attr(gp, "horizontal-rel");
                    gStyles_[name].vrel = attr(gp, "vertical-rel");
                }
            } else if (is(st, "list-style")) {
                std::vector<ListKind> kinds(10, ListKind::Bullet);
                for (pugi::xml_node lv = st.first_child(); lv; lv = lv.next_sibling()) {
                    int level = std::clamp(atoi(attr(lv, "level").c_str()), 1, 10) - 1;
                    if (is(lv, "list-level-style-number")) {
                        std::string f = attr(lv, "num-format");
                        kinds[(size_t)level] = f == "a" ? ListKind::LowerLetter : f == "A" ? ListKind::UpperLetter : f == "i" ? ListKind::LowerRoman
                                               : f == "I" ? ListKind::UpperRoman : f.empty() ? ListKind::Bullet : ListKind::Decimal;
                    } else {
                        kinds[(size_t)level] = ListKind::Bullet;
                    }
                }
                listStyles_[attr(st, "name")] = kinds;
            } else if (is(st, "page-layout")) {
                PageLayout pl;
                pugi::xml_node pp = child(st, "page-layout-properties");
                int32_t w = lenTw(attr(pp, "page-width")), h = lenTw(attr(pp, "page-height"));
                bool land = attr(pp, "print-orientation") == "landscape";
                if (w > 0 && h > 0) {
                    if (land || w > h) { pl.sp.landscape = true; pl.sp.pageW = std::min(w, h); pl.sp.pageH = std::max(w, h); }
                    else { pl.sp.pageW = w; pl.sp.pageH = h; }
                }
                auto m = [&](const char* k, int32_t& out) { int32_t v = lenTw(attr(pp, k)); if (v != kUnset && v >= 0) out = v; };
                m("margin-left", pl.sp.marginL);
                m("margin-right", pl.sp.marginR);
                m("margin-top", pl.sp.marginT);
                m("margin-bottom", pl.sp.marginB);
                // ODF puts the header inside the top margin area: header distance is its own margin
                pugi::xml_node hs = child(child(st, "header-style"), "header-footer-properties");
                if (hs) {
                    int32_t hh = lenTw(attr(hs, "min-height"));
                    if (hh != kUnset) pl.sp.headerDist = std::max<int32_t>(200, pl.sp.marginT);
                    pl.sp.marginT += std::max<int32_t>(0, hh == kUnset ? 0 : hh) + std::max<int32_t>(0, lenTw(attr(hs, "margin-bottom")) == kUnset ? 0 : lenTw(attr(hs, "margin-bottom")));
                }
                pugi::xml_node fs = child(child(st, "footer-style"), "header-footer-properties");
                if (fs) {
                    int32_t fh = lenTw(attr(fs, "min-height"));
                    if (fh != kUnset) pl.sp.footerDist = std::max<int32_t>(200, pl.sp.marginB);
                    pl.sp.marginB += std::max<int32_t>(0, fh == kUnset ? 0 : fh) + std::max<int32_t>(0, lenTw(attr(fs, "margin-top")) == kUnset ? 0 : lenTw(attr(fs, "margin-top")));
                }
                layouts_[attr(st, "name")] = pl;
            }
        }
    }

    // The paragraphs of a header or footer: plain text, page fields as "{PAGE}" and "{PAGES}".
    std::vector<HfPara> hfParas(const pugi::xml_node& n, int64_t* color) {
        std::vector<HfPara> out;
        std::function<void(const pugi::xml_node&, Text&)> inl = [&](const pugi::xml_node& x, Text& t) {
            for (pugi::xml_node c = x.first_child(); c; c = c.next_sibling()) {
                if (c.type() == pugi::node_pcdata) { t += textOf(c.value()); continue; }
                if (is(c, "page-number")) { t += kPageField; continue; }
                if (is(c, "page-count")) { t += kPagesField; continue; }
                if (is(c, "s")) { int k = std::max(1, atoi(attr(c, "c").c_str())); t += Text((size_t)k, u' '); continue; }
                if (is(c, "tab")) { t += u' '; continue; }
                if (is(c, "line-break")) { t += u'\n'; continue; }
                if (is(c, "span") && color && *color < 0) {
                    auto it = tStyles_.find(attr(c, "style-name"));
                    if (it != tStyles_.end() && it->second.color >= 0) *color = it->second.color;
                }
                inl(c, t);
            }
        };
        std::function<void(const pugi::xml_node&)> walk = [&](const pugi::xml_node& x) {
            for (pugi::xml_node c = x.first_child(); c; c = c.next_sibling()) {
                if (c.type() != pugi::node_element) continue;
                if (!is(c, "p") && !is(c, "h")) { walk(c); continue; }
                HfPara p;
                auto it = pStyles_.find(attr(c, "style-name"));
                if (it != pStyles_.end()) {
                    if (it->second.align != Align::Unset) p.align = it->second.align;
                    if (color && *color < 0 && it->second.color >= 0) *color = it->second.color;
                }
                inl(c, p.text);
                out.push_back(std::move(p));
            }
        };
        walk(n);
        return out;
    }

    void masterPages(const pugi::xml_node& n) {
        for (pugi::xml_node m = n.first_child(); m; m = m.next_sibling()) {
            if (!is(m, "master-page")) continue;
            Master ms;
            ms.layout = attr(m, "page-layout-name");
            SectionProps hf;
            if (pugi::xml_node h = child(m, "header")) applyHeaderFooter(hf, true, hfParas(h, &ms.color));
            if (pugi::xml_node f = child(m, "footer")) applyHeaderFooter(hf, false, hfParas(f, &ms.color));
            ms.header = hf.header;
            ms.footer = hf.footer;
            ms.headerAlign = hf.headerAlign;
            ms.footerAlign = hf.footerAlign;
            ms.page = hf.pageNumbers;
            if (child(m, "header-first") || child(m, "footer-first")) ms.firstEmpty = true;
            std::string name = attr(m, "name");
            masters_[name] = ms;
            if (firstMaster_.empty()) firstMaster_ = name;
        }
        if (masters_.count("Standard")) firstMaster_ = "Standard";
    }

    SectionProps sectionOf(const std::string& master) {
        SectionProps sp;
        auto m = masters_.find(master);
        if (m == masters_.end()) return sp;
        auto l = layouts_.find(m->second.layout);
        if (l != layouts_.end()) sp = l->second.sp;
        sp.header = m->second.header;
        sp.footer = m->second.footer;
        sp.headerAlign = m->second.headerAlign;
        sp.footerAlign = m->second.footerAlign;
        sp.pageNumbers = m->second.page;
        sp.firstDifferent = m->second.firstEmpty;
        if (m->second.color >= 0 && m->second.color != 0) sp.hfColor = m->second.color;
        return sp;
    }

    void meta() {
        pugi::xml_document x;
        if (!loadXml(zip_, "meta.xml", x)) return;
        pugi::xml_node m = child(x.document_element(), "meta");
        for (pugi::xml_node c = m.first_child(); c; c = c.next_sibling()) {
            if (c.type() != pugi::node_element) continue;
            std::string n = lname(c.name()), v = c.text().get();
            if (v.empty() && n != "user-defined") continue;
            if (n == "title") res_.sourceProps["title"] = v;
            else if (n == "subject") res_.sourceProps["subject"] = v;
            else if (n == "description") res_.sourceProps["description"] = v;
            else if (n == "keyword") res_.sourceProps["keywords"] = res_.sourceProps["keywords"].empty() ? v : res_.sourceProps["keywords"] + ", " + v;
            else if (n == "initial-creator") res_.sourceProps["author"] = v;
            else if (n == "creator") res_.sourceProps["lastModifiedBy"] = v;
            else if (n == "creation-date") res_.sourceProps["created"] = v;
            else if (n == "date") res_.sourceProps["modified"] = v;
            else if (n == "language") res_.sourceProps["language"] = v;
            else if (n == "editing-cycles") { res_.sourceProps["revision"] = v; res_.traces.push_back("revisions:" + v); }
            else if (n == "generator") { res_.sourceProps["application"] = v; res_.origin.push_back({"app", v}); }
            else if (n == "template") res_.traces.push_back("template:" + attr(c, "href"));
            else if (n == "user-defined") res_.sourceProps["custom:" + attr(c, "name")] = v;
        }
    }

    // effective paragraph style along the parent chain
    void resolveP(const std::string& name, OStyle& out, int depth = 0) {
        auto it = pStyles_.find(name);
        if (it == pStyles_.end() || depth > 20) return;
        const OStyle& s = it->second;
        if (!s.parent.empty()) resolveP(s.parent, out, depth + 1);
        auto take = [](auto& dst, const auto& src, const auto& none) { if (src != none) dst = src; };
        take(out.align, s.align, Align::Unset);
        take(out.ml, s.ml, kUnset);
        take(out.mr, s.mr, kUnset);
        take(out.ti, s.ti, kUnset);
        take(out.mt, s.mt, kUnset);
        take(out.mb, s.mb, kUnset);
        take(out.line, s.line, kUnset);
        take(out.keepNext, s.keepNext, (int8_t)-1);
        take(out.keepLines, s.keepLines, (int8_t)-1);
        take(out.bold, s.bold, (int8_t)-1);
        take(out.italic, s.italic, (int8_t)-1);
        take(out.underline, s.underline, (int8_t)-1);
        take(out.strike, s.strike, (int8_t)-1);
        take(out.vert, s.vert, (int8_t)-1);
        take(out.size, s.size, 0);
        take(out.color, s.color, (int64_t)-1);
        take(out.bg, s.bg, (int64_t)-1);
        if (!s.font.empty()) out.font = s.font;
        if (depth == 0) {
            out.breakBefore = s.breakBefore;
            out.breakAfter = s.breakAfter;
            out.masterPage = s.masterPage;
            out.borderBottom = s.borderBottom;
            out.borderWidth = s.borderWidth;
            out.ruleTop = s.ruleTop;
            out.ruleBottom = s.ruleBottom;
            out.ruleColor = s.ruleColor;
            out.listStyle = s.listStyle;
        }
        if (out.display.empty() || depth == 0) {}
        if (out.outline == 0) out.outline = s.outline;
        out.display = s.display;   // the name of the topmost style wins below
    }
    StyleId styleIdOf(const std::string& name) {
        // walk up to a named style: Heading 1-6, Title, Quotations
        std::string n = name;
        for (int k = 0; k < 20 && !n.empty(); ++k) {
            auto it = pStyles_.find(n);
            if (it == pStyles_.end()) break;
            std::string disp = it->second.display;
            for (auto& ch : disp) ch = (char)tolower((unsigned char)ch);
            if (disp == "title") return StyleId::Title;
            if (disp.rfind("heading ", 0) == 0 && disp.size() == 9 && disp[8] >= '1' && disp[8] <= '6') return (StyleId)((int)StyleId::H1 + disp[8] - '1');
            if (disp == "quotations" || disp == "quote") return StyleId::Quote;
            if (disp == "preformatted text") return StyleId::Code;
            n = it->second.parent;
        }
        return StyleId::Normal;
    }

    CharFmt fmtOf(const OStyle& s) {
        CharFmt f;
        f.bold = s.bold;
        f.italic = s.italic;
        f.underline = s.underline;
        f.strike = s.strike;
        f.vert = s.vert;
        f.size = s.size > 0 ? s.size : 0;
        f.color = s.color > 0 ? s.color : -1;
        f.highlight = s.bg >= 0 && s.bg != 0xFFFFFF ? s.bg : -1;
        f.font = s.font;
        return f;
    }

    void applyBreaks(const OStyle& ps) {
        if (!ps.masterPage.empty() && ps.masterPage != curMaster_ && !d_.blocks.empty()) {
            Block sb;
            sb.kind = BlockKind::SectionBreak;
            sb.sect = sectionOf(ps.masterPage);
            d_.blocks.push_back(sb);
            curMaster_ = ps.masterPage;
            pendingPageBreak_ = false;
        } else if (!ps.masterPage.empty() && d_.blocks.empty()) {
            curMaster_ = ps.masterPage;
            d_.firstSection = sectionOf(ps.masterPage);
        }
        if ((ps.breakBefore == 1 || pendingPageBreak_) && !d_.blocks.empty() && d_.blocks.back().kind != BlockKind::SectionBreak) {
            Block pb;
            pb.kind = BlockKind::PageBreak;
            d_.blocks.push_back(pb);
        }
        pendingPageBreak_ = false;
    }

    struct ListCtx { std::string style; uint32_t id; int level; };

    void paragraph(const pugi::xml_node& p, int outline, const ListCtx* list, const CellRef* cell, bool firstInItem) {
        std::string sname = attr(p, "style-name");
        OStyle ps;
        resolveP(sname, ps);
        if (!cell) applyBreaks(ps);
        if (ps.borderBottom && !cell && p.first_child() == nullptr) {
            Block s;
            s.kind = BlockKind::Separator;
            s.sepKind = (int8_t)ps.borderWidth;
            d_.blocks.push_back(s);
            return;
        }
        Block b;
        b.kind = BlockKind::Paragraph;
        b.style = outline > 0 ? (StyleId)((int)StyleId::H1 + std::clamp(outline, 1, 6) - 1) : styleIdOf(sname);
        b.pf.align = ps.align;
        if (ps.ml != kUnset && !list) b.pf.indentL = ps.ml;
        if (ps.mr != kUnset) b.pf.indentR = ps.mr;
        if (ps.ti != kUnset && !list) b.pf.firstLine = ps.ti;
        if (ps.mt != kUnset) b.pf.spaceBefore = ps.mt;
        if (ps.mb != kUnset) b.pf.spaceAfter = ps.mb;
        if (ps.line != kUnset) b.pf.lineSpacing = ps.line;
        if (ps.keepNext == 1) b.pf.keepNext = 1;
        if (ps.keepLines == 1) b.pf.keepLines = 1;
        b.pf.ruleTop = ps.ruleTop;
        b.pf.ruleBottom = ps.ruleBottom;
        b.pf.ruleColor = ps.ruleColor;
        if (list) {
            ListKind k = ListKind::Bullet;
            auto it = listStyles_.find(list->style);
            if (it != listStyles_.end()) k = it->second[(size_t)std::clamp(list->level, 0, 9)];
            b.list = {k, (uint8_t)std::clamp(list->level, 0, 8), list->id, 1};
            if (!firstInItem) b.list = {};
        }
        if (cell) b.cell = *cell;
        CharFmt base = fmtOf(ps);
        // paragraph-level character props belong to the style; keep only what differs from Normal
        if (b.style != StyleId::Normal) base = CharFmt{};
        size_t index = d_.blocks.size();
        inlines(p, b, base, index);
        d_.blocks.push_back(std::move(b));
        if (ps.breakAfter == 1) pendingPageBreak_ = true;
    }

    void inlines(const pugi::xml_node& n, Block& b, const CharFmt& f, size_t index) {
        for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
            if (c.type() == pugi::node_pcdata) {
                // ODF collapses white space; text:s carries the real runs of spaces
                Text t = textOf(c.value());
                Text o;
                for (char16_t ch : t) {
                    bool ws = ch == u' ' || ch == u'\n' || ch == u'\r' || ch == u'\t';
                    if (ws) { if (o.empty() ? (b.text.empty() || b.text.back() != u' ') : o.back() != u' ') o += u' '; continue; }
                    o += ch;
                }
                insertText(b, b.length(), o, f);
                continue;
            }
            if (c.type() != pugi::node_element) continue;
            if (is(c, "span")) {
                OStyle ts;
                auto it = tStyles_.find(attr(c, "style-name"));
                CharFmt g = f;
                if (it != tStyles_.end()) {
                    ts = it->second;
                    CharFmt add = fmtOf(ts);
                    if (add.bold >= 0) g.bold = add.bold;
                    if (add.italic >= 0) g.italic = add.italic;
                    if (add.underline >= 0) g.underline = add.underline;
                    if (add.strike >= 0) g.strike = add.strike;
                    if (add.vert >= 0) g.vert = add.vert;
                    if (add.size > 0) g.size = add.size;
                    if (add.color >= 0) g.color = add.color;
                    if (add.highlight >= 0) g.highlight = add.highlight;
                    if (!add.font.empty()) g.font = add.font;
                }
                inlines(c, b, g, index);
            } else if (is(c, "a")) {
                CharFmt g = f;
                g.link = attr(c, "href");
                inlines(c, b, g, index);
            } else if (is(c, "s")) {
                insertText(b, b.length(), Text((size_t)std::max(1, atoi(attr(c, "c").c_str())), u' '), f);
            } else if (is(c, "tab")) {
                insertText(b, b.length(), u"\t", f);
            } else if (is(c, "line-break")) {
                insertText(b, b.length(), Text(1, kLineBreak), f);
            } else if (is(c, "soft-page-break") || is(c, "bookmark") || is(c, "bookmark-start") || is(c, "bookmark-end") || is(c, "annotation") ||
                       is(c, "annotation-end") || is(c, "reference-mark") || is(c, "change") || is(c, "change-start") || is(c, "change-end")) {
                continue;
            } else if (is(c, "note")) {
                ++notes_;
                CharFmt g = f;
                g.vert = 1;
                insertText(b, b.length(), textOf(child(c, "note-citation").text().get()), g);
            } else if (is(c, "frame")) {
                frame(c, b, f, index);
            } else {
                inlines(c, b, f, index);   // fields, sequences, dates: their visible text
            }
        }
    }

    uint64_t mediaFor(const std::string& href) {
        std::string data;
        if (href.empty() || href.find("://") != std::string::npos || !zipRead(zip_, href, data)) return 0;
        Bytes bytes(data.begin(), data.end());
        img::Info info;
        if (!img::probe(bytes, info) || info.mime.empty() || info.w <= 0) return 0;
        Media m;
        m.mime = info.mime;
        m.data = std::move(bytes);
        m.pxW = info.w;
        m.pxH = info.h;
        return d_.addMedia(std::move(m));
    }

    void frame(const pugi::xml_node& fr, Block& b, const CharFmt& f, size_t index) {
        pugi::xml_node im = child(fr, "image");
        if (!im) {
            // a text frame: its paragraphs follow as ordinary text
            if (pugi::xml_node tb = child(fr, "text-box")) for (pugi::xml_node p = tb.first_child(); p; p = p.next_sibling()) if (is(p, "p")) {
                Block extra;
                inlines(p, extra, f, index);
                if (extra.length()) { insertText(b, b.length(), u" ", f); insertRich(b, b.length(), extra); }
            }
            return;
        }
        uint64_t media = mediaFor(attr(im, "href"));
        if (!media) { ++images_; return; }
        int32_t w = lenTw(attr(fr, "width")), h = lenTw(attr(fr, "height"));
        auto m = d_.media.find(media);
        if (w == kUnset || w <= 0) w = m->second.pxW * 15;
        if (h == kUnset || h <= 0) h = m->second.pxH * 15;
        std::string anchor = attr(fr, "anchor-type");
        if (anchor == "as-char" || anchor.empty() || b.cell.in()) {
            CharFmt g = f;
            g.img = media;
            g.imgW = w;
            g.imgH = h;
            insertText(b, b.length(), Text(1, kObject), g);
            return;
        }
        Float fl;
        fl.media = media;
        fl.w = w;
        fl.h = h;
        int32_t x = lenTw(attr(fr, "x")), y = lenTw(attr(fr, "y"));
        fl.x = x == kUnset ? 0 : x;
        fl.y = y == kUnset ? 0 : y;
        auto gs = gStyles_.find(attr(fr, "style-name"));
        fl.behind = gs != gStyles_.end() && gs->second.strike == 1;
        fl.rule = FloatRule::Here;
        std::string hrel = gs != gStyles_.end() ? gs->second.hrel : std::string(), vrel = gs != gStyles_.end() ? gs->second.vrel : std::string();
        fl.yFromPage = anchor == "page" || vrel.rfind("page", 0) == 0;
        if (hrel.rfind("page", 0) != 0) fl.x += d_.firstSection.marginL;
        pendingFloats_.push_back({index, fl});
    }

    void list(const pugi::xml_node& l, int level, ListCtx* parent, const CellRef* cell) {
        ListCtx ctx;
        std::string style = attr(l, "style-name");
        ctx.style = style.empty() && parent ? parent->style : style;
        ctx.level = level;
        if (parent) ctx.id = parent->id;
        else {
            std::string cont = attr(l, "continue-list");
            auto it = cont.empty() ? listIdByXml_.end() : listIdByXml_.find(cont);
            if (it != listIdByXml_.end()) ctx.id = it->second;
            else if (attr(l, "continue-numbering") == "true" && lastListId_ && lastListStyle_ == ctx.style) ctx.id = lastListId_;
            else ctx.id = nextList_++;
            std::string xid = attr(l, "id");
            if (!xid.empty()) listIdByXml_[xid] = ctx.id;
            lastListId_ = ctx.id;
            lastListStyle_ = ctx.style;
        }
        for (pugi::xml_node it = l.first_child(); it; it = it.next_sibling()) {
            if (!is(it, "list-item") && !is(it, "list-header")) continue;
            bool first = true;
            int startValue = atoi(attr(it, "start-value").c_str());
            size_t before = d_.blocks.size();
            for (pugi::xml_node c = it.first_child(); c; c = c.next_sibling()) {
                if (is(c, "p") || is(c, "h")) {
                    paragraph(c, is(c, "h") ? atoi(attr(c, "outline-level").c_str()) : 0, is(it, "list-header") ? nullptr : &ctx, cell, first);
                    first = false;
                } else if (is(c, "list")) {
                    list(c, level + 1, &ctx, cell);
                }
            }
            if (startValue > 1 && before < d_.blocks.size()) d_.blocks[before].list.start = startValue;
        }
    }
    std::map<std::string, uint32_t> listIdByXml_;
    uint32_t lastListId_ = 0;
    std::string lastListStyle_;

    void table(const pugi::xml_node& t, bool nested) {
        if (nested) {
            // a table inside a cell is not kept as a table (ADR-0004)
            res_.report.add("tables");
            return;
        }
        uint32_t tid = ++tableId_;
        std::vector<int32_t> cols;
        std::function<void(const pugi::xml_node&)> colsOf = [&](const pugi::xml_node& n) {
            for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
                if (is(c, "table-column")) {
                    int rep = std::max(1, atoi(attr(c, "number-columns-repeated").c_str()));
                    int32_t w = 0;
                    auto it = colWidth_.find(attr(c, "style-name"));
                    if (it != colWidth_.end()) w = it->second;
                    for (int k = 0; k < rep && cols.size() < 64; ++k) cols.push_back(w);
                } else if (is(c, "table-columns") || is(c, "table-column-group") || is(c, "table-header-columns")) {
                    colsOf(c);
                }
            }
        };
        colsOf(t);
        int row = 0;
        std::vector<int> rowsLeft(64, 0);   // vertical spans still covering a column
        std::function<void(const pugi::xml_node&, bool)> rows = [&](const pugi::xml_node& n, bool header) {
            for (pugi::xml_node r = n.first_child(); r; r = r.next_sibling()) {
                if (is(r, "table-header-rows")) { rows(r, true); continue; }
                if (is(r, "table-rows") || is(r, "table-row-group")) { rows(r, header); continue; }
                if (!is(r, "table-row")) continue;
                int col = 0;
                for (pugi::xml_node c = r.first_child(); c; c = c.next_sibling()) {
                    bool covered = is(c, "covered-table-cell");
                    if (!is(c, "table-cell") && !covered) continue;
                    int rep = std::max(1, atoi(attr(c, "number-columns-repeated").c_str()));
                    for (int k = 0; k < rep && col < 64; ++k) {
                        int span = std::max(1, atoi(attr(c, "number-columns-spanned").c_str()));
                        int rspan = std::max(1, atoi(attr(c, "number-rows-spanned").c_str()));
                        if (covered) {
                            if (rowsLeft[(size_t)col] > 0) {
                                // continuation of a vertical merge
                                Block b;
                                b.cell = {tid, (uint16_t)row, (uint16_t)col, 1, 2, col < (int)cols.size() ? cols[(size_t)col] : 0, -1, header};
                                d_.blocks.push_back(b);
                                --rowsLeft[(size_t)col];
                            }
                            ++col;
                            continue;
                        }
                        int64_t shade = -1;
                        auto cs = cellShade_.find(attr(c, "style-name"));
                        if (cs != cellShade_.end()) shade = cs->second;
                        int32_t w = 0;
                        for (int q = col; q < col + span && q < (int)cols.size(); ++q) w += cols[(size_t)q];
                        CellRef cr{tid, (uint16_t)row, (uint16_t)col, (uint16_t)span, (int8_t)(rspan > 1 ? 1 : 0), w, shade, header};
                        // a cell has the lines its style names, and no others
                        cr.bT = cr.bL = cr.bB = cr.bR = {};
                        if (auto cb = cellLines_.find(attr(c, "style-name")); cb != cellLines_.end()) {
                            cr.bT = cb->second.s[0]; cr.bL = cb->second.s[1]; cr.bB = cb->second.s[2]; cr.bR = cb->second.s[3];
                        }
                        if (rspan > 1) rowsLeft[(size_t)col] = rspan - 1;
                        size_t before = d_.blocks.size();
                        for (pugi::xml_node p = c.first_child(); p; p = p.next_sibling()) {
                            if (is(p, "p") || is(p, "h")) paragraph(p, is(p, "h") ? atoi(attr(p, "outline-level").c_str()) : 0, nullptr, &cr, true);
                            else if (is(p, "list")) list(p, 0, nullptr, &cr);
                            else if (is(p, "table")) table(p, true);
                        }
                        if (d_.blocks.size() == before) { Block b; b.cell = cr; d_.blocks.push_back(b); }
                        for (size_t q = before; q < d_.blocks.size(); ++q) if (!d_.blocks[q].isText() || !d_.blocks[q].cell.in()) d_.blocks[q].cell = cr;
                        col += span;
                    }
                }
                ++row;
            }
        };
        rows(t, false);
    }
    std::map<std::string, int32_t> colWidth_;
    std::map<std::string, int64_t> cellShade_;
    std::map<std::string, CellLines> cellLines_;

    void container(const pugi::xml_node& n) {
        // table column widths and cell backgrounds come from automatic styles
        for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling()) {
            if (is(c, "p")) paragraph(c, 0, nullptr, nullptr, true);
            else if (is(c, "h")) paragraph(c, std::max(1, atoi(attr(c, "outline-level").c_str())), nullptr, nullptr, true);
            else if (is(c, "list")) list(c, 0, nullptr, nullptr);
            else if (is(c, "table")) table(c, false);
            else if (is(c, "section") || is(c, "index-body") || is(c, "table-of-content") || is(c, "alphabetical-index") || is(c, "illustration-index") ||
                     is(c, "bibliography") || is(c, "user-index")) container(c);
            else if (is(c, "frame")) {
                // a picture anchored to a page: placed by page number
                pugi::xml_node im = child(c, "image");
                uint64_t media = im ? mediaFor(attr(im, "href")) : 0;
                if (!media) continue;
                Float fl;
                fl.media = media;
                fl.w = lenTw(attr(c, "width"));
                fl.h = lenTw(attr(c, "height"));
                fl.x = std::max(0, lenTw(attr(c, "x")));
                fl.y = std::max(0, lenTw(attr(c, "y")));
                fl.rule = FloatRule::Page;
                fl.page = std::max(1, atoi(attr(c, "anchor-page-number").c_str()));
                auto gs = gStyles_.find(attr(c, "style-name"));
                fl.behind = gs != gStyles_.end() && gs->second.strike == 1;
                if (fl.w > 0 && fl.h > 0) {
                    fl.id = 1;
                    // the same picture at the same place on several pages is one float on a list of pages
                    bool merged = false;
                    for (auto& e : d_.floats)
                        if (e.media == fl.media && e.x == fl.x && e.y == fl.y && (e.rule == FloatRule::Page || e.rule == FloatRule::List)) {
                            std::string pages = e.rule == FloatRule::Page ? std::to_string(e.page) : e.pages;
                            e.rule = FloatRule::List;
                            e.pages = pages + ", " + std::to_string(fl.page);
                            merged = true;
                        }
                    if (!merged) d_.floats.push_back(fl);
                }
            }
            else if (is(c, "tracked-changes") || is(c, "variable-decls") || is(c, "sequence-decls") || is(c, "user-field-decls") || is(c, "forms")) continue;
        }
    }

public:
    void columnStyles(const pugi::xml_node& autoStyles) {
        for (pugi::xml_node st = autoStyles.first_child(); st; st = st.next_sibling()) {
            if (!is(st, "style")) continue;
            std::string fam = attr(st, "family");
            if (fam == "table-column") {
                int32_t w = lenTw(attr(child(st, "table-column-properties"), "column-width"));
                if (w != kUnset) colWidth_[attr(st, "name")] = w;
            } else if (fam == "table-cell") {
                pugi::xml_node cp = child(st, "table-cell-properties");
                int64_t c = colorOf(attr(cp, "background-color"));
                if (c >= 0) cellShade_[attr(st, "name")] = c;
                CellLines cl;
                bool any = false;
                static const char* sides[4] = {"border-top", "border-left", "border-bottom", "border-right"};
                std::string all = attr(cp, "border");
                for (int k = 0; k < 4; ++k) {
                    std::string v = attr(cp, sides[k]);
                    if (v.empty()) v = all;
                    int64_t col = -1;
                    cl.s[k] = foLine(v, col);
                    if (cl.s[k].on() && col > 0) cl.s[k].color = (int32_t)col;
                    if (cl.s[k].on()) { any = true; if (col > 0 && cl.color < 0) cl.color = col; }
                }
                if (any) cellLines_[attr(st, "name")] = cl;
            }
        }
    }
};

// ---------------------------------------------------------------- writer

std::string esc(const std::string& s) { return xmlEscape(s); }

class Writer {
public:
    Writer(const Document& d, const ExportStyle& st) : d_(d), st_(st), pr_(exportProfile(d, st)) {}

    Bytes build() {
        labels_ = listLabels(d_.blocks);
        std::string body = bodyXml();
        std::string content = std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n") +
                              "<office:document-content" + ns() + " office:version=\"1.3\">" + fontDecls() +
                              "<office:automatic-styles>" + autoStyles_ + listStylesXml() + "</office:automatic-styles>"
                              "<office:body><office:text>" + body + "</office:text></office:body></office:document-content>";
        std::vector<ZipEntry> z;
        z.push_back({"mimetype", "application/vnd.oasis.opendocument.text", true});
        z.push_back({"content.xml", content});
        z.push_back({"styles.xml", stylesXml()});
        std::string metaXml = meta();
        if (!metaXml.empty()) z.push_back({"meta.xml", metaXml});
        std::string man = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" "
                          "manifest:version=\"1.3\"><manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"application/vnd.oasis.opendocument.text\"/>"
                          "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
                          "<manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/>";
        if (!metaXml.empty()) man += "<manifest:file-entry manifest:full-path=\"meta.xml\" manifest:media-type=\"text/xml\"/>";
        for (auto& [mid, part] : pictures_) {
            const Media& m = d_.media.at(mid);
            man += "<manifest:file-entry manifest:full-path=\"" + part + "\" manifest:media-type=\"" + m.mime + "\"/>";
            z.push_back({part, std::string(m.data.begin(), m.data.end()), true});
        }
        man += "</manifest:manifest>";
        z.push_back({"META-INF/manifest.xml", man});
        return zipWrite(z);
    }

private:
    const Document& d_;
    const ExportStyle& st_;
    Profile pr_;
    std::string autoStyles_;
    std::map<std::string, std::string> pStyleOf_, tStyleOf_;   // properties -> automatic style name
    std::set<std::string> fonts_;
    std::map<uint64_t, std::string> pictures_;
    std::vector<Text> labels_;
    std::map<uint32_t, ListKind> listKinds_;
    std::map<uint32_t, std::string> listXmlId_;
    int frameN_ = 0;
    std::vector<SectionProps> sections_;   // master page i = section i
    bool pendingBreak_ = false;
    int pendingMaster_ = -1;

    static const char* ns() {
        return " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
               " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
               " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
               " xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\""
               " xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
               " xmlns:fo2=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\"";
    }

    uint32_t outColor(uint32_t c) const { return st_.themeColors ? c : printColor(pr_, c); }

    std::string fontDecls() {
        std::string s = "<office:font-face-decls>";
        std::set<std::string> all = fonts_;
        for (auto& sd : pr_.styles) all.insert(sd.font);
        for (auto& f : all) s += "<style:font-face style:name=\"" + esc(f) + "\" svg:font-family=\"'" + esc(f) + "'\"/>";
        return s + "</office:font-face-decls>";
    }

    std::string textProps(const ResolvedChar& rc, const CharFmt& f) {
        fonts_.insert(rc.font);
        std::string p = "style:font-name=\"" + esc(rc.font) + "\" fo:font-size=\"" + std::to_string(rc.size / 20.0).substr(0, 5) + "pt\"";
        if (rc.bold) p += " fo:font-weight=\"bold\"";
        if (rc.italic) p += " fo:font-style=\"italic\"";
        if (rc.underline) p += " style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"";
        if (rc.strike) p += " style:text-line-through-style=\"solid\"";
        if (rc.vert == 1) p += " style:text-position=\"super 58%\"";
        if (rc.vert == 2) p += " style:text-position=\"sub 58%\"";
        p += " fo:color=\"" + hexColor(outColor(rc.color)) + "\"";
        if (f.highlight >= 0) p += " fo:background-color=\"" + hexColor((uint32_t)f.highlight) + "\"";
        return p;
    }

    std::string textStyle(const Block& b, const CharFmt& f) {
        ResolvedChar rc = resolveChar(pr_, b.style, f);
        std::string key = textProps(rc, f);
        auto it = tStyleOf_.find(key);
        if (it != tStyleOf_.end()) return it->second;
        std::string name = "T" + std::to_string(tStyleOf_.size() + 1);
        autoStyles_ += "<style:style style:name=\"" + name + "\" style:family=\"text\"><style:text-properties " + key + "/></style:style>";
        tStyleOf_[key] = name;
        return name;
    }

    std::string paraStyle(const Block& b, bool breakBefore, int master, bool separator = false) {
        ResolvedPara rp = resolvePara(pr_, b);
        static const char* parents[] = {"Standard", "Title", "Heading_20_1", "Heading_20_2", "Heading_20_3", "Heading_20_4", "Heading_20_5", "Heading_20_6",
                                        "Quotations", "Preformatted_20_Text"};
        std::string pp = "fo:text-align=\"" + std::string(rp.align == Align::Center ? "center" : rp.align == Align::Right ? "end" : rp.align == Align::Justify ? "justify" : "start") + "\"";
        bool list = b.list.kind != ListKind::None;
        if (!list) pp += " fo:margin-left=\"" + cm(rp.indentL) + "\" fo:text-indent=\"" + cm(rp.firstLine) + "\"";
        pp += " fo:margin-right=\"" + cm(rp.indentR) + "\" fo:margin-top=\"" + cm(rp.spaceBefore) + "\" fo:margin-bottom=\"" + cm(rp.spaceAfter) + "\"";
        pp += " fo:line-height=\"" + std::to_string(rp.lineSpacing) + "%\"";
        if (rp.keepNext) pp += " fo:keep-with-next=\"always\"";
        if (rp.keepLines) pp += " fo:keep-together=\"always\"";
        if ((breakBefore || rp.pageBreakBefore) && master < 0) pp += " fo:break-before=\"page\"";
        if (rp.shade >= 0) pp += " fo:background-color=\"" + hexColor(st_.themeColors ? (uint32_t)rp.shade : 0xF2F2F2) + "\"";
        if (!separator && b.pf.ruleTop.on()) pp += " fo:border-top=\"" + foBorder(b.pf.ruleTop, b.pf.ruleColor) + "\" fo:padding-top=\"0.035cm\"";
        if (!separator && b.pf.ruleBottom.on()) pp += " fo:border-bottom=\"" + foBorder(b.pf.ruleBottom, b.pf.ruleColor) + "\" fo:padding-bottom=\"0.035cm\"";
        if (separator) {
            const char* bt = b.sepKind == 2 ? "1.1pt double" : b.sepKind == 1 ? "1.5pt solid" : "0.5pt solid";
            pp += std::string(" fo:border-bottom=\"") + bt + " " + hexColor(outColor(pr_.separator)) + "\" fo:padding-bottom=\"0.05cm\"";
        }
        ResolvedChar rc = resolveChar(pr_, b.style, CharFmt{});
        std::string key = std::string(parents[(int)b.style]) + "|" + pp + "|" + textProps(rc, CharFmt{}) + "|" + std::to_string(master);
        auto it = pStyleOf_.find(key);
        if (it != pStyleOf_.end()) return it->second;
        std::string name = "P" + std::to_string(pStyleOf_.size() + 1);
        autoStyles_ += "<style:style style:name=\"" + name + "\" style:family=\"paragraph\" style:parent-style-name=\"" + parents[(int)b.style] + "\"" +
                       (master >= 0 ? " style:master-page-name=\"MP" + std::to_string(master) + "\"" : std::string()) +
                       "><style:paragraph-properties " + pp + "/><style:text-properties " + textProps(rc, CharFmt{}) + "/></style:style>";
        pStyleOf_[key] = name;
        return name;
    }

    std::string textXml(const Text& t) {
        std::string o;
        Text cur;
        auto flush = [&] { o += esc(utf8Of(cur)); cur.clear(); };
        int spaces = 0;
        for (size_t i = 0; i <= t.size(); ++i) {
            char16_t c = i < t.size() ? t[i] : 0;
            if (c == u' ') { ++spaces; continue; }
            if (spaces) {
                // the first space is literal unless it starts the text; the rest become text:s
                bool lead = cur.empty() && o.empty();
                if (!lead) { cur += u' '; --spaces; }
                if (spaces) { flush(); o += spaces == 1 ? "<text:s/>" : "<text:s text:c=\"" + std::to_string(spaces) + "\"/>"; }
                spaces = 0;
            }
            if (i == t.size()) break;
            if (c == u'\t') { flush(); o += "<text:tab/>"; }
            else if (c == kLineBreak || c == u'\n') { flush(); o += "<text:line-break/>"; }
            else if (c == kObject || (c < 0x20)) continue;
            else cur += c;
        }
        flush();
        return o;
    }

    std::string picturePart(uint64_t media) {
        auto it = pictures_.find(media);
        if (it != pictures_.end()) return it->second;
        const Media& m = d_.media.at(media);
        std::string part = "Pictures/" + std::to_string(pictures_.size() + 1) + (m.mime == "image/jpeg" ? ".jpg" : ".png");
        pictures_[media] = part;
        return part;
    }

    std::string frameStyle(bool behind, bool pageRel, bool yPage) {
        std::string key = std::string(behind ? "b" : "f") + (pageRel ? "p" : "a") + (yPage ? "y" : "n");
        static const char* none = "";
        (void)none;
        std::string name = "fr" + key;
        if (!frameStyles_.count(name)) {
            frameStyles_.insert(name);
            autoStyles_ += "<style:style style:name=\"" + name + "\" style:family=\"graphic\"><style:graphic-properties style:wrap=\"run-through\" style:run-through=\"" +
                           (behind ? "background" : "foreground") + "\" style:vertical-pos=\"from-top\" style:vertical-rel=\"" + (yPage ? "page" : "paragraph") +
                           "\" style:horizontal-pos=\"from-left\" style:horizontal-rel=\"page\" fo:border=\"none\" fo:padding=\"0cm\"/></style:style>";
        }
        return name;
    }
    std::set<std::string> frameStyles_;

    std::string image(uint64_t media, int32_t w, int32_t h, const std::string& anchor, const std::string& extra, const std::string& style) {
        if (!d_.media.count(media)) return {};
        ++frameN_;
        return "<draw:frame draw:name=\"Image" + std::to_string(frameN_) + "\"" + (style.empty() ? "" : " draw:style-name=\"" + style + "\"") +
               " text:anchor-type=\"" + anchor + "\"" + extra + " svg:width=\"" + cm(w) + "\" svg:height=\"" + cm(h) + "\" draw:z-index=\"" +
               std::to_string(frameN_) + "\"><draw:image xlink:href=\"" + picturePart(media) +
               "\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>";
    }

    std::string runsXml(const Block& b) {
        std::string o;
        // "only here" floats ride with their paragraph (ADR-0012)
        for (auto& f : d_.floats) {
            if (f.rule != FloatRule::Here || f.anchor != b.id) continue;
            o += image(f.media, f.w, f.h, f.yFromPage ? "paragraph" : "paragraph",
                       " svg:x=\"" + cm(f.x) + "\" svg:y=\"" + cm(f.y) + "\"", frameStyle(f.behind, false, f.yFromPage));
        }
        int acc = 0;
        for (auto& r : b.runs) {
            Text t = b.text.substr((size_t)acc, (size_t)r.len);
            acc += r.len;
            std::string inner;
            if (r.fmt.img) {
                for (char16_t c : t) if (c == kObject) inner += image(r.fmt.img, r.fmt.imgW, r.fmt.imgH, "as-char", " svg:y=\"0cm\"", {});
            } else {
                inner = textXml(t);
            }
            if (inner.empty()) continue;
            std::string span = "<text:span text:style-name=\"" + textStyle(b, r.fmt) + "\">" + inner + "</text:span>";
            if (!r.fmt.link.empty()) span = "<text:a xlink:type=\"simple\" xlink:href=\"" + esc(r.fmt.link) + "\">" + span + "</text:a>";
            o += span;
        }
        return o;
    }

    std::string paragraphXml(size_t i, bool inCell) {
        const Block& b = d_.blocks[i];
        bool brk = pendingBreak_;
        int master = pendingMaster_;
        if (!inCell) { pendingBreak_ = false; pendingMaster_ = -1; }
        std::string style = paraStyle(b, brk && !inCell, inCell ? -1 : master);
        bool heading = b.style >= StyleId::H1 && b.style <= StyleId::H6;
        std::string tag = heading ? "text:h" : "text:p";
        std::string lv = heading ? " text:outline-level=\"" + std::to_string((int)b.style - (int)StyleId::H1 + 1) + "\"" : "";
        std::string p = "<" + tag + " text:style-name=\"" + style + "\"" + lv + ">" + runsXml(b) + "</" + tag + ">";
        if (b.list.kind == ListKind::None) return p;
        // every list paragraph is a list of its own that continues the first one: simple and exact
        std::string open, close;
        std::string xid;
        auto it = listXmlId_.find(b.list.id);
        std::string head = "<text:list text:style-name=\"L" + std::to_string(listIndex(b.list.id)) + "\"";
        if (it == listXmlId_.end()) {
            xid = "list" + std::to_string(b.list.id);
            listXmlId_[b.list.id] = xid;
            head += " xml:id=\"" + xid + "\"";
        } else {
            head += " text:continue-list=\"" + it->second + "\"";
        }
        open = head + ">";
        close = "</text:list>";
        for (int k = 0; k < b.list.level; ++k) { open += "<text:list-item><text:list>"; close = "</text:list></text:list-item>" + close; }
        std::string item = "<text:list-item";
        if (!xid.empty() && b.list.start > 1) item += " text:start-value=\"" + std::to_string(b.list.start) + "\"";
        return open + item + ">" + p + "</text:list-item>" + close;
    }

    int listIndex(uint32_t id) {
        int k = 1;
        for (auto& [lid, kind] : listKinds_) { if (lid == id) return k; ++k; }
        return 1;
    }

    std::string listStylesXml() {
        std::string s;
        int k = 1;
        for (auto& [id, kind] : listKinds_) {
            s += "<text:list-style style:name=\"L" + std::to_string(k++) + "\">";
            for (int lv = 1; lv <= 10; ++lv) {
                int32_t ind = pr_.listIndent * lv;
                std::string pos = "<style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\"><style:list-level-label-alignment "
                                  "text:label-followed-by=\"listtab\" text:list-tab-stop-position=\"" + cm(ind) + "\" fo:text-indent=\"-" + cm(pr_.listIndent) +
                                  "\" fo:margin-left=\"" + cm(ind) + "\"/></style:list-level-properties>";
                if (kind == ListKind::Bullet) {
                    s += "<text:list-level-style-bullet text:level=\"" + std::to_string(lv) + "\" text:bullet-char=\"" + (lv % 2 ? "\xE2\x80\xA2" : "\xE2\x97\xA6") + "\">" + pos +
                         "</text:list-level-style-bullet>";
                } else {
                    const char* f = kind == ListKind::LowerLetter ? "a" : kind == ListKind::UpperLetter ? "A" : kind == ListKind::LowerRoman ? "i"
                                    : kind == ListKind::UpperRoman ? "I" : "1";
                    s += "<text:list-level-style-number text:level=\"" + std::to_string(lv) + "\" style:num-suffix=\".\" style:num-format=\"" + f + "\">" + pos +
                         "</text:list-level-style-number>";
                }
            }
            s += "</text:list-style>";
        }
        return s;
    }

    std::string tableXml(const TableOut& t) {
        static int tn = 0;
        ++tn;
        std::string name = "Table" + std::to_string(tn);
        int32_t total = 0;
        for (int32_t w : t.grid) total += w;
        autoStyles_ += "<style:style style:name=\"" + name + "\" style:family=\"table\"><style:table-properties style:width=\"" + cm(total) +
                       "\" table:align=\"left\"/></style:style>";
        std::string o = "<table:table table:name=\"" + name + "\" table:style-name=\"" + name + "\">";
        for (size_t c = 0; c < t.grid.size(); ++c) {
            std::string cs = name + ".C" + std::to_string(c + 1);
            autoStyles_ += "<style:style style:name=\"" + cs + "\" style:family=\"table-column\"><style:table-column-properties style:column-width=\"" +
                           cm(t.grid[c]) + "\"/></style:style>";
            o += "<table:table-column table:style-name=\"" + cs + "\"/>";
        }
        bool inHeader = false;
        for (size_t r = 0; r < t.rows.size(); ++r) {
            const TableRowOut& row = t.rows[r];
            if (row.header && !inHeader && r == 0) { o += "<table:table-header-rows>"; inHeader = true; }
            if (!row.header && inHeader) { o += "</table:table-header-rows>"; inHeader = false; }
            o += "<table:table-row>";
            int col = 0;
            for (auto& c : row.cells) {
                while (col < c.col) { o += "<table:covered-table-cell/>"; ++col; }
                if (c.vmerge == 2) {
                    o += "<table:covered-table-cell/>";
                    for (int k = 1; k < c.span; ++k) o += "<table:covered-table-cell/>";
                    col += c.span;
                    continue;
                }
                std::string cs = cellStyle(c.shade, c.ref);
                o += "<table:table-cell table:style-name=\"" + cs + "\" office:value-type=\"string\"";
                if (c.span > 1) o += " table:number-columns-spanned=\"" + std::to_string(c.span) + "\"";
                if (c.rowspan > 1) o += " table:number-rows-spanned=\"" + std::to_string(c.rowspan) + "\"";
                o += ">";
                if (c.blocks.empty()) o += "<text:p/>";
                for (size_t k : c.blocks) o += paragraphXml(k, true);
                o += "</table:table-cell>";
                for (int k = 1; k < c.span; ++k) o += "<table:covered-table-cell/>";
                col += c.span;
            }
            o += "</table:table-row>";
        }
        if (inHeader) o += "</table:table-header-rows>";
        return o + "</table:table>";
    }
    // one border in XSL-FO words: "1.5pt solid #000000", "none"
    std::string foBorder(const BorderLine& l, int64_t color) {
        if (!l.on()) return "none";
        static const char* kinds[] = {"solid", "double", "dashed", "dotted"};
        char w[24];
        snprintf(w, sizeof(w), "%.4g", l.w / 8.0 * (l.kind == 1 ? 3 : 1));
        return std::string(w) + "pt " + kinds[l.kind & 3] + " " + hexColor(color >= 0 ? (uint32_t)color : outColor(pr_.text));
    }
    std::string cellStyle(int64_t shade, const CellRef& ref) {
        std::string name = shade >= 0 ? "Cell" + hexColor((uint32_t)shade).substr(1) : "Cell";
        std::string borders = "fo:border=\"0.5pt solid " + hexColor(outColor(pr_.text)) + "\"";
        if (!ref.plainBorders()) {
            borders = "fo:border-top=\"" + foBorder(ref.bT, ref.lineColor(ref.bT)) + "\" fo:border-left=\"" + foBorder(ref.bL, ref.lineColor(ref.bL)) + "\" fo:border-bottom=\"" +
                      foBorder(ref.bB, ref.lineColor(ref.bB)) + "\" fo:border-right=\"" + foBorder(ref.bR, ref.lineColor(ref.bR)) + "\"";
            auto it = cellBorderNames_.find(borders);
            if (it == cellBorderNames_.end()) it = cellBorderNames_.emplace(borders, (int)cellBorderNames_.size() + 1).first;
            name += "B" + std::to_string(it->second);
        }
        if (!cellStyles_.count(name)) {
            cellStyles_.insert(name);
            autoStyles_ += "<style:style style:name=\"" + name + "\" style:family=\"table-cell\"><style:table-cell-properties fo:padding=\"0.1cm\" " + borders +
                           (shade >= 0 ? " fo:background-color=\"" + hexColor((uint32_t)shade) + "\"" : std::string()) + "/></style:style>";
        }
        return name;
    }
    std::map<std::string, int> cellBorderNames_;
    std::set<std::string> cellStyles_;

    std::string pageFloats() {
        // page rules: a frame anchored to each page it appears on (exact in ODF, ADR-0012)
        std::string o;
        int count = std::max(1, st_.pageCount);
        for (auto& f : d_.floats) {
            if (f.rule == FloatRule::Here || !d_.media.count(f.media)) continue;
            const SectionProps& s = d_.firstSection;
            int32_t x = f.fromRight ? s.width() - f.x - f.w : f.x, y = f.fromBottom ? s.height() - f.y - f.h : f.y;
            for (int p = 1; p <= count; ++p) {
                if (!floatOnPage(f, p, count)) continue;
                o += image(f.media, f.w, f.h, "page", " text:anchor-page-number=\"" + std::to_string(p) + "\" svg:x=\"" + cm(x) + "\" svg:y=\"" + cm(y) + "\"",
                           frameStyle(f.behind, true, true));
            }
        }
        return o;
    }

    std::string bodyXml() {
        for (auto& b : d_.blocks) if (b.list.kind != ListKind::None && !listKinds_.count(b.list.id)) listKinds_[b.list.id] = b.list.kind;
        sections_.push_back(d_.firstSection);
        std::string o = pageFloats();
        for (size_t i = 0; i < d_.blocks.size(); ++i) {
            const Block& b = d_.blocks[i];
            if (b.cell.in() && b.isText()) {
                TableOut t = collectTable(d_, i, d_.firstSection.width() - d_.firstSection.marginL - d_.firstSection.marginR);
                o += tableXml(t);
                i = t.end - 1;
                continue;
            }
            switch (b.kind) {
                case BlockKind::PageBreak: pendingBreak_ = true; break;
                case BlockKind::SectionBreak:
                    sections_.push_back(b.sect);
                    pendingMaster_ = (int)sections_.size() - 1;
                    break;
                case BlockKind::Separator: {
                    bool brk = pendingBreak_;
                    int master = pendingMaster_;
                    pendingBreak_ = false;
                    pendingMaster_ = -1;
                    o += "<text:p text:style-name=\"" + paraStyle(b, brk, master, true) + "\"/>";
                    break;
                }
                default: o += paragraphXml(i, false); break;
            }
        }
        if (pendingMaster_ >= 0 || pendingBreak_) {
            Block e;
            o += "<text:p text:style-name=\"" + paraStyle(e, pendingBreak_, pendingMaster_) + "\"/>";
        }
        return o;
    }

    std::string hfXml(const Text& t, int8_t pn, bool header, int64_t color, int8_t align) {
        std::string tp = color >= 0 ? " fo:color=\"" + hexColor((uint32_t)color) + "\"" : std::string();
        std::string o;
        std::string ps = align == 0 ? "HFLeft" : align == 2 ? "HFRight" : header ? "Header" : "Footer";
        size_t i = 0;
        if (!t.empty())
            while (true) {
                size_t e = t.find(u'\n', i);
                o += "<text:p text:style-name=\"" + ps + "\"><text:span text:style-name=\"HF\">";
                // "{PAGE}" and "{PAGES}" are real fields in the file
                for (auto& p : splitPageFields(t.substr(i, e == Text::npos ? Text::npos : e - i))) {
                    if (p.field == 0) o += textXml(p.text);
                    else if (p.field == 1) o += "<text:page-number text:select-page=\"current\">1</text:page-number>";
                    else o += "<text:page-count>1</text:page-count>";
                }
                o += "</text:span></text:p>";
                if (e == Text::npos) break;
                i = e + 1;
            }
        bool here = header ? pn == 3 : (pn == 1 || pn == 2);
        if (here) o += std::string("<text:p text:style-name=\"") + (pn == 1 ? "HFCenter" : "HFRight") + "\"><text:span text:style-name=\"HF\"><text:page-number text:select-page=\"current\">1</text:page-number></text:span></text:p>";
        (void)tp;
        return o;
    }

    std::string stylesXml() {
        std::string s = std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n") + "<office:document-styles" + ns() + " office:version=\"1.3\">" + fontDecls() + "<office:styles>";
        auto sty = [&](const char* name, const char* display, const char* parent, StyleId id, int outline) {
            const StyleDef& sd = pr_.styles[(int)id];
            ResolvedChar rc = resolveChar(pr_, id, CharFmt{});
            std::string p = "<style:style style:name=\"" + std::string(name) + "\" style:display-name=\"" + display + "\" style:family=\"paragraph\"";
            if (parent) p += std::string(" style:parent-style-name=\"") + parent + "\"";
            if (outline) p += " style:default-outline-level=\"" + std::to_string(outline) + "\"";
            p += "><style:paragraph-properties fo:margin-top=\"" + cm(sd.spaceBefore) + "\" fo:margin-bottom=\"" + cm(sd.spaceAfter) + "\"" +
                 (sd.keepNext ? " fo:keep-with-next=\"always\"" : "") + "/><style:text-properties " + textProps(rc, CharFmt{}) +
                 (d_.autoHyphen && (id == StyleId::Normal || id == StyleId::Quote)
                      ? " fo:hyphenate=\"true\" fo:hyphenation-remain-char-count=\"2\" fo:hyphenation-push-char-count=\"2\"" : "") +
                 "/></style:style>";
            s += p;
        };
        sty("Standard", "Default Paragraph Style", nullptr, StyleId::Normal, 0);
        sty("Title", "Title", "Standard", StyleId::Title, 0);
        static const char* hn[] = {"Heading_20_1", "Heading_20_2", "Heading_20_3", "Heading_20_4", "Heading_20_5", "Heading_20_6"};
        static const char* hd[] = {"Heading 1", "Heading 2", "Heading 3", "Heading 4", "Heading 5", "Heading 6"};
        for (int k = 0; k < 6; ++k) sty(hn[k], hd[k], "Standard", (StyleId)((int)StyleId::H1 + k), k + 1);
        sty("Quotations", "Quotations", "Standard", StyleId::Quote, 0);
        sty("Preformatted_20_Text", "Preformatted Text", "Standard", StyleId::Code, 0);
        s += "<style:style style:name=\"Header\" style:family=\"paragraph\" style:parent-style-name=\"Standard\"><style:paragraph-properties fo:text-align=\"center\" fo:margin-bottom=\"0cm\"/></style:style>";
        s += "<style:style style:name=\"Footer\" style:family=\"paragraph\" style:parent-style-name=\"Standard\"><style:paragraph-properties fo:text-align=\"center\" fo:margin-bottom=\"0cm\"/></style:style>";
        s += "<style:style style:name=\"HFCenter\" style:family=\"paragraph\" style:parent-style-name=\"Footer\"><style:paragraph-properties fo:text-align=\"center\"/></style:style>";
        s += "<style:style style:name=\"HFRight\" style:family=\"paragraph\" style:parent-style-name=\"Footer\"><style:paragraph-properties fo:text-align=\"end\"/></style:style>";
        s += "<style:style style:name=\"HFLeft\" style:family=\"paragraph\" style:parent-style-name=\"Footer\"><style:paragraph-properties fo:text-align=\"start\"/></style:style>";
        s += "</office:styles><office:automatic-styles>";
        // one page layout and master page per section (ADR-0013)
        for (size_t k = 0; k < sections_.size(); ++k) {
            const SectionProps& sp = sections_[k];
            bool hdr = !sp.header.empty() || sp.pageNumbers == 3, ftr = !sp.footer.empty() || sp.pageNumbers == 1 || sp.pageNumbers == 2;
            // the header sits in the top margin: ODF counts it from the page edge, so the margin keeps its total size
            int32_t hgap = std::max<int32_t>(0, sp.marginT - sp.headerDist), fgap = std::max<int32_t>(0, sp.marginB - sp.footerDist);
            s += "<style:page-layout style:name=\"PL" + std::to_string(k) + "\"><style:page-layout-properties fo:page-width=\"" + cm(sp.width()) + "\" fo:page-height=\"" +
                 cm(sp.height()) + "\" style:print-orientation=\"" + (sp.landscape ? "landscape" : "portrait") + "\" fo:margin-top=\"" +
                 cm(hdr ? sp.headerDist : sp.marginT) + "\" fo:margin-bottom=\"" + cm(ftr ? sp.footerDist : sp.marginB) + "\" fo:margin-left=\"" + cm(sp.marginL) +
                 "\" fo:margin-right=\"" + cm(sp.marginR) + "\"/>";
            if (hdr) s += "<style:header-style><style:header-footer-properties fo:min-height=\"0cm\" fo:margin-bottom=\"" + cm(std::max<int32_t>(0, hgap - 280)) + "\"/></style:header-style>";
            if (ftr) s += "<style:footer-style><style:header-footer-properties fo:min-height=\"0cm\" fo:margin-top=\"" + cm(std::max<int32_t>(0, fgap - 280)) + "\"/></style:footer-style>";
            s += "</style:page-layout>";
        }
        int64_t hc = d_.firstSection.hfColor;
        s += "<style:style style:name=\"HF\" style:family=\"text\"><style:text-properties fo:font-size=\"10pt\"" +
             (hc >= 0 ? " fo:color=\"" + hexColor(outColor((uint32_t)hc)) + "\"" : std::string()) + "/></style:style>";
        s += "</office:automatic-styles><office:master-styles>";
        for (size_t k = 0; k < sections_.size(); ++k) {
            const SectionProps& sp = sections_[k];
            std::string name = k == 0 ? "Standard" : "MP" + std::to_string(k);
            s += "<style:master-page style:name=\"" + name + "\" style:page-layout-name=\"PL" + std::to_string(k) + "\">";
            bool hdr = !sp.header.empty() || sp.pageNumbers == 3, ftr = !sp.footer.empty() || sp.pageNumbers == 1 || sp.pageNumbers == 2;
            if (hdr) s += "<style:header>" + hfXml(sp.header, sp.pageNumbers, true, sp.hfColor, sp.headerAlign) + "</style:header>";
            if (hdr && sp.firstDifferent) s += "<style:header-first><text:p/></style:header-first>";
            if (ftr) s += "<style:footer>" + hfXml(sp.footer, sp.pageNumbers, false, sp.hfColor, sp.footerAlign) + "</style:footer>";
            if (ftr && sp.firstDifferent) s += "<style:footer-first><text:p/></style:footer-first>";
            s += "</style:master-page>";
        }
        s += "</office:master-styles></office:document-styles>";
        return s;
    }

    std::string meta() {
        // ADR-0010: no generator, nothing that was not filled in
        const Meta& m = d_.meta;
        std::string s;
        auto f = [&](const char* tag, const char* key) {
            std::string v = m.get(key);
            if (!v.empty()) s += std::string("<") + tag + ">" + esc(v) + "</" + tag + ">";
        };
        f("dc:title", "title");
        f("dc:subject", "subject");
        f("dc:description", "description");
        f("meta:initial-creator", "author");
        f("dc:creator", "lastModifiedBy");
        f("meta:creation-date", "created");
        f("dc:date", "modified");
        f("dc:language", "language");
        if (!m.get("keywords").empty()) s += "<meta:keyword>" + esc(m.get("keywords")) + "</meta:keyword>";
        if (!m.get("company").empty()) s += "<meta:user-defined meta:name=\"Company\">" + esc(m.get("company")) + "</meta:user-defined>";
        for (auto& c : m.custom)
            if (!c.name.empty()) s += "<meta:user-defined meta:name=\"" + esc(c.name) + "\">" + esc(c.value) + "</meta:user-defined>";
        if (s.empty()) return {};
        return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n") + "<office:document-meta" + ns() + " office:version=\"1.3\"><office:meta>" + s +
               "</office:meta></office:document-meta>";
    }
};

}  // namespace

ImportResult importOdt(const Bytes& data) {
    ImportResult res;
    Reader r(data, res);
    pugi::xml_document content;
    std::string s;
    if (zipRead(data, "content.xml", s) && content.load_buffer(s.data(), s.size())) r.columnStyles(child(content.document_element(), "automatic-styles"));
    res.ok = r.run();
    return res;
}

Bytes exportOdt(const Document& d, const ExportStyle& st) {
    Writer w(d, st);
    return w.build();
}

}  // namespace sc::fmt
