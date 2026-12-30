// Document core tests (ADR-0022): edits and undo, serialization, cleanup rules, lists to dashes.
#include <cstring>
#include <random>
#include <string>

#include "runner.h"

#include "doc/hyphen.h"
#include "doc/cleanup.h"
#include "doc/edit.h"
#include "doc/lists.h"
#include "doc/profile.h"
#include "doc/serialize.h"

using namespace sc;
using namespace sc::doc;

namespace {

Document docOf(std::initializer_list<const char*> paras) {
    Document d;
    for (auto* p : paras) d.blocks.push_back(d.makeParagraph(textOf(p)));
    d.ensureNotEmpty();
    for (auto& b : d.blocks) b.version = ++d.verSeq;
    return d;
}

std::string plain(const Document& d) {
    std::string s;
    for (size_t i = 0; i < d.blocks.size(); ++i) {
        if (i) s += "|";
        const Block& b = d.blocks[i];
        if (b.kind == BlockKind::Separator) s += "<hr>";
        else if (b.kind == BlockKind::PageBreak) s += "<pb>";
        else s += utf8Of(b.text);
    }
    return s;
}

uint64_t idGen(void* ctx) { return static_cast<Document*>(ctx)->newId(); }

std::string cleanA(std::initializer_list<const char*> paras, CleanupReport* rep = nullptr, CleanupOptions* opt = nullptr) {
    Document d = docOf(paras);
    CleanupOptions o = opt ? *opt : cleanupDefaults(true);
    uint32_t lid = 1;
    CleanupResult r = runCleanup(d.blocks, o, idGen, &d, lid);
    if (rep) *rep = r.report;
    d.blocks = r.blocks;
    return plain(d);
}

std::string cleanB(std::initializer_list<const char*> paras, Document* out = nullptr) {
    Document d = docOf(paras);
    uint32_t lid = 1;
    CleanupResult r = runCleanup(d.blocks, cleanupDefaults(false), idGen, &d, lid);
    d.blocks = r.blocks;
    if (out) *out = d;
    return plain(d);
}

bool invariants(const Document& d) {
    for (auto& b : d.blocks) {
        int sum = 0;
        // an empty paragraph may keep one run of length 0: the format typing there gets
        if (b.text.empty() && b.runs.size() == 1 && b.runs[0].len == 0) continue;
        for (auto& r : b.runs) { if (r.len <= 0) return false; sum += r.len; }
        if (sum != b.length()) return false;
        for (size_t i = 1; i < b.runs.size(); ++i) if (b.runs[i].fmt == b.runs[i - 1].fmt) return false;
        for (char16_t c : b.text) if (c == u'\n' || c == u'\r') return false;
    }
    return !d.blocks.empty();
}

}  // namespace

TEST(edit_typing_and_undo) {
    Document d = docOf({"Hello"});
    History h;
    Sel s(Pos{0, 5});
    double t = 0;
    for (char16_t c : std::u16string(u" world")) {
        Change ch = editInsertText(d, s, Text(1, c), nullptr);
        s = ch.after;
        h.record(std::move(ch), t += 0.1);
    }
    CHECK(plain(d) == "Hello world");
    CHECK(h.size() == 1);   // typing merged into one step
    Sel back;
    CHECK(h.undo(d, back));
    CHECK(plain(d) == "Hello");
    CHECK(h.redo(d, back));
    CHECK(plain(d) == "Hello world");
    CHECK(invariants(d));
}

TEST(enter_keeps_font) {
    // Serge: an opened document in one font; Enter, then typing, came out in the default font
    Document d = docOf({"Text", "Head"});
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 4}), [](CharFmt& f) { f.font = "Times New Roman"; f.size = 280; });
    d.blocks[1].style = StyleId::H1;
    editCharFmt(d, Sel(Pos{1, 0}, Pos{1, 4}), [](CharFmt& f) { f.size = 400; });
    editSplitParagraph(d, Sel(Pos{0, 4}));
    CHECK(typingFmtAt(d, Pos{1, 0}).font == "Times New Roman");
    editInsertText(d, Sel(Pos{1, 0}), u"x", nullptr);
    CHECK(fmtAt(d.blocks[1], 0).font == "Times New Roman");
    CHECK(fmtAt(d.blocks[1], 0).size == 280);
    // Enter in a second blank line still keeps it
    editSplitParagraph(d, Sel(Pos{1, 1}));
    editSplitParagraph(d, Sel(Pos{2, 0}));
    editInsertText(d, Sel(Pos{3, 0}), u"y", nullptr);
    CHECK(fmtAt(d.blocks[3], 0).font == "Times New Roman");
    // after a heading the new body paragraph does not take the heading's size
    int h = (int)d.blocks.size() - 1;
    editSplitParagraph(d, Sel(Pos{h, 4}));
    CHECK(d.blocks[(size_t)h + 1].style == StyleId::Normal);
    CHECK(typingFmtAt(d, Pos{h + 1, 0}).size == 0);
    CHECK(invariants(d));
}

TEST(typing_over_selection_keeps_its_format) {
    // Serge: a heading in another font, selected and typed over, came back in Times New Roman and bold
    Profile pr = classicProfile();
    Document d = docOf({"Heading", "Body"});
    d.blocks[0].style = StyleId::H1;
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 7}), [](CharFmt& f) { f.font = "Arial"; f.bold = 0; });
    editInsertText(d, Sel(Pos{0, 0}, Pos{0, 7}), u"N", nullptr, &pr);
    CHECK(plain(d) == "N|Body");
    CHECK(d.blocks[0].style == StyleId::H1);
    CHECK(fmtAt(d.blocks[0], 1).font == "Arial");
    CHECK(fmtAt(d.blocks[0], 1).bold == 0);
    // the part after a plain word: "plain BOLD", BOLD selected and typed over stays bold
    Document e = docOf({"plain BOLD"});
    editCharFmt(e, Sel(Pos{0, 6}, Pos{0, 10}), [](CharFmt& f) { f.bold = 1; f.font = "Georgia"; });
    editInsertText(e, Sel(Pos{0, 6}, Pos{0, 10}), u"x", nullptr, &pr);
    CHECK(fmtAt(e.blocks[0], 7).bold == 1 && fmtAt(e.blocks[0], 7).font == "Georgia");
    CHECK(fmtAt(e.blocks[0], 6).bold == -1);
    // selected with the mouse down to the start of the next line: the heading stays a heading
    Document g = docOf({"Heading", "Body"});
    g.blocks[0].style = StyleId::H1;
    editCharFmt(g, Sel(Pos{0, 0}, Pos{0, 7}), [](CharFmt& f) { f.font = "Arial"; });
    editInsertText(g, Sel(Pos{0, 0}, Pos{1, 0}), u"N", nullptr, &pr);
    CHECK(plain(g) == "N|Body");
    CHECK(g.blocks[0].style == StyleId::H1 && fmtAt(g.blocks[0], 1).font == "Arial");
    CHECK(g.blocks[1].style == StyleId::Normal);
    CHECK(invariants(d) && invariants(e) && invariants(g));
}

TEST(emptied_paragraph_keeps_its_format) {
    Profile pr = classicProfile();
    Document d = docOf({"Heading"});
    d.blocks[0].style = StyleId::H1;
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 7}), [](CharFmt& f) { f.font = "Arial"; f.size = 360; });
    // select all and Delete, then type
    editDelete(d, Sel(Pos{0, 0}, Pos{0, 7}), 1, false, &pr);
    CHECK(typingFmtAt(d, Pos{0, 0}).font == "Arial");
    editInsertText(d, Sel(Pos{0, 0}), u"x", nullptr, &pr);
    CHECK(fmtAt(d.blocks[0], 1).font == "Arial" && fmtAt(d.blocks[0], 1).size == 360);
    // Backspace letter by letter
    editDelete(d, Sel(Pos{0, 1}), -1, false, &pr);
    editInsertText(d, Sel(Pos{0, 0}), u"y", nullptr, &pr);
    CHECK(fmtAt(d.blocks[0], 1).font == "Arial");
    // survives saving to JSON (the recovery journal and the clipboard fragment)
    editDelete(d, Sel(Pos{0, 1}), -1, false, &pr);
    std::vector<Block> back;
    CHECK(blocksFromJson(blocksToJson(d.blocks, nullptr), back, nullptr));
    CHECK(back.size() == 1 && fmtAt(back[0], 0).font == "Arial");
    // Enter at the start of a paragraph: the empty line above keeps the font too
    Document e = docOf({"Text"});
    editCharFmt(e, Sel(Pos{0, 0}, Pos{0, 4}), [](CharFmt& f) { f.font = "Arial"; });
    editSplitParagraph(e, Sel(Pos{0, 0}), &pr);
    CHECK(plain(e) == "|Text");
    CHECK(typingFmtAt(e, Pos{0, 0}).font == "Arial");
    CHECK(invariants(d) && invariants(e));
}

TEST(joined_lines_keep_their_format) {
    // Serge: Delete at the end of a bold line pulled the plain line below up, and it all turned bold
    Profile pr = classicProfile();
    for (int dir : {1, -1}) {
        Document d = docOf({"Title", "plain text"});
        d.blocks[0].style = StyleId::H1;
        Sel at = dir > 0 ? Sel(Pos{0, 5}) : Sel(Pos{1, 0});
        editDelete(d, at, dir, false, &pr);
        CHECK(plain(d) == "Title" "plain text");
        CHECK(d.blocks[0].style == StyleId::H1);
        ResolvedChar head = resolveChar(pr, StyleId::H1, fmtAt(d.blocks[0], 1));
        ResolvedChar body = resolveChar(pr, StyleId::H1, fmtAt(d.blocks[0], 7));
        ResolvedChar normal = resolveChar(pr, StyleId::Normal, {});
        CHECK(head.bold && head.size == pr.styles[(int)StyleId::H1].size);
        CHECK(body.bold == normal.bold && body.size == normal.size && body.font == normal.font && body.color == normal.color);
        CHECK(invariants(d));
    }
    // bold by direct format in one style: the plain part stays plain
    Document e = docOf({"Bold", "plain"});
    editCharFmt(e, Sel(Pos{0, 0}, Pos{0, 4}), [](CharFmt& f) { f.bold = 1; });
    e.blocks[1].runs.clear();   // as some imported paragraphs come
    editDelete(e, Sel(Pos{0, 4}), 1, false, &pr);
    CHECK(fmtAt(e.blocks[0], 2).bold == 1 && fmtAt(e.blocks[0], 6).bold != 1);
    // a selection from inside a heading into body text: what is left of the body keeps its look
    Document g = docOf({"Title", "plain text"});
    g.blocks[0].style = StyleId::H1;
    editDelete(g, Sel(Pos{0, 2}, Pos{1, 2}), 1, false, &pr);
    CHECK(plain(g) == "Ti" "ain text");
    CHECK(!resolveChar(pr, g.blocks[0].style, fmtAt(g.blocks[0], 4)).bold);
    // whole paragraphs selected from their start: the rest takes the props of the last one
    Document k = docOf({"Title", "plain text"});
    k.blocks[0].style = StyleId::H1;
    editDelete(k, Sel(Pos{0, 0}, Pos{1, 2}), 1, false, &pr);
    CHECK(plain(k) == "ain text" && k.blocks[0].style == StyleId::Normal);
    // Delete in an empty heading above body text removes the empty line, the body stays body
    Document m = docOf({"", "plain"});
    m.blocks[0].style = StyleId::H1;
    editDelete(m, Sel(Pos{0, 0}), 1, false, &pr);
    CHECK(plain(m) == "plain" && m.blocks[0].style == StyleId::Normal);
    CHECK(invariants(e) && invariants(g) && invariants(k) && invariants(m));
}

TEST(paste_keeps_the_look_of_the_fragment) {
    Profile pr = classicProfile();
    Document d = docOf({"body"});
    Document src = docOf({"Head"});
    src.blocks[0].style = StyleId::H1;
    editPaste(d, Sel(Pos{0, 4}), src.blocks, &pr);
    CHECK(plain(d) == "bodyHead");
    CHECK(resolveChar(pr, d.blocks[0].style, fmtAt(d.blocks[0], 6)).bold);
    CHECK(!resolveChar(pr, d.blocks[0].style, fmtAt(d.blocks[0], 2)).bold);
    // several paragraphs: the tail of the paragraph pasted into stays as it was
    Document e = docOf({"Title end"});
    e.blocks[0].style = StyleId::H1;
    Document two = docOf({"a", "b"});
    editPaste(e, Sel(Pos{0, 5}), two.blocks, &pr);
    CHECK(plain(e) == "Titlea|b end");
    CHECK(e.blocks[1].style == StyleId::Normal);
    CHECK(resolveChar(pr, StyleId::Normal, fmtAt(e.blocks[1], 3)).bold);   // " end" was heading text
    CHECK(invariants(d) && invariants(e));
}

TEST(enter_in_empty_list_item_goes_back_to_the_edge) {
    // Serge: Enter, Enter in a list left an empty line indented like one more item
    Profile pr = classicProfile();
    Document d = docOf({"item"});
    d.blocks[0].list = {ListKind::Bullet, 0, 1, 1};
    d.blocks[0].pf.indentL = 720;   // imported lists carry their indent
    d.blocks[0].pf.firstLine = -360;
    editSplitParagraph(d, Sel(Pos{0, 4}), &pr);
    CHECK(d.blocks[1].list.kind == ListKind::Bullet && d.blocks[1].pf.indentL == 720);
    editSplitParagraph(d, Sel(Pos{1, 0}), &pr);
    CHECK(d.blocks.size() == 2);
    CHECK(d.blocks[1].list.kind == ListKind::None);
    CHECK(d.blocks[1].pf.indentL == kUnset && d.blocks[1].pf.firstLine == kUnset);
    CHECK(resolvePara(pr, d.blocks[1]).indentL == 0);
    // a nested item goes one level up first
    Document e = docOf({"a", ""});
    e.blocks[0].list = {ListKind::Decimal, 0, 2, 1};
    e.blocks[1].list = {ListKind::Decimal, 1, 2, 1};
    e.blocks[1].pf.indentL = 720 + pr.listIndent;
    editSplitParagraph(e, Sel(Pos{1, 0}), &pr);
    CHECK(e.blocks[1].list.kind == ListKind::Decimal && e.blocks[1].list.level == 0 && e.blocks[1].pf.indentL == 720);
    editSplitParagraph(e, Sel(Pos{1, 0}), &pr);
    CHECK(e.blocks[1].list.kind == ListKind::None && e.blocks[1].pf.indentL == kUnset);
    // Backspace at the start of an item takes the indent away with the list
    Document g = docOf({"x"});
    g.blocks[0].list = {ListKind::Bullet, 0, 3, 1};
    g.blocks[0].pf.indentL = 720;
    editDelete(g, Sel(Pos{0, 0}), -1, false, &pr);
    CHECK(g.blocks[0].list.kind == ListKind::None && g.blocks[0].pf.indentL == kUnset);
    CHECK(invariants(d) && invariants(e) && invariants(g));
}

TEST(enter_before_a_heading_leaves_body_lines_above) {
    // Serge: Enter twice before the first letter of the opening heading, arrow up, typing came out as heading
    Profile pr = classicProfile();
    Document d = docOf({"Title", "Body text"});
    d.blocks[0].style = StyleId::H1;
    d.blocks[0].pf.align = Align::Center;
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 5}), [](CharFmt& f) { f.font = "Arial"; f.size = 400; });
    editCharFmt(d, Sel(Pos{1, 0}, Pos{1, 9}), [](CharFmt& f) { f.font = "Georgia"; });
    editSplitParagraph(d, Sel(Pos{0, 0}), &pr);
    editSplitParagraph(d, Sel(Pos{1, 0}), &pr);
    CHECK(plain(d) == "||Title|Body text");
    CHECK(d.blocks[2].style == StyleId::H1 && fmtAt(d.blocks[2], 1).font == "Arial");
    for (int i = 0; i < 2; ++i) {
        CHECK(d.blocks[(size_t)i].style == StyleId::Normal);
        CHECK(d.blocks[(size_t)i].pf.align == Align::Unset);
        CHECK(typingFmtAt(d, Pos{i, 0}).font == "Georgia");   // the body font of the document
        CHECK(typingFmtAt(d, Pos{i, 0}).size == 0);
    }
    editInsertText(d, Sel(Pos{0, 0}), u"x", nullptr, &pr);
    CHECK(fmtAt(d.blocks[0], 1).font == "Georgia");
    // a new document has no body text to follow: the default is Calibri 11
    CHECK(pr.styles[(int)StyleId::Normal].font == "Calibri" && pr.styles[(int)StyleId::Normal].size == 220);
    CHECK(invariants(d));
}

TEST(edit_split_merge_delete) {
    Document d = docOf({"abcdef"});
    History h;
    Change c = editSplitParagraph(d, Sel(Pos{0, 3}));
    CHECK(plain(d) == "abc|def");
    CHECK(c.after.focus == (Pos{1, 0}));
    h.record(std::move(c), 1);
    Change del = editDelete(d, Sel(Pos{1, 0}), -1, false);   // backspace joins
    CHECK(plain(d) == "abcdef");
    CHECK(del.after.focus == (Pos{0, 3}));
    h.record(std::move(del), 2);
    Change multi = editDelete(d, Sel(Pos{0, 1}, Pos{0, 4}), -1, false);
    CHECK(plain(d) == "aef");
    h.record(std::move(multi), 3);
    Sel s;
    h.undo(d, s);
    h.undo(d, s);
    h.undo(d, s);
    CHECK(plain(d) == "abcdef");
    CHECK(invariants(d));
}

TEST(edit_multiline_insert_and_cross_paragraph_delete) {
    Document d = docOf({"one", "two", "three"});
    Change c = editInsertText(d, Sel(Pos{0, 1}, Pos{2, 2}), u"X\nY", nullptr);
    CHECK(plain(d) == "oX|Yree");
    CHECK(c.after.focus == (Pos{1, 1}));
    CHECK(invariants(d));
    Change w = editDelete(d, Sel(Pos{1, 4}), -1, true);
    CHECK(plain(d) == "oX|");
    (void)w;
}

TEST(edit_formatting_runs) {
    Document d = docOf({"bold text"});
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 4}), [](CharFmt& f) { f.bold = 1; });
    CHECK(d.blocks[0].runs.size() == 2);
    CHECK(selectionAll(d, Sel(Pos{0, 0}, Pos{0, 4}), &CharFmt::bold));
    CHECK(!selectionAll(d, Sel(Pos{0, 0}, Pos{0, 6}), &CharFmt::bold));
    // typing at the end of the bold run continues bold
    Change c = editInsertText(d, Sel(Pos{0, 4}), u"!", nullptr);
    CHECK(d.blocks[0].runs[0].len == 5 && d.blocks[0].runs[0].fmt.bold == 1);
    (void)c;
    CHECK(invariants(d));
}

TEST(edit_blocks_and_paste) {
    Document d = docOf({"abc"});
    editInsertBlock(d, Sel(Pos{0, 1}), BlockKind::PageBreak);
    CHECK(plain(d) == "a|<pb>|bc");
    Change bs = editDelete(d, Sel(Pos{2, 0}), -1, false);
    CHECK(plain(d) == "a|bc");
    (void)bs;
    Document src = docOf({"X1", "X2", "X3"});
    editPaste(d, Sel(Pos{1, 1}), src.blocks);
    CHECK(plain(d) == "a|bX1|X2|X3c");
    CHECK(invariants(d));
}

TEST(edit_random_undo_returns_original) {
    std::mt19937 rng(42);
    Document d = docOf({"Первый абзац текста", "Second paragraph", "Третий"});
    std::string original = documentToJson(d);
    History h;
    double t = 0;
    for (int step = 0; step < 400; ++step) {
        int bi = (int)(rng() % d.blocks.size());
        Pos p = clampPos(d, {bi, (int)(rng() % (d.blocks[(size_t)bi].text.size() + 1))});
        Pos q = clampPos(d, {(int)(rng() % d.blocks.size()), (int)(rng() % 8)});
        Change c;
        switch (rng() % 6) {
            case 0: c = editInsertText(d, Sel(p), u"ab", nullptr); break;
            case 1: c = editDelete(d, Sel(p), (rng() % 2) ? 1 : -1, rng() % 2); break;
            case 2: c = editSplitParagraph(d, Sel(p)); break;
            case 3: c = editCharFmt(d, Sel(p, q), [](CharFmt& f) { f.italic = 1; }); break;
            case 4: c = editInsertText(d, Sel(p, q), u"x\ny", nullptr); break;
            case 5: c = editInsertBlock(d, Sel(p), BlockKind::Separator); break;
        }
        CHECK(invariants(d));
        h.record(std::move(c), t += 2.0);
    }
    Sel s;
    while (h.undo(d, s)) {}
    Document back;
    CHECK(documentFromJson(original, back));
    CHECK(plain(d) == plain(back));
}

TEST(serialize_roundtrip) {
    Document d = docOf({"Заголовок", "Text with link"});
    d.blocks[0].style = StyleId::H1;
    editCharFmt(d, Sel(Pos{1, 10}, Pos{1, 14}), [](CharFmt& f) { f.link = "https://example.com"; f.color = 0x112233; });
    d.blocks[1].pf.align = Align::Justify;
    d.blocks[1].list = {ListKind::Decimal, 1, 7, 3};
    d.meta.set("company", "Fayno LLC");
    std::string js = documentToJson(d);
    Document b;
    CHECK(documentFromJson(js, b));
    CHECK(b.blocks.size() == 2);
    CHECK(b.blocks[0].style == StyleId::H1);
    CHECK(b.blocks[1].runs == d.blocks[1].runs);
    CHECK(b.blocks[1].pf == d.blocks[1].pf);
    CHECK(b.blocks[1].list == d.blocks[1].list);
    CHECK(b.meta.get("company") == "Fayno LLC");
    CHECK(b.meta.get("author").empty());
}

TEST(journal_replay_matches_live_document) {
    // ADR-0017: replaying the recorded ops over the saved state gives the same document
    Document d = docOf({"alpha", "beta"});
    std::string saved = documentToJson(d);
    std::vector<std::string> journal;
    std::mt19937 rng(7);
    for (int i = 0; i < 150; ++i) {
        Pos p = clampPos(d, {(int)(rng() % d.blocks.size()), (int)(rng() % 6)});
        Change c = (i % 3 == 0) ? editSplitParagraph(d, Sel(p)) : (i % 3 == 1) ? editInsertText(d, Sel(p), u"zz", nullptr)
                                                                                 : editDelete(d, Sel(p), -1, false);
        if (!c.empty()) journal.push_back(opsToJson(c.ops));
    }
    Document r;
    CHECK(documentFromJson(saved, r));
    for (auto& rec : journal) {
        std::vector<Op> ops;
        CHECK(opsFromJson(rec, ops));
        for (auto& op : ops) applyOp(r, op);
    }
    CHECK(plain(r) == plain(d));
}

TEST(cleanup_invisible_and_spaces) {
    CleanupReport rep;
    std::string s = cleanA({"\xE2\x80\x8B" "Договор\xC2\xA0\xC2\xA0 аренды  ,  срок\t12 мес . "}, &rep);
    CHECK(s == "Договор аренды, срок 12 мес.");
    CHECK(rep.count[(int)Rule::S1ZeroWidth] == 1);
    CHECK(rep.count[(int)Rule::S6Spaces] == 2);
    // Unicode tag characters (hidden text) and soft hyphens
    std::string tags = "a\xF3\xA0\x81\x81" "b\xC2\xAD" "c";
    CHECK(cleanA({tags.c_str()}) == "abc");
}

TEST(cleanup_mode_b_keeps_formatting) {
    Document d = docOf({"Bold   text  here "});
    editCharFmt(d, Sel(Pos{0, 0}, Pos{0, 4}), [](CharFmt& f) { f.bold = 1; f.color = 0xFF0000; });
    d.blocks[0].style = StyleId::H2;
    uint32_t lid = 1;
    CleanupResult r = runCleanup(d.blocks, cleanupDefaults(false), idGen, &d, lid);
    const Block& b = r.blocks[0];
    CHECK(utf8Of(b.text) == "Bold text here");
    CHECK(b.style == StyleId::H2);
    CHECK(b.runs.size() == 2 && b.runs[0].len == 4 && b.runs[0].fmt.bold == 1 && b.runs[0].fmt.color == 0xFF0000);
    CHECK(!r.applyClassic);
}

TEST(cleanup_mode_a_strips_formatting) {
    Document d = docOf({"Heading", "m2 text"});
    d.blocks[0].style = StyleId::H1;
    editCharFmt(d, Sel(Pos{1, 0}, Pos{1, 7}), [](CharFmt& f) { f.bold = 1; f.font = "Calibri"; });
    editCharFmt(d, Sel(Pos{1, 1}, Pos{1, 2}), [](CharFmt& f) { f.vert = 1; });
    uint32_t lid = 1;
    CleanupResult r = runCleanup(d.blocks, cleanupDefaults(true), idGen, &d, lid);
    CHECK(r.blocks[0].style == StyleId::Normal);
    CHECK(r.blocks[1].runs.size() == 3);           // m, ², rest: only superscript survives
    CHECK(r.blocks[1].runs[1].fmt.vert == 1);
    CHECK(r.blocks[1].runs[0].fmt.bold == -1 && r.blocks[1].runs[0].fmt.font.empty());
    CHECK(r.applyClassic);
}

TEST(cleanup_markdown_residue) {
    CHECK(cleanA({"# Title", "Some **bold** and *italic* and `code` and [link](https://x.org) ![img](a.png)"}) ==
          "Title|Some bold and italic and code and link");
    Document d;
    CHECK(cleanB({"## Section", "Text **важно** here", "---", "- one", "- two"}, &d) == "Section|Text важно here|<hr>|one|two");
    CHECK(d.blocks[0].style == StyleId::H2);
    CHECK(d.blocks[1].runs.size() == 3 && d.blocks[1].runs[1].fmt.bold == 1);
    CHECK(d.blocks[3].list.kind == ListKind::Bullet && d.blocks[4].list.id == d.blocks[3].list.id);
    // snake_case and lone asterisks stay
    CHECK(cleanA({"file_name_here 2*3"}) == "file_name_here 2*3");
}

TEST(cleanup_html_text) {
    CHECK(cleanA({"Tom &amp; Jerry<br>next &#8211; done"}) == "Tom & Jerry next \xE2\x80\x93 done");
    Document d;
    cleanB({"plain <b>bold</b> end"}, &d);
    CHECK(utf8Of(d.blocks[0].text) == "plain bold end");
    CHECK(d.blocks[0].runs.size() == 3 && d.blocks[0].runs[1].fmt.bold == 1);
}

TEST(cleanup_pdf_lines) {
    CHECK(cleanA({"Это пример текста, который был", "разорван на строки при копи-", "ровании из PDF.", "Новый абзац."}) ==
          "Это пример текста, который был разорван на строки при копировании из PDF.|Новый абзац.");
    // a heading-like line before a capital letter is not joined
    CHECK(cleanA({"Раздел 1", "Текст"}) == "Раздел 1|Текст");
}

TEST(cleanup_mixed_scripts_and_dash) {
    // Latin o and c inside Russian words, Cyrillic а in an English word
    CHECK(cleanA({"Мoсква и \xD0\xB0pple, Pr\xD0\xB0gue"}) == "Москва и apple, Prague");
    CHECK(cleanA({"Срок \xE2\x80\x94 12 месяцев"}) == "Срок \xE2\x80\x93 12 месяцев");
    CHECK(cleanB({"Срок \xE2\x80\x94 12 месяцев"}) == "Срок \xE2\x80\x94 12 месяцев");   // mode B leaves dashes
}

TEST(cleanup_empty_paragraphs) {
    CHECK(cleanA({"", "a", "  ", "", "b", ""}) == "a|b");
    CHECK(cleanB({"", "a", "  ", "", "b", ""}) == "a||b");
}

TEST(cleanup_idempotent) {
    std::initializer_list<const char*> src = {"  # Заголовок  ", "Текст\xC2\xA0 с  **разметкой** и\ttab", "",
                                              "- пункт", "2) второй", "строка из pdf без", "точки в конце", "Мoсква \xE2\x80\x94 да"};
    for (int mode = 0; mode < 2; ++mode) {
        Document d = docOf(src);
        uint32_t lid = 1;
        CleanupOptions o = cleanupDefaults(mode == 0);
        CleanupResult r1 = runCleanup(d.blocks, o, idGen, &d, lid);
        CleanupResult r2 = runCleanup(r1.blocks, o, idGen, &d, lid);
        CHECK(r2.report.total() == 0);
        Document a, b;
        a.blocks = r1.blocks;
        b.blocks = r2.blocks;
        CHECK(plain(a) == plain(b));
    }
}

TEST(lists_to_dashes) {
    Document d = docOf({"Intro", "first", "second", "nested", "1. typed one", "2. typed two", "1. Общие положения"});
    for (int i = 1; i <= 3; ++i) d.blocks[(size_t)i].list = {ListKind::Bullet, (uint8_t)(i == 3 ? 1 : 0), 5, 1};
    d.blocks[6].style = StyleId::H1;
    ListOptions o;
    ListResult r = listsToDashes(d.blocks, o);
    CHECK(r.converted == 5);
    CHECK(r.typed == 2);
    CHECK(plain(d) == "Intro|\xE2\x80\x93 first|\xE2\x80\x93 second|\xE2\x80\x93 nested|\xE2\x80\x93 typed one|\xE2\x80\x93 typed two|1. Общие положения");
    CHECK(d.blocks[3].pf.indentL == 340);
    CHECK(d.blocks[1].list.kind == ListKind::None);
    // a lone "1." line is not a list
    Document e = docOf({"1. Одиночный пункт", "Текст"});
    CHECK(listsToDashes(e.blocks, o).converted == 0);
    // freeze numbers instead of dashes
    Document f = docOf({"a", "b"});
    for (auto& b : f.blocks) b.list = {ListKind::Decimal, 0, 9, 1};
    ListOptions fo;
    fo.numbered = 1;
    listsToDashes(f.blocks, fo);
    CHECK(plain(f) == "1. a|2. b");
}

TEST(list_labels_numbering) {
    Document d = docOf({"a", "b", "c", "d"});
    d.blocks[0].list = {ListKind::Decimal, 0, 1, 1};
    d.blocks[1].list = {ListKind::LowerLetter, 1, 1, 1};
    d.blocks[2].list = {ListKind::LowerLetter, 1, 1, 1};
    d.blocks[3].list = {ListKind::Decimal, 0, 1, 1};
    auto l = listLabels(d.blocks);
    CHECK(utf8Of(l[0]) == "1." && utf8Of(l[1]) == "a)" && utf8Of(l[2]) == "b)" && utf8Of(l[3]) == "2.");
    CHECK(utf8Of(numberLabel(ListKind::UpperRoman, 14, 0)) == "XIV.");
}

// ADR-0028: the line under a heading stays with its text. Enter at its end leaves the new line without one.
// the word with a hyphen at every point the rules allow
static std::u16string hyphenated(const std::u16string& w) {
    std::vector<uint32_t> p;
    hyphenPoints(w, p);
    std::u16string out = w;
    for (size_t k = p.size(); k-- > 0;) out.insert(out.begin() + p[k], u'-');
    return out;
}

TEST(hyphenation_rules) {
    CHECK(hyphenated(u"переносы") == u"пе-ре-но-сы");
    CHECK(hyphenated(u"программа") == u"прог-рам-ма");
    CHECK(hyphenated(u"подъезд") == u"подъ-езд");
    CHECK(hyphenated(u"майка") == u"май-ка");
    CHECK(hyphenated(u"большой") == u"боль-шой");
    CHECK(hyphenated(u"Документ") == u"До-ку-мент");
    CHECK(hyphenated(u"автоматические") == u"ав-то-ма-ти-чес-кие");
    // nothing to break: short words, one vowel, capitals, a single letter is never left or carried
    CHECK(hyphenated(u"дом") == u"дом" && hyphenated(u"мост") == u"мост" && hyphenated(u"вскользь") == u"вскользь");
    CHECK(hyphenated(u"СССР") == u"СССР" && hyphenated(u"ГОСТ") == u"ГОСТ");
    CHECK(hyphenated(u"осень") == u"осень" && hyphenated(u"армия") == u"ар-мия");
    // the author's own breaks and compounds are left alone; English is not touched
    CHECK(hyphenated(u"пере\u00ADносы") == u"пере\u00ADносы");
    CHECK(hyphenated(u"северо-восток") == u"северо-восток");
    // English by the patterns: two letters stay, three are carried; the list of exceptions wins
    CHECK(hyphenated(u"automatic hyphenation") == u"au-to-matic hy-phen-ation");
    CHECK(hyphenated(u"Considerations") == u"Con-sid-er-a-tions" && hyphenated(u"agreement") == u"agree-ment");
    CHECK(hyphenated(u"table") == u"ta-ble" && hyphenated(u"project") == u"project" && hyphenated(u"association") == u"as-so-ci-a-tion");
    CHECK(hyphenated(u"into") == u"into" && hyphenated(u"NASA") == u"NASA" && hyphenated(u"win32api") == u"win32api");
    CHECK(hyphenated(u"user@example") == u"user@example" && hyphenated(u"well-known") == u"well-known");
    CHECK(hyphenated(u"see www.example.com/documents today.") == u"see www.example.com/documents to-day.");
    CHECK(hyphenated(u"C:\\Users\\Documents and report.docx") == u"C:\\Users\\Documents and report.docx");
    CHECK(hyphenated(u"Agreement. Considerations") == u"Agree-ment. Con-sid-er-a-tions");
    CHECK(hyphenated(u"Сумма договора, включая расходы") == u"Сум-ма до-го-во-ра, вклю-чая рас-хо-ды");
    // offsets are in the text of the paragraph, ascending
    std::vector<uint32_t> p;
    hyphenPoints(u"и переносы", p);
    CHECK(p.size() == 3 && p[0] == 4 && p[1] == 6 && p[2] == 8);
}

TEST(paragraph_rule_and_enter) {
    Document d;
    Block h = d.makeParagraph(u"INVOICE");
    h.pf.ruleBottom = {18, 0};
    h.pf.ruleColor = 0x333333;
    d.blocks.push_back(h);
    for (auto& b : d.blocks) normalizeRuns(b);
    editSplitParagraph(d, Sel(Pos{0, 7}));
    CHECK(d.blocks.size() == 2 && d.blocks[0].pf.ruleBottom == BorderLine{18, 0} && !d.blocks[1].pf.ruleBottom.on() && d.blocks[1].pf.ruleColor < 0);
    // Enter before the text pushes it down with its line; the empty line above has none
    editSplitParagraph(d, Sel(Pos{0, 0}));
    CHECK(d.blocks.size() == 3 && !d.blocks[0].pf.ruleBottom.on() && d.blocks[1].pf.ruleBottom == BorderLine{18, 0});
    // in the middle both halves keep it: they share one line, drawn under the second
    editSplitParagraph(d, Sel(Pos{1, 3}));
    CHECK(d.blocks[1].pf.ruleBottom == d.blocks[2].pf.ruleBottom && d.blocks[2].pf.ruleBottom.on());
    // the session keeps lines and cell borders
    d.blocks[0].cell = {};
    Block c = d.makeParagraph(u"cell");
    c.cell = {1, 0, 0, 1, 0, 2000, -1, false};
    c.cell.bT = {};
    c.cell.bB = {12, 1, 0x112233};
    c.cell.bColor = 0x00FF00;
    d.blocks.push_back(c);
    std::vector<Block> back;
    CHECK(blocksFromJson(blocksToJson(d.blocks, nullptr), back, nullptr));
    CHECK(back.size() == d.blocks.size() && back[1].pf.ruleBottom == BorderLine{18, 0} && back[1].pf.ruleColor == 0x333333);
    CHECK(!back.back().cell.bT.on() && back.back().cell.bB == BorderLine{12, 1, 0x112233} && back.back().cell.bL == kThinLine && back.back().cell.bColor == 0x00FF00);
}
