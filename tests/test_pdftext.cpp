// PDF to an editable document (ADR-0025): fonts, encodings, lines, paragraphs, headings, lists, tables.
#include <string>
#include <vector>

#include "formats/pdftext.h"
#include "runner.h"

using namespace sc;

namespace {

// A small PDF built by hand: objects in order, xref with real offsets.
struct PdfBuilder {
    std::vector<std::string> objs;   // bodies, object k+1
    int add(const std::string& body) { objs.push_back(body); return (int)objs.size(); }
    static std::string stream(const std::string& dict, const std::string& data) {
        return "<< " + dict + " /Length " + std::to_string(data.size()) + " >>\nstream\n" + data + "\nendstream";
    }
    Bytes build(int root) const {
        std::string s = "%PDF-1.7\n";
        std::vector<size_t> off;
        for (size_t k = 0; k < objs.size(); ++k) {
            off.push_back(s.size());
            s += std::to_string(k + 1) + " 0 obj\n" + objs[k] + "\nendobj\n";
        }
        size_t x = s.size();
        s += "xref\n0 " + std::to_string(objs.size() + 1) + "\n0000000000 65535 f \n";
        for (size_t o : off) {
            char b[32];
            snprintf(b, sizeof(b), "%010zu 00000 n \n", o);
            s += b;
        }
        s += "trailer\n<< /Size " + std::to_string(objs.size() + 1) + " /Root " + std::to_string(root) + " 0 R >>\nstartxref\n" +
             std::to_string(x) + "\n%%EOF\n";
        return Bytes(s.begin(), s.end());
    }
};

// One A4 page with Helvetica (WinAnsi) as F1, Helvetica-Bold as F2, and a Type0 font with a ToUnicode CMap as F3.
Bytes onePage(const std::string& content) {
    PdfBuilder b;
    int f1 = b.add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    int f2 = b.add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");
    // Type0: codes 0x0001.. map to "Привет" through a bfrange and bfchar
    std::string cmap =
        "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n1 begincodespacerange <0000> <FFFF> endcodespacerange\n"
        "2 beginbfchar <0001> <041F> <0002> <0440> endbfchar\n1 beginbfrange <0003> <0005> <0438> endbfrange\n"
        "1 beginbfchar <0006> <0442> endbfchar\nendcmap end end\n";
    int tu = b.add(PdfBuilder::stream("", cmap));
    int cid = b.add("<< /Type /Font /Subtype /CIDFontType2 /BaseFont /ABCDEF+PTSans-Regular /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /DW 550 >>");
    int f3 = b.add("<< /Type /Font /Subtype /Type0 /BaseFont /ABCDEF+PTSans-Regular /Encoding /Identity-H /DescendantFonts [" +
                   std::to_string(cid) + " 0 R] /ToUnicode " + std::to_string(tu) + " 0 R >>");
    int cs = b.add(PdfBuilder::stream("", content));
    int pages = (int)b.objs.size() + 2;
    int page = b.add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 595 842] /Contents " + std::to_string(cs) +
                     " 0 R /Resources << /Font << /F1 " + std::to_string(f1) + " 0 R /F2 " + std::to_string(f2) + " 0 R /F3 " +
                     std::to_string(f3) + " 0 R >> >> >>");
    b.add("<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    int root = b.add("<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    return b.build(root);
}

std::string line(const char* font, double size, double x, double y, const std::string& text) {
    char b[96];
    snprintf(b, sizeof(b), "BT /%s %.1f Tf %.1f %.1f Td (", font, size, x, y);
    return std::string(b) + text + ") Tj ET\n";
}

std::vector<const doc::Block*> textBlocks(const doc::Document& d) {
    std::vector<const doc::Block*> v;
    for (auto& b : d.blocks) if (b.isText() && !b.text.empty()) v.push_back(&b);
    return v;
}

}  // namespace

TEST(pdftext_glyph_names) {
    CHECK(pdf::glyphNameToUnicode("afii10017") == 0x410);
    CHECK(pdf::glyphNameToUnicode("afii10023") == 0x401);
    CHECK(pdf::glyphNameToUnicode("afii10097") == 0x44F);
    CHECK(pdf::glyphNameToUnicode("uni0416") == 0x416);
    CHECK(pdf::glyphNameToUnicode("Eacute") == 0xC9);
    CHECK(pdf::glyphNameToUnicode("ecaron") == 0x11B);
    CHECK(pdf::glyphNameToUnicode("one.oldstyle") == '1');
    CHECK(pdf::glyphNameToUnicode("g123") == 0);
}

TEST(pdftext_heading_paragraphs_hyphenation) {
    std::string c;
    c += line("F2", 20, 72, 760, "Annual Report");
    c += line("F1", 11, 72, 720, "This first paragraph is long enough to wrap onto a second line and the word at the");
    c += line("F1", 11, 72, 707, "end continues here with a long sentence that also fills the line with a hyphen-");
    c += line("F1", 11, 72, 694, "ated word to show joining.");
    c += line("F1", 11, 72, 666, "Second paragraph after a gap.");
    auto r = pdf::importPdfText(onePage(c));
    CHECK(r.ok);
    auto bs = textBlocks(r.doc);
    CHECK(bs.size() == 3);
    if (bs.size() < 3) return;
    CHECK(bs[0]->style == doc::StyleId::H1);
    CHECK(utf8Of(bs[0]->text) == "Annual Report");
    CHECK(bs[1]->style == doc::StyleId::Normal);
    CHECK(utf8Of(bs[1]->text).find("hyphenated word") != std::string::npos);
    CHECK(utf8Of(bs[1]->text).find("the end continues") != std::string::npos);
    CHECK(utf8Of(bs[2]->text) == "Second paragraph after a gap.");
    CHECK(r.doc.firstSection.pageW == 11900 && !r.doc.firstSection.landscape);
}

TEST(pdftext_type0_tounicode_and_bold) {
    std::string c = "BT /F3 12 Tf 72 700 Td <000100020003000400050006> Tj ET\n";
    c += line("F2", 12, 72, 680, "Bold line follows.");
    auto r = pdf::importPdfText(onePage(c));
    CHECK(r.ok);
    auto bs = textBlocks(r.doc);
    CHECK(!bs.empty());
    if (bs.empty()) return;
    CHECK(utf8Of(bs[0]->text) == "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB9\xD0\xBA\xD1\x82");   // bfchar + bfrange: П р и й к т
    CHECK(!bs[0]->runs.empty() && bs[0]->runs[0].fmt.font == "PT Sans");
    bool bold = false;
    for (auto* b : bs) for (auto& run : b->runs) if (run.fmt.bold == 1) bold = true;
    CHECK(bold || (bs.size() > 1 && bs[1]->style != doc::StyleId::Normal));
}

TEST(pdftext_lists_and_tables) {
    std::string c;
    c += line("F1", 11, 72, 760, "\x95 first item");
    c += line("F1", 11, 72, 746, "\x95 second item");
    c += line("F1", 11, 72, 700, "Name");
    c += line("F1", 11, 300, 700, "Quantity");
    c += line("F1", 11, 72, 686, "Apples");
    c += line("F1", 11, 300, 686, "12");
    c += line("F1", 11, 72, 672, "Pears");
    c += line("F1", 11, 300, 672, "7");
    c += line("F1", 11, 72, 630, "1. Numbered one");
    c += line("F1", 11, 72, 616, "2. Numbered two");
    auto r = pdf::importPdfText(onePage(c));
    CHECK(r.ok);
    int bullets = 0, numbers = 0, cells = 0;
    for (auto& b : r.doc.blocks) {
        if (b.list.kind == doc::ListKind::Bullet) ++bullets;
        if (b.list.kind == doc::ListKind::Decimal) ++numbers;
        if (b.cell.in()) ++cells;
    }
    CHECK(bullets == 2);
    CHECK(numbers == 2);
    CHECK(cells == 6);
    bool found = false;
    for (auto& b : r.doc.blocks) if (b.cell.in() && b.cell.row == 2 && b.cell.col == 1) found = utf8Of(b.text) == "7";
    CHECK(found);
    for (auto& b : r.doc.blocks) if (b.list.kind == doc::ListKind::Bullet) CHECK(utf8Of(b.text).find("item") == 6 || utf8Of(b.text).find("item") == 7);
}

TEST(pdftext_running_footer_removed_and_ocr_flag) {
    PdfBuilder b;
    int f1 = b.add("<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >>");
    std::vector<int> contents;
    for (int p = 0; p < 3; ++p) {
        std::string c = line("F1", 11, 72, 700, "Body text of page " + std::to_string(p + 1) + ".");
        c += line("F1", 9, 290, 30, std::to_string(p + 1));
        contents.push_back(b.add(PdfBuilder::stream("", c)));
    }
    int blank = b.add(PdfBuilder::stream("", "q 1 0 0 1 0 0 cm Q\n"));
    int pagesId = (int)b.objs.size() + 5;
    std::string kids;
    std::vector<int> ids;
    for (int p = 0; p < 4; ++p) {
        int cs = p < 3 ? contents[(size_t)p] : blank;
        ids.push_back(b.add("<< /Type /Page /Parent " + std::to_string(pagesId) + " 0 R /MediaBox [0 0 595 842] /Contents " + std::to_string(cs) +
                            " 0 R /Resources << /Font << /F1 " + std::to_string(f1) + " 0 R >> >> >>"));
        kids += std::to_string(ids.back()) + " 0 R ";
    }
    b.add("<< /Type /Pages /Kids [" + kids + "] /Count 4 >>");
    int root = b.add("<< /Type /Catalog /Pages " + std::to_string(pagesId) + " 0 R >>");
    Bytes pdf = b.build(root);
    pdf::Document d;
    std::string err;
    CHECK(d.load(pdf, err));
    if (d.pages().size() != 4) { CHECK(false); return; }
    CHECK(!pdf::extractPage(d, 0).needsOcr());
    CHECK(pdf::extractPage(d, 3).needsOcr());
    auto r = pdf::importPdfText(pdf);
    std::string all;
    for (auto& bl : r.doc.blocks) all += utf8Of(bl.text) + "|";
    CHECK(all.find("Body text of page 3.") != std::string::npos);
    CHECK(all.find("|1|") == std::string::npos && all.find("|2|") == std::string::npos);
}

// A numbered clause whose next lines start under the number is one paragraph with the number kept as text;
// a numbered item with a hanging indent stays a list item (ADR-0027).
TEST(pdftext_numbered_clause_is_one_paragraph) {
    std::string c;
    c += line("F1", 11, 72, 760, "1. This agreement is made between the parties and defines how the services are given, the");
    c += line("F1", 11, 72, 746, "terms, the price and the responsibility of the parties for the whole time of the agreement");
    c += line("F1", 11, 72, 732, "and after it.");
    c += line("F1", 11, 72, 718, "2. The second clause of the agreement is as long as the first one and takes two lines of the");
    c += line("F1", 11, 72, 704, "page with the same left edge.");
    c += line("F1", 11, 72, 660, "1. A list item with a hanging indent that is long enough to take the whole line of the page");
    c += line("F1", 11, 85, 646, "and goes on under its own text.");
    auto r = pdf::importPdfText(onePage(c));
    CHECK(r.ok);
    auto v = textBlocks(r.doc);
    CHECK(v.size() == 3);
    if (v.size() == 3) {
        CHECK(v[0]->list.kind == doc::ListKind::None);
        CHECK(utf8Of(v[0]->text).find("1. This agreement") == 0);
        CHECK(utf8Of(v[0]->text).find("and after it.") != std::string::npos);
        CHECK(v[1]->list.kind == doc::ListKind::None);
        CHECK(utf8Of(v[1]->text).find("2. The second clause") == 0);
        CHECK(v[2]->list.kind == doc::ListKind::Decimal);
        CHECK(utf8Of(v[2]->text).find("A list item") == 0);
        CHECK(utf8Of(v[2]->text).find("under its own text.") != std::string::npos);
    }
}

// "TimesNewRomanPSMT" is Times New Roman: the family is found before the "Roman" ending is cut off (ADR-0027).
TEST(pdftext_times_new_roman_family) {
    PdfBuilder b;
    int f1 = b.add("<< /Type /Font /Subtype /TrueType /BaseFont /ABCDEF+TimesNewRomanPSMT /Encoding /WinAnsiEncoding >>");
    int f2 = b.add("<< /Type /Font /Subtype /TrueType /BaseFont /ABCDEG+TimesNewRomanPS-BoldMT /Encoding /WinAnsiEncoding >>");
    int cs = b.add(PdfBuilder::stream("", line("F1", 12, 72, 760, "Plain text of the agreement.") + line("F2", 12, 72, 700, "Bold text of the agreement.")));
    int pages = (int)b.objs.size() + 2;
    int page = b.add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 595 842] /Contents " + std::to_string(cs) +
                     " 0 R /Resources << /Font << /F1 " + std::to_string(f1) + " 0 R /F2 " + std::to_string(f2) + " 0 R >> >> >>");
    b.add("<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    int root = b.add("<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    auto r = pdf::importPdfText(b.build(root));
    CHECK(r.ok);
    auto v = textBlocks(r.doc);
    CHECK(v.size() == 2);
    for (const doc::Block* p : v) {
        CHECK(!p->runs.empty());
        // the body font may stay "from the style"; a named one must be the real family
        for (auto& run : p->runs) CHECK(run.fmt.font.empty() || run.fmt.font == "Times New Roman");
    }
    bool named = false;
    for (const doc::Block* p : v) for (auto& run : p->runs) if (run.fmt.font == "Times New Roman") named = true;
    CHECK(named);
}
