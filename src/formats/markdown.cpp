// Markdown import (md4c) and export (CommonMark + GFM tables) (ADR-0009).
#include <algorithm>
#include <cstring>

#include "doc/lists.h"
#include "formats/formats.h"
#include "md4c.h"

namespace sc::fmt {

using namespace doc;

namespace {

struct MdBuilder {
    Document& d;
    ImportReport& rep;
    std::vector<CharFmt> spans{CharFmt{}};
    struct ListCtx { ListKind kind; uint32_t id; int start; };
    std::vector<ListCtx> lists;
    int quote = 0;
    bool inCode = false, inTable = false, inImage = false;
    bool rowStarted = false, firstCell = true;
    Block* cur = nullptr;
    bool liFresh = false;
    uint32_t nextList = 1;

    MdBuilder(Document& doc, ImportReport& r) : d(doc), rep(r) {}

    Block& start(StyleId s) {
        d.blocks.push_back(d.makeParagraph({}, s));
        cur = &d.blocks.back();
        if (quote && s == StyleId::Normal) cur->style = StyleId::Quote;
        if (!lists.empty()) {
            auto& l = lists.back();
            cur->list = {l.kind, (uint8_t)std::min<size_t>(8, lists.size() - 1), l.id, l.start};
        }
        return *cur;
    }
    void text(const Text& t) {
        if (inImage) return;
        if (!cur) start(StyleId::Normal);
        insertText(*cur, cur->length(), t, spans.back());
    }
};

int enterBlock(MD_BLOCKTYPE t, void* detail, void* u) {
    auto* b = static_cast<MdBuilder*>(u);
    switch (t) {
        case MD_BLOCK_QUOTE: b->quote++; break;
        case MD_BLOCK_UL: b->lists.push_back({ListKind::Bullet, b->nextList++, 1}); break;
        case MD_BLOCK_OL: {
            auto* od = static_cast<MD_BLOCK_OL_DETAIL*>(detail);
            b->lists.push_back({ListKind::Decimal, b->nextList++, od ? (int)od->start : 1});
            break;
        }
        case MD_BLOCK_LI: b->start(StyleId::Normal); b->liFresh = true; break;
        case MD_BLOCK_HR: {
            Block s;
            s.id = b->d.newId();
            s.kind = BlockKind::Separator;
            b->d.blocks.push_back(s);
            b->cur = nullptr;
            break;
        }
        case MD_BLOCK_H: {
            auto* hd = static_cast<MD_BLOCK_H_DETAIL*>(detail);
            int lv = hd ? (int)hd->level : 1;
            b->start((StyleId)((int)StyleId::H1 + std::clamp(lv, 1, 6) - 1));
            b->liFresh = false;
            break;
        }
        case MD_BLOCK_CODE: b->inCode = true; b->start(StyleId::Code); b->liFresh = false; break;
        case MD_BLOCK_P:
            if (b->liFresh && b->cur && b->cur->text.empty()) b->liFresh = false;
            else b->start(StyleId::Normal);
            break;
        case MD_BLOCK_TABLE: b->inTable = true; b->rep.add("tables"); break;
        case MD_BLOCK_TR: b->start(StyleId::Normal); b->firstCell = true; break;
        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
            if (!b->firstCell) b->text(u"\t");
            b->firstCell = false;
            break;
        case MD_BLOCK_HTML: b->start(StyleId::Normal); break;
        default: break;
    }
    return 0;
}

int leaveBlock(MD_BLOCKTYPE t, void*, void* u) {
    auto* b = static_cast<MdBuilder*>(u);
    switch (t) {
        case MD_BLOCK_QUOTE: b->quote--; break;
        case MD_BLOCK_UL:
        case MD_BLOCK_OL: if (!b->lists.empty()) b->lists.pop_back(); b->cur = nullptr; break;
        case MD_BLOCK_CODE:
            b->inCode = false;
            // a code block ends with a newline: drop the empty last line
            if (b->cur && b->cur->style == StyleId::Code && b->cur->text.empty() && b->d.blocks.size() > 1) b->d.blocks.pop_back();
            b->cur = nullptr;
            break;
        case MD_BLOCK_TABLE: b->inTable = false; b->cur = nullptr; break;
        case MD_BLOCK_P:
        case MD_BLOCK_H:
        case MD_BLOCK_LI: b->cur = nullptr; b->liFresh = false; break;
        default: break;
    }
    return 0;
}

int enterSpan(MD_SPANTYPE t, void* detail, void* u) {
    auto* b = static_cast<MdBuilder*>(u);
    CharFmt f = b->spans.back();
    switch (t) {
        case MD_SPAN_EM: f.italic = 1; break;
        case MD_SPAN_STRONG: f.bold = 1; break;
        case MD_SPAN_DEL: f.strike = 1; break;
        case MD_SPAN_U: f.underline = 1; break;
        case MD_SPAN_CODE: f.font = "JetBrains Mono"; break;
        case MD_SPAN_A: {
            auto* a = static_cast<MD_SPAN_A_DETAIL*>(detail);
            if (a && a->href.text) f.link.assign(a->href.text, a->href.size);
            break;
        }
        case MD_SPAN_IMG: b->inImage = true; b->rep.add("images"); break;
        default: break;
    }
    b->spans.push_back(f);
    return 0;
}

int leaveSpan(MD_SPANTYPE t, void*, void* u) {
    auto* b = static_cast<MdBuilder*>(u);
    if (t == MD_SPAN_IMG) b->inImage = false;
    if (b->spans.size() > 1) b->spans.pop_back();
    return 0;
}

int onText(MD_TEXTTYPE t, const MD_CHAR* s, MD_SIZE n, void* u) {
    auto* b = static_cast<MdBuilder*>(u);
    std::string str(s, n);
    switch (t) {
        case MD_TEXT_SOFTBR: b->text(u" "); break;
        case MD_TEXT_BR: b->text(Text(1, kLineBreak)); break;
        case MD_TEXT_NULLCHAR: b->text(u"�"); break;
        case MD_TEXT_ENTITY: {
            static const std::pair<const char*, const char16_t*> ents[] = {{"&amp;", u"&"}, {"&lt;", u"<"}, {"&gt;", u">"},
                                                                           {"&quot;", u"\""}, {"&nbsp;", u" "}, {"&mdash;", u"—"},
                                                                           {"&ndash;", u"–"}, {"&laquo;", u"«"}, {"&raquo;", u"»"}};
            for (auto& [k, v] : ents) if (str == k) { b->text(v); return 0; }
            if (str.size() > 3 && str[1] == '#') {
                bool hex = str[2] == 'x' || str[2] == 'X';
                unsigned long cp = strtoul(str.c_str() + (hex ? 3 : 2), nullptr, hex ? 16 : 10);
                Text tt;
                appendCodePoint(tt, (char32_t)cp);
                b->text(tt);
                return 0;
            }
            b->text(textOf(str));
            break;
        }
        default: {
            if (b->inCode) {
                // code text arrives line by line with '\n'
                size_t p = 0;
                while (true) {
                    size_t nl = str.find('\n', p);
                    b->text(textOf(str.substr(p, nl == std::string::npos ? std::string::npos : nl - p)));
                    if (nl == std::string::npos) break;
                    b->start(StyleId::Code);
                    p = nl + 1;
                }
            } else {
                b->text(textOf(str));
            }
        }
    }
    return 0;
}

// ---- export helpers
std::string escapeMd(const Text& t, bool lineStart) {
    std::string s = utf8Of(t), o;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\\' || c == '*' || c == '_' || c == '`' || c == '[' || c == ']') o += '\\';
        o += c;
    }
    if (lineStart && !o.empty() && (o[0] == '#' || o[0] == '>' || o[0] == '-' || o[0] == '+')) o.insert(o.begin(), '\\');
    return o;
}

std::string inlineMd(const Block& b) {
    std::string out;
    int p = 0;
    for (auto& r : b.runs) {
        Text part = b.text.substr((size_t)p, (size_t)r.len);
        for (auto& c : part) if (c == kLineBreak) c = u'\n';
        bool code = r.fmt.font == "JetBrains Mono";
        std::string body = code ? utf8Of(part) : escapeMd(part, p == 0);
        // keep surrounding spaces outside the markers (CommonMark rule)
        size_t ls = body.find_first_not_of(' '), rs = body.find_last_not_of(' ');
        if (ls == std::string::npos) { out += body; p += r.len; continue; }
        std::string lead = body.substr(0, ls), trail = body.substr(rs + 1), core = body.substr(ls, rs - ls + 1);
        if (code) core = "`" + core + "`";
        if (r.fmt.strike == 1) core = "~~" + core + "~~";
        if (r.fmt.italic == 1) core = "*" + core + "*";
        if (r.fmt.bold == 1) core = "**" + core + "**";
        if (!r.fmt.link.empty()) core = "[" + core + "](" + r.fmt.link + ")";
        out += lead + core + trail;
        p += r.len;
    }
    return out;
}

}  // namespace

ImportResult importMarkdown(const Bytes& data) {
    ImportResult r;
    Encoding e = detectEncoding(data);
    r.encoding = encodingKey(e);
    std::string text = utf8Of(decode(data, e));
    // YAML front matter -> metadata (ADR-0010)
    if (text.rfind("---\n", 0) == 0 || text.rfind("---\r\n", 0) == 0) {
        size_t end = text.find("\n---", 3);
        if (end != std::string::npos) {
            std::string fm = text.substr(text.find('\n') + 1, end - text.find('\n') - 1);
            size_t p = 0;
            while (p < fm.size()) {
                size_t nl = fm.find('\n', p);
                std::string line = fm.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
                size_t c = line.find(':');
                if (c != std::string::npos) {
                    std::string k = line.substr(0, c), v = line.substr(c + 1);
                    while (!v.empty() && (v[0] == ' ' || v[0] == '"')) v.erase(v.begin());
                    while (!v.empty() && (v.back() == '\r' || v.back() == '"' || v.back() == ' ')) v.pop_back();
                    r.sourceProps["frontmatter:" + k] = v;
                    if (k == "title" || k == "author" || k == "keywords" || k == "subject" || k == "description") r.doc.meta.set(k, v);
                    if (k == "date") r.doc.meta.set("created", v);
                }
                if (nl == std::string::npos) break;
                p = nl + 1;
            }
            size_t after = text.find('\n', end + 4);
            text = after == std::string::npos ? std::string() : text.substr(after + 1);
        }
    }
    MdBuilder b(r.doc, r.report);
    MD_PARSER p;
    memset(&p, 0, sizeof(p));
    p.flags = MD_DIALECT_GITHUB | MD_FLAG_UNDERLINE;
    p.enter_block = enterBlock;
    p.leave_block = leaveBlock;
    p.enter_span = enterSpan;
    p.leave_span = leaveSpan;
    p.text = onText;
    md_parse(text.data(), (MD_SIZE)text.size(), &p, &b);
    r.doc.ensureNotEmpty();
    for (auto& bl : r.doc.blocks) bl.version = ++r.doc.verSeq;
    r.ok = true;
    return r;
}

std::string exportMarkdown(const Document& d, bool frontMatter) {
    std::string out;
    if (frontMatter && !d.meta.fields.empty()) {
        out += "---\n";
        for (auto& [k, v] : d.meta.fields) out += k + ": \"" + v + "\"\n";
        out += "---\n\n";
    }
    std::vector<Text> labels = listLabels(d.blocks);
    for (size_t i = 0; i < d.blocks.size(); ++i) {
        const Block& b = d.blocks[i];
        bool prevList = i > 0 && d.blocks[i - 1].list.kind != ListKind::None;
        bool prevCode = i > 0 && d.blocks[i - 1].isText() && d.blocks[i - 1].style == StyleId::Code;
        if (b.kind == BlockKind::Separator) { out += "---\n\n"; continue; }
        if (!b.isText()) continue;
        if (b.cell.in()) {
            // GFM table: the first row is the header, merged cells repeat nothing
            TableOut t = collectTable(d, i, 9000);
            auto cellText = [&](const TableCellOut& c) {
                std::string s2;
                for (size_t k = 0; k < c.blocks.size(); ++k) {
                    if (k) s2 += "<br>";
                    std::string p = utf8Of(d.blocks[c.blocks[k]].text);
                    for (char ch : p) { if (ch == '|') s2 += "\\|"; else if (ch != '\n') s2 += ch; }
                }
                return s2;
            };
            for (size_t r = 0; r < t.rows.size(); ++r) {
                std::vector<std::string> cells((size_t)t.cols);
                for (auto& c : t.rows[r].cells) if (c.col < t.cols && c.vmerge != 2) cells[(size_t)c.col] = cellText(c);
                out += "|";
                for (auto& c : cells) out += " " + c + " |";
                out += "\n";
                if (r == 0) {
                    out += "|";
                    for (int c = 0; c < t.cols; ++c) out += " --- |";
                    out += "\n";
                }
            }
            out += "\n";
            i = t.end - 1;
            continue;
        }
        if (b.style == StyleId::Code) {
            if (!prevCode) out += "```\n";
            out += utf8Of(b.text) + "\n";
            bool nextCode = i + 1 < d.blocks.size() && d.blocks[i + 1].isText() && d.blocks[i + 1].style == StyleId::Code;
            if (!nextCode) out += "```\n\n";
            continue;
        }
        std::string line = inlineMd(b);
        if (b.list.kind != ListKind::None) {
            std::string ind((size_t)b.list.level * 2, ' ');
            std::string marker = b.list.kind == ListKind::Bullet ? "- " : utf8Of(labels[i]) + " ";
            if (b.list.kind != ListKind::Bullet && !marker.empty() && marker[marker.size() - 2] == ')') marker[marker.size() - 2] = '.';
            out += ind + marker + line + "\n";
            bool nextList = i + 1 < d.blocks.size() && d.blocks[i + 1].list.kind != ListKind::None;
            if (!nextList) out += "\n";
            continue;
        }
        (void)prevList;
        switch (b.style) {
            case StyleId::Title: out += "# " + line + "\n\n"; break;
            case StyleId::H1: case StyleId::H2: case StyleId::H3: case StyleId::H4: case StyleId::H5: case StyleId::H6:
                out += std::string((size_t)((int)b.style - (int)StyleId::H1 + 1), '#') + " " + line + "\n\n";
                break;
            case StyleId::Quote: out += "> " + line + "\n\n"; break;
            default:
                if (b.text.empty()) break;
                out += line + "\n\n";
        }
    }
    while (out.size() > 1 && out[out.size() - 1] == '\n' && out[out.size() - 2] == '\n') out.pop_back();
    for (size_t k; (k = out.find("\xEF\xBF\xBC")) != std::string::npos;) out.erase(k, 3);   // pictures are not carried (ADR-0009)
    return out;
}

}  // namespace sc::fmt
