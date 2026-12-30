#include "doc/serialize.h"

#include <algorithm>
#include <set>

#include "formats/image.h"

namespace sc::doc {

using json::Value;

namespace {

Value fmtToJson(const CharFmt& f) {
    Value o = Value::obj();
    if (f.bold >= 0) o.set("b", Value::num(f.bold));
    if (f.italic >= 0) o.set("i", Value::num(f.italic));
    if (f.underline >= 0) o.set("u", Value::num(f.underline));
    if (f.strike >= 0) o.set("s", Value::num(f.strike));
    if (f.vert >= 0) o.set("v", Value::num(f.vert));
    if (f.size > 0) o.set("sz", Value::num(f.size));
    if (f.color >= 0) o.set("c", Value::num((double)f.color));
    if (f.highlight >= 0) o.set("hl", Value::num((double)f.highlight));
    if (!f.font.empty()) o.set("f", Value::str(f.font));
    if (!f.link.empty()) o.set("a", Value::str(f.link));
    if (f.img) {
        o.set("img", Value::num((double)f.img));
        o.set("iw", Value::num(f.imgW));
        o.set("ih", Value::num(f.imgH));
    }
    return o;
}

void fmtFromJson(const Value& o, CharFmt& f) {
    f = {};
    if (o.t != Value::T::Obj) return;
    f.bold = (int8_t)o.getNum("b", -1);
    f.italic = (int8_t)o.getNum("i", -1);
    f.underline = (int8_t)o.getNum("u", -1);
    f.strike = (int8_t)o.getNum("s", -1);
    f.vert = (int8_t)o.getNum("v", -1);
    f.size = (int32_t)o.getNum("sz", 0);
    f.color = (int64_t)o.getNum("c", -1);
    f.highlight = (int64_t)o.getNum("hl", -1);
    f.font = o.getStr("f");
    f.link = o.getStr("a");
    f.img = (uint64_t)o.getNum("img", 0);
    f.imgW = (int32_t)o.getNum("iw", 0);
    f.imgH = (int32_t)o.getNum("ih", 0);
}

void setInt(Value& o, const char* k, int32_t v) { if (v != kUnset) o.set(k, Value::num(v)); }
int32_t getInt(const Value& o, const char* k) { const Value* x = o.get(k); return x ? (int32_t)x->n : kUnset; }

const char* kindKey(BlockKind k) {
    switch (k) {
        case BlockKind::Separator: return "sep";
        case BlockKind::PageBreak: return "pagebreak";
        case BlockKind::SectionBreak: return "section";
        default: return "p";
    }
}
BlockKind kindFrom(const std::string& s) {
    if (s == "sep") return BlockKind::Separator;
    if (s == "pagebreak") return BlockKind::PageBreak;
    if (s == "section") return BlockKind::SectionBreak;
    return BlockKind::Paragraph;
}

}  // namespace

Value floatToJson(const Float& f) {
    Value o = Value::obj();
    o.set("id", Value::num((double)f.id));
    if (f.kind) o.set("k", Value::num(f.kind));
    o.set("m", Value::num((double)f.media));
    o.set("r", Value::num((int)f.rule));
    if (f.anchor) o.set("a", Value::num((double)f.anchor));
    if (f.yFromPage) o.set("yp", Value::boolean(true));
    if (f.rule == FloatRule::Page) o.set("pg", Value::num(f.page));
    if (!f.pages.empty()) o.set("ps", Value::str(f.pages));
    o.set("x", Value::num(f.x));
    o.set("y", Value::num(f.y));
    o.set("w", Value::num(f.w));
    o.set("h", Value::num(f.h));
    if (f.fromRight) o.set("fr", Value::boolean(true));
    if (f.fromBottom) o.set("fb", Value::boolean(true));
    if (f.behind) o.set("bh", Value::boolean(true));
    if (!f.name.empty()) o.set("n", Value::str(f.name));
    return o;
}

bool floatFromJson(const Value& o, Float& f) {
    f = {};
    if (o.t != Value::T::Obj) return false;
    f.id = (uint64_t)o.getNum("id", 0);
    f.kind = (uint8_t)o.getNum("k", 0);
    f.media = (uint64_t)o.getNum("m", 0);
    f.rule = (FloatRule)std::clamp((int)o.getNum("r", 0), 0, (int)FloatRule::Odd);
    f.anchor = (uint64_t)o.getNum("a", 0);
    f.yFromPage = o.getBool("yp");
    f.page = (int32_t)o.getNum("pg", 1);
    f.pages = o.getStr("ps");
    f.x = (int32_t)o.getNum("x", 0);
    f.y = (int32_t)o.getNum("y", 0);
    f.w = (int32_t)o.getNum("w", 0);
    f.h = (int32_t)o.getNum("h", 0);
    f.fromRight = o.getBool("fr");
    f.fromBottom = o.getBool("fb");
    f.behind = o.getBool("bh");
    f.name = o.getStr("n");
    return f.media != 0 && f.w > 0 && f.h > 0;
}

Value mediaToJson(uint64_t id, const Media& m) {
    Value o = Value::obj();
    o.set("id", Value::num((double)id));
    o.set("mime", Value::str(m.mime));
    o.set("w", Value::num(m.pxW));
    o.set("h", Value::num(m.pxH));
    o.set("data", Value::str(img::base64(m.data)));
    return o;
}

bool mediaFromJson(const Value& o, uint64_t& id, Media& m) {
    if (o.t != Value::T::Obj) return false;
    id = (uint64_t)o.getNum("id", 0);
    m.mime = o.getStr("mime");
    m.pxW = (int32_t)o.getNum("w", 0);
    m.pxH = (int32_t)o.getNum("h", 0);
    m.data = img::unbase64(o.getStr("data"));
    return id != 0 && !m.data.empty();
}

Value sectionToJson(const SectionProps& s) {
    Value o = Value::obj();
    o.set("w", Value::num(s.pageW));
    o.set("h", Value::num(s.pageH));
    o.set("land", Value::boolean(s.landscape));
    Value m = Value::arr();
    m.push(Value::num(s.marginT)).push(Value::num(s.marginB)).push(Value::num(s.marginL)).push(Value::num(s.marginR));
    o.set("m", m);
    o.set("hd", Value::num(s.headerDist));
    o.set("fd", Value::num(s.footerDist));
    if (!s.header.empty()) o.set("header", Value::str(utf8Of(s.header)));
    if (!s.footer.empty()) o.set("footer", Value::str(utf8Of(s.footer)));
    if (s.headerAlign != 1) o.set("ha", Value::num(s.headerAlign));
    if (s.footerAlign != 1) o.set("fa", Value::num(s.footerAlign));
    if (s.pageNumbers) o.set("pn", Value::num(s.pageNumbers));
    if (s.firstDifferent) o.set("first", Value::boolean(true));
    if (s.hfColor >= 0) o.set("hfc", Value::num((double)s.hfColor));
    return o;
}

void sectionFromJson(const Value& o, SectionProps& s) {
    s = {};
    if (o.t != Value::T::Obj) return;
    s.pageW = (int32_t)o.getNum("w", s.pageW);
    s.pageH = (int32_t)o.getNum("h", s.pageH);
    s.landscape = o.getBool("land");
    if (const Value* m = o.get("m"); m && m->a.size() == 4) {
        s.marginT = (int32_t)m->a[0].n;
        s.marginB = (int32_t)m->a[1].n;
        s.marginL = (int32_t)m->a[2].n;
        s.marginR = (int32_t)m->a[3].n;
    }
    s.headerDist = (int32_t)o.getNum("hd", s.headerDist);
    s.footerDist = (int32_t)o.getNum("fd", s.footerDist);
    s.header = textOf(o.getStr("header"));
    s.footer = textOf(o.getStr("footer"));
    s.headerAlign = (int8_t)std::clamp((int)o.getNum("ha", 1), 0, 2);
    s.footerAlign = (int8_t)std::clamp((int)o.getNum("fa", 1), 0, 2);
    s.pageNumbers = (int8_t)o.getNum("pn", 0);
    s.firstDifferent = o.getBool("first");
    s.hfColor = (int64_t)o.getNum("hfc", -1);
}

Value blockToJson(const Block& b) {
    Value o = Value::obj();
    o.set("t", Value::str(kindKey(b.kind)));
    o.set("id", Value::num((double)b.id));
    if (b.kind == BlockKind::Separator) o.set("sk", Value::num(b.sepKind));
    if (b.kind == BlockKind::SectionBreak) o.set("props", sectionToJson(b.sect));
    if (b.kind != BlockKind::Paragraph) return o;
    if (b.style != StyleId::Normal) o.set("style", Value::str(styleKey(b.style)));
    o.set("text", Value::str(utf8Of(b.text)));
    Value runs = Value::arr();
    for (auto& r : b.runs) {
        Value e = Value::arr();
        e.push(Value::num(r.len));
        if (!r.fmt.empty()) e.push(fmtToJson(r.fmt));
        runs.push(e);
    }
    o.set("runs", runs);
    if (!b.pf.empty()) {
        Value p = Value::obj();
        if (b.pf.align != Align::Unset) p.set("align", Value::num((int)b.pf.align));
        setInt(p, "il", b.pf.indentL);
        setInt(p, "ir", b.pf.indentR);
        setInt(p, "fl", b.pf.firstLine);
        setInt(p, "sb", b.pf.spaceBefore);
        setInt(p, "sa", b.pf.spaceAfter);
        setInt(p, "ls", b.pf.lineSpacing);
        if (b.pf.keepNext >= 0) p.set("kn", Value::num(b.pf.keepNext));
        if (b.pf.keepLines >= 0) p.set("kl", Value::num(b.pf.keepLines));
        if (b.pf.pageBreakBefore >= 0) p.set("pb", Value::num(b.pf.pageBreakBefore));
        if (b.pf.ruleTop.on()) p.set("rt", Value::num(b.pf.ruleTop.w + 256 * b.pf.ruleTop.kind));
        if (b.pf.ruleBottom.on()) p.set("rb", Value::num(b.pf.ruleBottom.w + 256 * b.pf.ruleBottom.kind));
        if (b.pf.ruleColor >= 0) p.set("rc", Value::num((double)b.pf.ruleColor));
        if (!b.pf.tabs.empty()) {
            Value tabs = Value::arr();
            for (auto& t : b.pf.tabs) {
                Value x = Value::arr();
                x.push(Value::num(t.pos)).push(Value::num(t.kind));
                tabs.push(x);
            }
            p.set("tabs", tabs);
        }
        o.set("pf", p);
    }
    if (b.list.kind != ListKind::None) {
        Value l = Value::obj();
        l.set("k", Value::num((int)b.list.kind));
        l.set("lv", Value::num(b.list.level));
        l.set("id", Value::num(b.list.id));
        if (b.list.start != 1) l.set("st", Value::num(b.list.start));
        o.set("list", l);
    }
    if (b.cell.in()) {
        Value c = Value::obj();
        c.set("t", Value::num(b.cell.table));
        c.set("r", Value::num(b.cell.row));
        c.set("c", Value::num(b.cell.col));
        if (b.cell.span != 1) c.set("s", Value::num(b.cell.span));
        if (b.cell.vmerge) c.set("v", Value::num(b.cell.vmerge));
        if (b.cell.width) c.set("w", Value::num(b.cell.width));
        if (b.cell.shade >= 0) c.set("sh", Value::num((double)b.cell.shade));
        if (b.cell.header) c.set("h", Value::num(1));
        if (!b.cell.plainBorders()) {
            Value bd = Value::arr();
            for (const BorderLine* r : {&b.cell.bT, &b.cell.bL, &b.cell.bB, &b.cell.bR}) bd.push(Value::num(r->w + 256 * r->kind));
            c.set("bd", bd);
            if (b.cell.bColor >= 0) c.set("bc", Value::num((double)b.cell.bColor));
            if (b.cell.bT.color >= 0 || b.cell.bL.color >= 0 || b.cell.bB.color >= 0 || b.cell.bR.color >= 0) {
                Value bs = Value::arr();
                for (const BorderLine* r : {&b.cell.bT, &b.cell.bL, &b.cell.bB, &b.cell.bR}) bs.push(Value::num(r->color));
                c.set("bs", bs);
            }
        }
        o.set("cell", c);
    }
    return o;
}

bool blockFromJson(const Value& o, Block& b) {
    b = {};
    if (o.t != Value::T::Obj) return false;
    b.kind = kindFrom(o.getStr("t", "p"));
    b.id = (uint64_t)o.getNum("id", 0);
    b.sepKind = (int8_t)o.getNum("sk", 0);
    if (const Value* c = o.get("cell")) {
        b.cell.table = (uint32_t)c->getNum("t", 0);
        b.cell.row = (uint16_t)c->getNum("r", 0);
        b.cell.col = (uint16_t)c->getNum("c", 0);
        b.cell.span = (uint16_t)std::max(1.0, c->getNum("s", 1));
        b.cell.vmerge = (int8_t)c->getNum("v", 0);
        b.cell.width = (int32_t)c->getNum("w", 0);
        b.cell.shade = (int64_t)c->getNum("sh", -1);
        b.cell.header = c->getNum("h", 0) != 0;
        if (const Value* bd = c->get("bd"); bd && bd->a.size() == 4) {
            BorderLine* to[4] = {&b.cell.bT, &b.cell.bL, &b.cell.bB, &b.cell.bR};
            for (int k = 0; k < 4; ++k) { int v = (int)bd->a[(size_t)k].n; *to[k] = BorderLine{(uint8_t)(v & 255), (uint8_t)((v >> 8) & 3)}; }
            b.cell.bColor = (int64_t)c->getNum("bc", -1);
            if (const Value* bs = c->get("bs"); bs && bs->a.size() == 4)
                for (int k = 0; k < 4; ++k) to[k]->color = (int32_t)bs->a[(size_t)k].n;
        }
    }
    if (const Value* p = o.get("props")) sectionFromJson(*p, b.sect);
    if (b.kind != BlockKind::Paragraph) return true;
    b.style = styleFromKey(o.getStr("style", "normal"));
    b.text = textOf(o.getStr("text"));
    if (const Value* runs = o.get("runs")) {
        for (auto& e : runs->a) {
            if (e.a.empty()) continue;
            Run r;
            r.len = (int32_t)e.a[0].n;
            if (e.a.size() > 1) fmtFromJson(e.a[1], r.fmt);
            b.runs.push_back(r);
        }
    }
    normalizeRuns(b);
    if (const Value* p = o.get("pf")) {
        b.pf.align = p->get("align") ? (Align)(int)p->getNum("align") : Align::Unset;
        b.pf.indentL = getInt(*p, "il");
        b.pf.indentR = getInt(*p, "ir");
        b.pf.firstLine = getInt(*p, "fl");
        b.pf.spaceBefore = getInt(*p, "sb");
        b.pf.spaceAfter = getInt(*p, "sa");
        b.pf.lineSpacing = getInt(*p, "ls");
        b.pf.keepNext = (int8_t)p->getNum("kn", -1);
        b.pf.keepLines = (int8_t)p->getNum("kl", -1);
        b.pf.pageBreakBefore = (int8_t)p->getNum("pb", -1);
        auto rule = [&](const char* k) { int v = (int)p->getNum(k, 0); return BorderLine{(uint8_t)(v & 255), (uint8_t)((v >> 8) & 3)}; };
        b.pf.ruleTop = rule("rt");
        b.pf.ruleBottom = rule("rb");
        b.pf.ruleColor = (int64_t)p->getNum("rc", -1);
        if (const Value* tabs = p->get("tabs"))
            for (auto& x : tabs->a)
                if (x.a.size() == 2) b.pf.tabs.push_back({(int32_t)x.a[0].n, (int8_t)x.a[1].n});
    }
    if (const Value* l = o.get("list")) {
        b.list.kind = (ListKind)(int)l->getNum("k", 0);
        b.list.level = (uint8_t)std::clamp((int)l->getNum("lv", 0), 0, 8);
        b.list.id = (uint32_t)l->getNum("id", 0);
        b.list.start = (int32_t)l->getNum("st", 1);
    }
    return true;
}

Value metaToJson(const Meta& m) {
    Value o = Value::obj();
    Value f = Value::obj();
    for (auto& [k, v] : m.fields) f.set(k, Value::str(v));
    o.set("fields", f);
    Value c = Value::arr();
    for (auto& p : m.custom) {
        Value x = Value::obj();
        x.set("name", Value::str(p.name));
        x.set("type", Value::str(p.type));
        x.set("value", Value::str(p.value));
        c.push(x);
    }
    o.set("custom", c);
    return o;
}

void metaFromJson(const Value& o, Meta& m) {
    m = {};
    if (const Value* f = o.get("fields"))
        for (auto& [k, v] : f->o)
            if (v.t == Value::T::Str && !v.s.empty()) m.fields[k] = v.s;
    if (const Value* c = o.get("custom"))
        for (auto& x : c->a) m.custom.push_back({x.getStr("name"), x.getStr("type", "text"), x.getStr("value")});
}

std::string documentToJson(const Document& d, bool withMedia) {
    Value o = Value::obj();
    o.set("v", Value::num(1));
    o.set("profile", Value::num((int)d.profile));
    o.set("customProfile", Value::str(d.customProfile));
    if (d.autoHyphen) o.set("hyph", Value::num(1));
    o.set("nextId", Value::num((double)d.nextId));
    o.set("section", sectionToJson(d.firstSection));
    o.set("meta", metaToJson(d.meta));
    Value body = Value::arr();
    for (auto& b : d.blocks) body.push(blockToJson(b));
    o.set("body", body);
    if (!d.floats.empty()) {
        Value fl = Value::arr();
        for (auto& f : d.floats) fl.push(floatToJson(f));
        o.set("floats", fl);
    }
    if (withMedia && !d.media.empty()) {
        Value md = Value::arr();
        for (auto& [id, m] : d.media) md.push(mediaToJson(id, m));
        o.set("media", md);
    }
    return json::write(o);
}

bool documentFromJson(const std::string& text, Document& d) {
    Value o;
    if (!json::parse(text, o) || o.t != Value::T::Obj) return false;
    if (o.getNum("v", 0) > 1) return false;   // written by a newer Scrolls
    d = {};
    d.profile = (ProfileMode)(int)o.getNum("profile", 1);
    d.customProfile = o.getStr("customProfile", "nordic");
    d.autoHyphen = o.getNum("hyph", 0) != 0;
    d.nextId = (uint64_t)o.getNum("nextId", 1);
    if (const Value* s = o.get("section")) sectionFromJson(*s, d.firstSection);
    if (const Value* m = o.get("meta")) metaFromJson(*m, d.meta);
    if (const Value* body = o.get("body")) {
        for (auto& x : body->a) {
            Block b;
            if (blockFromJson(x, b)) d.blocks.push_back(std::move(b));
        }
    }
    if (const Value* fl = o.get("floats"))
        for (auto& x : fl->a) {
            Float f;
            if (floatFromJson(x, f)) d.floats.push_back(std::move(f));
        }
    if (const Value* md = o.get("media"))
        for (auto& x : md->a) {
            uint64_t id;
            Media m;
            if (mediaFromJson(x, id, m)) d.media[id] = std::move(m);
        }
    for (auto& f : d.floats) d.nextId = std::max(d.nextId, f.id + 1);
    for (auto& [id, m] : d.media) d.nextId = std::max(d.nextId, id + 1);
    for (auto& b : d.blocks) {
        if (b.id == 0 || b.id >= d.nextId) b.id = b.id ? b.id : d.nextId;
        d.nextId = std::max(d.nextId, b.id + 1);
        b.version = ++d.verSeq;
    }
    d.ensureNotEmpty();
    return true;
}

std::string blocksToJson(const std::vector<Block>& blocks, const std::map<uint64_t, Media>* media) {
    Value arr = Value::arr();
    std::set<uint64_t> used;
    for (auto& b : blocks) {
        arr.push(blockToJson(b));
        for (auto& r : b.runs) if (r.fmt.img) used.insert(r.fmt.img);
    }
    Value o = Value::obj();
    o.set("scrollsFragment", Value::num(1));
    o.set("blocks", arr);
    if (media && !used.empty()) {
        Value md = Value::arr();
        for (uint64_t id : used) {
            auto it = media->find(id);
            if (it != media->end()) md.push(mediaToJson(id, it->second));
        }
        o.set("media", md);
    }
    return json::write(o);
}

bool blocksFromJson(const std::string& text, std::vector<Block>& out, std::map<uint64_t, Media>* media) {
    Value o;
    if (!json::parse(text, o)) return false;
    const Value* arr = o.get("blocks");
    if (!arr) return false;
    out.clear();
    for (auto& x : arr->a) {
        Block b;
        if (blockFromJson(x, b)) out.push_back(std::move(b));
    }
    if (media)
        if (const Value* md = o.get("media"))
            for (auto& x : md->a) {
                uint64_t id;
                Media m;
                if (mediaFromJson(x, id, m)) (*media)[id] = std::move(m);
            }
    return true;
}

std::string opsToJson(const std::vector<Op>& ops) {
    Value arr = Value::arr();
    for (auto& op : ops) {
        Value o = Value::obj();
        o.set("k", Value::num((int)op.kind));
        switch (op.kind) {
            case Op::Replace: {
                o.set("i", Value::num(op.index));
                o.set("rm", Value::num((double)op.removed.size()));
                Value ins = Value::arr();
                for (auto& b : op.inserted) ins.push(blockToJson(b));
                o.set("ins", ins);
                break;
            }
            case Op::SetMeta: o.set("meta", metaToJson(op.metaNew)); break;
            case Op::SetSection: o.set("sect", sectionToJson(op.sectNew)); break;
            case Op::SetProfile:
                o.set("p", Value::num((int)op.profNew));
                o.set("c", Value::str(op.customNew));
                break;
            case Op::SetHyphen: o.set("h", Value::num(op.hyphNew ? 1 : 0)); break;
            case Op::SetFloats: {
                Value fl = Value::arr();
                for (auto& f : op.floatsNew) fl.push(floatToJson(f));
                o.set("fl", fl);
                break;
            }
        }
        arr.push(o);
    }
    return json::write(arr);
}

// Journal replay needs only the forward direction: removed blocks are rebuilt as placeholders of the right count.
bool opsFromJson(const std::string& text, std::vector<Op>& out) {
    Value arr;
    if (!json::parse(text, arr) || arr.t != Value::T::Arr) return false;
    out.clear();
    for (auto& o : arr.a) {
        Op op;
        op.kind = (Op::Kind)(int)o.getNum("k", 0);
        switch (op.kind) {
            case Op::Replace: {
                op.index = (int)o.getNum("i", 0);
                op.removed.resize((size_t)o.getNum("rm", 0));
                if (const Value* ins = o.get("ins"))
                    for (auto& x : ins->a) {
                        Block b;
                        if (!blockFromJson(x, b)) return false;
                        op.inserted.push_back(std::move(b));
                    }
                break;
            }
            case Op::SetMeta: if (const Value* m = o.get("meta")) metaFromJson(*m, op.metaNew); break;
            case Op::SetSection: if (const Value* s = o.get("sect")) sectionFromJson(*s, op.sectNew); break;
            case Op::SetProfile:
                op.profNew = (ProfileMode)(int)o.getNum("p", 1);
                op.customNew = o.getStr("c");
                break;
            case Op::SetHyphen: op.hyphNew = o.getNum("h", 0) != 0; break;
            case Op::SetFloats:
                if (const Value* fl = o.get("fl"))
                    for (auto& x : fl->a) {
                        Float f;
                        if (floatFromJson(x, f)) op.floatsNew.push_back(std::move(f));
                    }
                break;
            default: return false;
        }
        out.push_back(std::move(op));
    }
    return true;
}

}  // namespace sc::doc
