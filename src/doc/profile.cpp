#include "doc/profile.h"

#include <algorithm>
#include <cmath>

namespace sc::doc {

static double lum(uint32_t c) {
    auto ch = [](double v) { v /= 255.0; return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * ch((c >> 16) & 0xFF) + 0.7152 * ch((c >> 8) & 0xFF) + 0.0722 * ch(c & 0xFF);
}

double contrast(uint32_t a, uint32_t b) {
    double la = lum(a), lb = lum(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

bool Profile::darkPaper() const { return lum(paper) < 0.18; }

uint32_t shadeOn(uint32_t paper, uint32_t c) {
    // Light backgrounds become quiet dark tones a little above the sheet, bright and deep ones stay colours of
    // middle lightness: light text reads on all of them and a heading row still stands out.
    double r = ((c >> 16) & 0xFF) / 255.0, g = ((c >> 8) & 0xFF) / 255.0, b = (c & 0xFF) / 255.0;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b}), l = (mx + mn) / 2;
    double pr = ((paper >> 16) & 0xFF) / 255.0, pg = ((paper >> 8) & 0xFF) / 255.0, pb = (paper & 0xFF) / 255.0;
    double pl = (std::max({pr, pg, pb}) + std::min({pr, pg, pb})) / 2;
    double nl = std::clamp(pl + 0.06 + (1.0 - l) * 0.30, 0.0, 0.5);
    double chroma = mx - mn, k = std::min(1.0, 2 * nl) * 0.75;
    auto f = [&](double v) {
        double out = chroma > 0 ? nl + (v - l) / chroma * k * std::min(1.0, chroma * 4) * 0.5 : nl;
        return (uint32_t)std::lround(std::clamp(out, 0.0, 1.0) * 255);
    };
    return (f(r) << 16) | (f(g) << 8) | f(b);
}

uint32_t readableOn(uint32_t paper, uint32_t c) {
    if (contrast(paper, c) >= 3.0) return c;
    // flip lightness, keep hue
    double r = ((c >> 16) & 0xFF) / 255.0, g = ((c >> 8) & 0xFF) / 255.0, b = (c & 0xFF) / 255.0;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    double l = (mx + mn) / 2, nl = 1.0 - l;
    double k = l > 0 && l < 1 ? nl / l : 1;
    auto f = [&](double v) {
        double out = l <= 0 ? nl : (l >= 1 ? nl : std::clamp(nl + (v - l) * std::min(1.0, k), 0.0, 1.0));
        return (uint32_t)std::lround(out * 255);
    };
    return (f(r) << 16) | (f(g) << 8) | f(b);
}

uint32_t printColor(const Profile& p, uint32_t c) {
    if (!p.darkPaper()) return c;
    if (c == p.text) return 0x000000;
    if (contrast(0xFFFFFF, c) >= 3.0) return c;
    double r = ((c >> 16) & 0xFF), g = ((c >> 8) & 0xFF), b = (c & 0xFF);
    // darken towards a readable tone of the same hue
    double s = 0.45;
    return ((uint32_t)(r * s) << 16) | ((uint32_t)(g * s) << 8) | (uint32_t)(b * s);
}

Profile classicProfile() {
    Profile p;
    p.id = "classic";
    p.name = "Classic";
    p.builtin = true;
    auto& S = p.styles;
    for (auto& s : S) s = StyleDef{};
    // Serge (2026-12): the default body text is Calibri 11, as in Word
    S[(int)StyleId::Normal] = {"Calibri", 220, false, false, false, -1, Align::Left, 0, 120, 115, 0, 0, false, -1};
    S[(int)StyleId::Title] = {"Calibri", 360, true, false, false, -1, Align::Center, 0, 240, 100, 0, 0, true, -1};
    S[(int)StyleId::H1] = {"Calibri", 320, true, false, false, -1, Align::Left, 240, 120, 100, 0, 0, true, -1};
    S[(int)StyleId::H2] = {"Calibri", 260, true, false, false, -1, Align::Left, 200, 120, 100, 0, 0, true, -1};
    S[(int)StyleId::H3] = {"Calibri", 240, true, false, false, -1, Align::Left, 160, 80, 100, 0, 0, true, -1};
    S[(int)StyleId::H4] = {"Calibri", 220, true, true, false, -1, Align::Left, 160, 80, 100, 0, 0, true, -1};
    S[(int)StyleId::H5] = {"Calibri", 220, false, true, false, -1, Align::Left, 120, 60, 100, 0, 0, true, -1};
    S[(int)StyleId::H6] = {"Calibri", 220, false, false, true, -1, Align::Left, 120, 60, 100, 0, 0, true, -1};
    S[(int)StyleId::Quote] = {"Calibri", 220, false, true, false, -1, Align::Left, 60, 120, 115, 0, 567, false, -1};
    S[(int)StyleId::Code] = {"JetBrains Mono", 200, false, false, false, -1, Align::Left, 0, 0, 100, 0, 0, false, 0xF2F2F2};
    p.paper = 0xFFFFFF;
    p.text = 0x000000;
    p.link = 0x1A56A8;
    p.separator = 0x000000;
    p.heading = 0x000000;
    return p;
}

Profile nordicProfile() {
    // Nordic Night colours over the Classic styles
    Profile p = classicProfile();
    p.id = "nordic";
    p.name = "Nordic";
    auto& S = p.styles;
    S[(int)StyleId::Title].color = 0x88C0D0;
    S[(int)StyleId::H1].color = 0x88C0D0;
    S[(int)StyleId::H2].color = 0x88C0D0;
    S[(int)StyleId::H3].color = 0x8FBCBB;
    S[(int)StyleId::H4].color = 0x8FBCBB;
    S[(int)StyleId::H5].color = 0x81A1C1;
    S[(int)StyleId::H6].color = 0x81A1C1;
    S[(int)StyleId::Quote].color = 0xD8DEE9;
    S[(int)StyleId::Code].color = 0xE5E9F0;
    S[(int)StyleId::Code].shade = 0x3B4252;
    p.paper = 0x2E3440;
    p.text = 0xECEFF4;
    p.link = 0x81A1C1;
    p.separator = 0x4C566A;
    p.heading = 0x88C0D0;
    return p;
}

Profile themeColors(const Profile& theme) {
    Profile p = classicProfile();
    p.id = theme.id;
    p.name = theme.name;
    p.builtin = theme.builtin;
    p.paper = theme.paper;
    p.text = theme.text;
    p.link = theme.link;
    p.separator = theme.separator;
    p.heading = theme.heading;
    for (int i = 0; i < (int)StyleId::Count; ++i) {
        p.styles[i].color = theme.styles[i].color;
        p.styles[i].shade = theme.styles[i].shade;
    }
    return p;
}

json::Value profileToJson(const Profile& p) {
    using json::Value;
    Value v = Value::obj();
    v.set("id", Value::str(p.id));
    v.set("name", Value::str(p.name));
    v.set("paper", Value::num(p.paper));
    v.set("text", Value::num(p.text));
    v.set("link", Value::num(p.link));
    v.set("separator", Value::num(p.separator));
    v.set("listIndent", Value::num(p.listIndent));
    v.set("widowLines", Value::num(p.widowLines));
    Value st = Value::obj();
    for (int i = 0; i < (int)StyleId::Count; ++i) {
        const StyleDef& s = p.styles[i];
        Value o = Value::obj();
        o.set("font", Value::str(s.font));
        o.set("size", Value::num(s.size));
        o.set("bold", Value::boolean(s.bold));
        o.set("italic", Value::boolean(s.italic));
        o.set("underline", Value::boolean(s.underline));
        o.set("color", Value::num((double)s.color));
        o.set("align", Value::num((int)s.align));
        o.set("before", Value::num(s.spaceBefore));
        o.set("after", Value::num(s.spaceAfter));
        o.set("line", Value::num(s.lineSpacing));
        o.set("first", Value::num(s.firstLine));
        o.set("indent", Value::num(s.indentL));
        o.set("keepNext", Value::boolean(s.keepNext));
        o.set("shade", Value::num((double)s.shade));
        st.set(styleKey((StyleId)i), o);
    }
    v.set("styles", st);
    return v;
}

bool profileFromJson(const json::Value& v, Profile& p) {
    if (v.t != json::Value::T::Obj) return false;
    p.id = v.getStr("id", p.id);
    p.name = v.getStr("name", p.name);
    p.builtin = false;
    p.paper = (uint32_t)v.getNum("paper", p.paper);
    p.text = (uint32_t)v.getNum("text", p.text);
    p.link = (uint32_t)v.getNum("link", p.link);
    p.separator = (uint32_t)v.getNum("separator", p.separator);
    p.listIndent = (int32_t)v.getNum("listIndent", p.listIndent);
    p.widowLines = (int)v.getNum("widowLines", p.widowLines);
    if (const json::Value* st = v.get("styles")) {
        for (int i = 0; i < (int)StyleId::Count; ++i) {
            const json::Value* o = st->get(styleKey((StyleId)i));
            if (!o) continue;
            StyleDef& s = p.styles[i];
            s.font = o->getStr("font", s.font);
            s.size = (int32_t)o->getNum("size", s.size);
            s.bold = o->getBool("bold", s.bold);
            s.italic = o->getBool("italic", s.italic);
            s.underline = o->getBool("underline", s.underline);
            s.color = (int64_t)o->getNum("color", (double)s.color);
            s.align = (Align)(int)o->getNum("align", (int)s.align);
            s.spaceBefore = (int32_t)o->getNum("before", s.spaceBefore);
            s.spaceAfter = (int32_t)o->getNum("after", s.spaceAfter);
            s.lineSpacing = (int32_t)o->getNum("line", s.lineSpacing);
            s.firstLine = (int32_t)o->getNum("first", s.firstLine);
            s.indentL = (int32_t)o->getNum("indent", s.indentL);
            s.keepNext = o->getBool("keepNext", s.keepNext);
            s.shade = (int64_t)o->getNum("shade", (double)s.shade);
        }
    }
    return true;
}

ResolvedChar resolveChar(const Profile& p, StyleId sid, const CharFmt& f) {
    const StyleDef& s = p.styles[(int)sid];
    ResolvedChar r;
    r.font = f.font.empty() ? s.font : f.font;
    r.size = f.size > 0 ? f.size : s.size;
    r.bold = f.bold >= 0 ? f.bold == 1 : s.bold;
    r.italic = f.italic >= 0 ? f.italic == 1 : s.italic;
    r.underline = f.underline >= 0 ? f.underline == 1 : s.underline;
    r.strike = f.strike == 1;
    r.vert = f.vert > 0 ? f.vert : 0;
    r.link = !f.link.empty();
    if (f.color >= 0) r.color = (uint32_t)f.color;
    else if (r.link) r.color = p.link;
    else r.color = s.color >= 0 ? (uint32_t)s.color : p.text;
    if (r.link && f.underline < 0) r.underline = true;
    r.highlight = f.highlight;
    return r;
}

ResolvedPara resolvePara(const Profile& p, const Block& b) {
    const StyleDef& s = p.styles[(int)b.style];
    ResolvedPara r;
    const ParaFmt& f = b.pf;
    r.align = f.align != Align::Unset ? f.align : s.align;
    r.indentL = f.indentL != kUnset ? f.indentL : s.indentL;
    r.indentR = f.indentR != kUnset ? f.indentR : 0;
    r.firstLine = f.firstLine != kUnset ? f.firstLine : s.firstLine;
    r.spaceBefore = f.spaceBefore != kUnset ? f.spaceBefore : s.spaceBefore;
    r.spaceAfter = f.spaceAfter != kUnset ? f.spaceAfter : s.spaceAfter;
    r.lineSpacing = f.lineSpacing != kUnset ? f.lineSpacing : s.lineSpacing;
    r.keepNext = f.keepNext >= 0 ? f.keepNext == 1 : s.keepNext;
    r.keepLines = f.keepLines == 1;
    r.pageBreakBefore = f.pageBreakBefore == 1;
    r.shade = s.shade;
    if (b.list.kind != ListKind::None) {
        int32_t ind = p.listIndent * (b.list.level + 1);
        if (f.indentL == kUnset) r.indentL = s.indentL + ind;
        if (f.firstLine == kUnset) r.firstLine = -p.listIndent;   // hanging: the marker sits in the hang
        if (f.spaceAfter == kUnset) r.spaceAfter = std::min(r.spaceAfter, (int32_t)60);
    }
    return r;
}

}  // namespace sc::doc
