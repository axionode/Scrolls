// Format tests (ADR-0022): encodings, TXT, Markdown, HTML clipboard, .scroll, template fields.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "runner.h"

#include "doc/cleanup.h"
#include "doc/profile.h"
#include "doc/serialize.h"
#include "formats/formats.h"
#include "formats/image.h"
#include "formats/pdfdoc.h"

using namespace sc;
using namespace sc::doc;
using namespace sc::fmt;

namespace {
Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string joined(const Document& d) {
    std::string s;
    for (size_t i = 0; i < d.blocks.size(); ++i) {
        if (i) s += "|";
        if (d.blocks[i].kind == BlockKind::Separator) s += "<hr>";
        else s += utf8Of(d.blocks[i].text);
    }
    return s;
}
}  // namespace

TEST(encoding_detection_cyrillic) {
    Text src = u"Договор аренды нежилого помещения, срок действия двенадцать месяцев";
    for (Encoding e : {Encoding::Cp1251, Encoding::Koi8r, Encoding::Cp866, Encoding::Utf8, Encoding::Utf16Le, Encoding::Utf8Bom}) {
        Bytes b;
        CHECK(encode(src, e, b));
        Encoding got = detectEncoding(b);
        CHECK(decode(b, got) == src);
    }
    Bytes latin = bytesOf("Caf\xE9 cr\xE8me");   // windows-1252
    CHECK(utf8Of(decode(latin, detectEncoding(latin))) == "Caf\xC3\xA9 cr\xC3\xA8me");
    std::vector<char32_t> bad;
    Bytes out;
    CHECK(!encode(u"漢", Encoding::Cp1251, out, &bad));
    CHECK(bad.size() == 1);
}

TEST(txt_import_export) {
    ImportResult r = importText(bytesOf("line one\r\nline two\r\n\r\nlast\r\n"));
    CHECK(r.ok);
    CHECK(joined(r.doc) == "line one|line two||last");
    Bytes back = exportText(r.doc, Encoding::Utf8, true);
    CHECK(std::string(back.begin(), back.end()) == "line one\r\nline two\r\n\r\nlast\r\n");
}

TEST(markdown_import) {
    std::string md = "---\ntitle: \"Отчёт\"\nauthor: Serge\n---\n# Заголовок\n\nТекст **жирный** и *курсив* [ссылка](https://a.cz).\n\n- один\n- два\n  - вложенный\n\n1. первый\n2. второй\n\n> цитата\n\n---\n\n```\ncode line 1\ncode line 2\n```\n";
    ImportResult r = importMarkdown(bytesOf(md));
    CHECK(r.ok);
    const Document& d = r.doc;
    CHECK(d.meta.get("title") == "Отчёт");
    CHECK(d.blocks[0].style == StyleId::H1);
    CHECK(utf8Of(d.blocks[1].text) == "Текст жирный и курсив ссылка.");
    bool bold = false, link = false;
    for (auto& run : d.blocks[1].runs) { if (run.fmt.bold == 1) bold = true; if (run.fmt.link == "https://a.cz") link = true; }
    CHECK(bold && link);
    CHECK(d.blocks[2].list.kind == ListKind::Bullet && d.blocks[4].list.level == 1);
    CHECK(d.blocks[5].list.kind == ListKind::Decimal);
    CHECK(d.blocks[7].style == StyleId::Quote);
    CHECK(d.blocks[8].kind == BlockKind::Separator);
    CHECK(d.blocks[9].style == StyleId::Code && utf8Of(d.blocks[10].text) == "code line 2");
    CHECK(d.blocks.size() == 11);
}

TEST(markdown_roundtrip) {
    std::string md = "# Title\n\nSome **bold** text and *italic* and `code`.\n\n- a\n- b\n\n1. x\n2. y\n\n> quote\n\n---\n\nEnd.";
    ImportResult r = importMarkdown(bytesOf(md));
    std::string out = exportMarkdown(r.doc, false);
    ImportResult r2 = importMarkdown(bytesOf(out));
    CHECK(joined(r.doc) == joined(r2.doc));
    CHECK(out.find("**bold**") != std::string::npos);
    CHECK(out.find("1. x") != std::string::npos);
}

TEST(html_clipboard_word_and_gdocs) {
    std::string cf = "Version:0.9\r\nStartHTML:00000097\r\nEndHTML:00000400\r\nStartFragment:00000133\r\nEndFragment:00000364\r\n";
    std::string frag = "<p class=MsoNormal style='margin:0'><b>Bold</b> plain <span style='color:#C00000'>red</span>&nbsp;x</p>"
                       "<p style='mso-list:l0 level1 lfo1'><span style='mso-list:Ignore'>\xC2\xB7<span>&nbsp;&nbsp;</span></span>Item one</p>";
    std::string html = cf + "<html><body><!--StartFragment-->" + frag + "<!--EndFragment--></body></html>";
    // fix offsets for the test
    size_t s = html.find("<p class"), e = html.find("<!--EndFragment");
    char buf[16];
    snprintf(buf, sizeof(buf), "%08zu", s);
    html.replace(html.find("StartFragment:") + 14, 8, buf);
    snprintf(buf, sizeof(buf), "%08zu", e);
    html.replace(html.find("EndFragment:") + 12, 8, buf);
    ImportResult r = importHtml(htmlFromClipboard(html));
    CHECK(r.ok);
    CHECK(r.doc.blocks.size() == 2);
    CHECK(utf8Of(r.doc.blocks[0].text) == "Bold plain red\xC2\xA0x");
    CHECK(r.doc.blocks[0].runs[0].fmt.bold == 1);
    bool red = false;
    for (auto& run : r.doc.blocks[0].runs) if (run.fmt.color == 0xC00000) red = true;
    CHECK(red);
    CHECK(r.doc.blocks[1].list.kind == ListKind::Bullet);
    CHECK(utf8Of(r.doc.blocks[1].text) == "Item one");
    // Google Docs wraps everything in <b style="font-weight:normal">
    ImportResult g = importHtml("<meta charset='utf-8'><b style=\"font-weight:normal;\" id=\"docs-internal-guid-1\"><p dir=\"ltr\"><span style=\"font-weight:700\">Strong</span><span> normal</span></p></b>");
    CHECK(utf8Of(g.doc.blocks[0].text) == "Strong normal");
    CHECK(g.doc.blocks[0].runs.size() == 2 && g.doc.blocks[0].runs[0].fmt.bold == 1 && g.doc.blocks[0].runs[1].fmt.bold == 0);
    // scripts, styles and comments disappear, entities decode, broken markup survives
    ImportResult x = importHtml("<style>p{}</style><script>alert(1)</script><h2>Head</h2><p>A &amp; B<p>Second <i>open");
    CHECK(joined(x.doc) == "Head|A & B|Second open");
    CHECK(x.doc.blocks[0].style == StyleId::H2);
}

TEST(html_export_reimport) {
    ImportResult r = importMarkdown(bytesOf("# Title\n\nText with **bold** and [link](https://x.org).\n\n- one\n- two\n"));
    r.doc.meta.set("title", "Doc");
    ExportStyle st;
    std::string html = exportHtml(r.doc, st);
    CHECK(html.find("<title>Doc</title>") != std::string::npos);
    CHECK(html.find("name=\"author\"") == std::string::npos);   // empty metadata is never written
    ImportResult back = importHtml(html);
    CHECK(joined(back.doc) == joined(r.doc));
}

TEST(scroll_roundtrip_and_sniff) {
    ImportResult r = importMarkdown(bytesOf("## A\n\ntext"));
    r.doc.meta.set("company", "Fayno LLC");
    Bytes z = exportScroll(r.doc);
    CHECK(sniff(z, "scroll") == Format::Scroll);
    ImportResult back = importScroll(z);
    CHECK(back.ok);
    CHECK(documentToJson(back.doc).size() > 10);
    CHECK(back.doc.blocks[0].style == StyleId::H2);
    CHECK(back.doc.meta.get("company") == "Fayno LLC");
    CHECK(sniff(bytesOf("{\\rtf1 x}"), "rtf") == Format::Rtf);
    CHECK(sniff(bytesOf("%PDF-1.7"), "pdf") == Format::Pdf);
    CHECK(sniff(bytesOf("<!DOCTYPE html><html>"), "txt") == Format::Html);
    CHECK(sniff(bytesOf("# x"), "md") == Format::Markdown);
}

TEST(template_fields) {
    ImportResult r = importText(bytesOf("Договор с {Клиент} от {Дата договора}.\n{Клиент} обязуется {не поле"));
    auto f = findFields(r.doc);
    CHECK(f.size() == 2 && f[0] == "Клиент" && f[1] == "Дата договора");
    Document filled = fillFields(r.doc, {{"Клиент", "ООО Ромашка"}, {"Дата договора", ""}});
    CHECK(joined(filled) == "Договор с ООО Ромашка от {Дата договора}.|ООО Ромашка обязуется {не поле");
}

// ---------------------------------------------------------------- DOCX

namespace {
Document sampleDoc() {
    Document d;
    auto para = [&](const char16_t* t, StyleId s = StyleId::Normal) {
        Block b = d.makeParagraph(t, s);
        d.blocks.push_back(b);
        return &d.blocks.back();
    };
    para(u"Договор аренды", StyleId::Title);
    para(u"1. Предмет", StyleId::H1);
    Block* b = para(u"Жирный и курсив, ссылка.");
    applyFmt(*b, 0, 6, [](CharFmt& f) { f.bold = 1; });
    applyFmt(*b, 9, 15, [](CharFmt& f) { f.italic = 1; f.color = 0xC00000; });
    applyFmt(*b, 17, 23, [](CharFmt& f) { f.link = "https://example.org/a?b=1&c=2"; });
    b->pf.align = Align::Justify;
    b->pf.firstLine = 709;
    Block* l1 = para(u"первый пункт");
    l1->list = {ListKind::Bullet, 0, 1, 1};
    Block* l2 = para(u"второй пункт");
    l2->list = {ListKind::Bullet, 1, 1, 1};
    Block* n1 = para(u"нумерованный");
    n1->list = {ListKind::Decimal, 0, 2, 3};
    Block sep;
    sep.kind = BlockKind::Separator;
    sep.sepKind = 1;
    d.blocks.push_back(sep);
    para(u"Таб\tи перенос");
    Block pb;
    pb.kind = BlockKind::PageBreak;
    d.blocks.push_back(pb);
    para(u"После разрыва");
    Block sb;
    sb.kind = BlockKind::SectionBreak;
    sb.sect.landscape = true;
    sb.sect.pageNumbers = 2;
    sb.sect.footer = u"Нижний колонтитул";
    d.blocks.push_back(sb);
    para(u"Альбомный лист");
    d.firstSection.pageNumbers = 1;
    for (auto& x : d.blocks) { x.id = d.newId(); normalizeRuns(x); }
    return d;
}
CharFmt charAt(const Block& b, int i) {
    int p = 0;
    for (auto& r : b.runs) {
        if (i < p + r.len) return r.fmt;
        p += r.len;
    }
    return {};
}
std::string zipText(const Bytes& z, const std::string& n) {
    std::string s;
    zipRead(z, n, s);
    return s;
}
}  // namespace

TEST(docx_roundtrip) {
    Document d = sampleDoc();
    d.meta.set("title", "Договор");
    ExportStyle st;
    Bytes z = exportDocx(d, st);
    CHECK(!z.empty());
    CHECK(sniff(z, "docx") == Format::Docx);
    // ADR-0010: only filled metadata, nothing about the app
    std::string core = zipText(z, "docProps/core.xml");
    CHECK(core.find("<dc:title>Договор</dc:title>") != std::string::npos);
    CHECK(core.find("creator") == std::string::npos);
    CHECK(!zipHas(z, "docProps/app.xml"));
    CHECK(!zipHas(z, "docProps/custom.xml"));
    std::string docXml = zipText(z, "word/document.xml");
    CHECK(docXml.find("rsid") == std::string::npos);
    CHECK(docXml.find("w:orient=\"landscape\"") != std::string::npos);
    CHECK(docXml.find("TargetMode") == std::string::npos);
    CHECK(zipText(z, "word/_rels/document.xml.rels").find("https://example.org/a?b=1&amp;c=2") != std::string::npos);

    if (const char* dump = getenv("SC_DUMP")) {
        FILE* f = fopen((std::string(dump) + "/sample.docx").c_str(), "wb");
        if (f) { fwrite(z.data(), 1, z.size(), f); fclose(f); }
    }
    ImportResult r = importDocx(z);
    CHECK(r.ok);
    CHECK(joined(r.doc) == joined(d));
    const auto& bl = r.doc.blocks;
    CHECK(bl[0].style == StyleId::Title);
    CHECK(bl[1].style == StyleId::H1);
    CHECK(bl[2].runs.size() >= 4);
    CHECK(charAt(bl[2], 1).bold == 1);
    CHECK(charAt(bl[2], 10).italic == 1 && charAt(bl[2], 10).color == 0xC00000);
    CHECK(charAt(bl[2], 18).link == "https://example.org/a?b=1&c=2");
    CHECK(charAt(bl[2], 7).bold == -1 && charAt(bl[2], 7).font.empty() && charAt(bl[2], 7).size == 0);
    CHECK(bl[2].pf.align == Align::Justify && bl[2].pf.firstLine == 709);
    CHECK(bl[2].pf.spaceAfter == kUnset && bl[2].pf.lineSpacing == kUnset);   // style values are not repeated as direct formatting
    CHECK(bl[3].list.kind == ListKind::Bullet && bl[4].list.level == 1 && bl[3].list.id == bl[4].list.id);
    CHECK(bl[5].list.kind == ListKind::Decimal && bl[5].list.start == 3 && bl[5].list.id != bl[3].list.id);
    CHECK(bl[3].pf.indentL == kUnset && bl[3].pf.spaceAfter == kUnset);
    CHECK(bl[6].kind == BlockKind::Separator && bl[6].sepKind == 1);
    CHECK(bl[7].text == u"Таб\tи перенос");
    CHECK(bl[8].kind == BlockKind::PageBreak);
    CHECK(bl[10].kind == BlockKind::SectionBreak && bl[10].sect.landscape && bl[10].sect.pageNumbers == 2);
    CHECK(bl[10].sect.footer == u"Нижний колонтитул");
    CHECK(r.doc.firstSection.pageNumbers == 1 && !r.doc.firstSection.landscape);
    CHECK(r.doc.meta.empty());                         // source metadata is shown, not adopted
    CHECK(r.sourceProps["title"] == "Договор");
    CHECK(r.sourceProps.count("author") == 0);
    // a second round trip is stable
    Bytes z2 = exportDocx(r.doc, st);
    ImportResult r2 = importDocx(z2);
    CHECK(joined(r2.doc) == joined(r.doc));
    bool same = r2.doc.blocks.size() == r.doc.blocks.size();
    for (size_t i = 0; same && i < r.doc.blocks.size(); ++i) same = r2.doc.blocks[i].sameContent(r.doc.blocks[i]);
    CHECK(same);
}

TEST(docx_no_metadata_parts_when_empty) {
    Document d = sampleDoc();
    ExportStyle st;
    Bytes z = exportDocx(d, st);
    CHECK(!zipHas(z, "docProps/core.xml"));
    CHECK(!zipHas(z, "docProps/app.xml"));
    CHECK(zipText(z, "_rels/.rels").find("core-properties") == std::string::npos);
    d.meta.set("company", "Fayno LLC");
    d.meta.set("created", "2024-03-01T09:30:00Z");
    d.meta.custom.push_back({"Owner", "text", "Fayno"});
    z = exportDocx(d, st);
    CHECK(zipText(z, "docProps/app.xml").find("<Company>Fayno LLC</Company>") != std::string::npos);
    CHECK(zipText(z, "docProps/app.xml").find("Application") == std::string::npos);
    CHECK(zipText(z, "docProps/core.xml").find("2024-03-01T09:30:00Z") != std::string::npos);
    CHECK(zipText(z, "docProps/custom.xml").find("name=\"Owner\"") != std::string::npos);
    ImportResult r = importDocx(z);
    CHECK(r.sourceProps["company"] == "Fayno LLC" && r.sourceProps["created"] == "2024-03-01T09:30:00Z" && r.sourceProps["custom:Owner"] == "Fayno");
}

TEST(docx_word_features) {
    // A small file shaped like Word output: theme fonts, styles with basedOn, numbering, footnote, revisions, fields, table.
    const std::string W = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"";
    std::vector<ZipEntry> z;
    z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
    z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>"});
    z.push_back({"docProps/core.xml", "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:creator>Иван Петров</dc:creator><cp:lastModifiedBy>Admin</cp:lastModifiedBy></cp:coreProperties>"});
    z.push_back({"word/_rels/document.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>"
        "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme\" Target=\"theme/theme1.xml\"/>"
        "<Relationship Id=\"rId4\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/footnotes\" Target=\"footnotes.xml\"/>"
        "<Relationship Id=\"rId5\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings\" Target=\"settings.xml\"/>"
        "<Relationship Id=\"rId6\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments\" Target=\"comments.xml\"/>"
        "<Relationship Id=\"rId7\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer\" Target=\"footer1.xml\"/>"
        "</Relationships>"});
    z.push_back({"word/theme/theme1.xml", "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:themeElements><a:fontScheme><a:majorFont><a:latin typeface=\"Calibri Light\"/></a:majorFont><a:minorFont><a:latin typeface=\"Calibri\"/></a:minorFont></a:fontScheme></a:themeElements></a:theme>"});
    z.push_back({"word/styles.xml", "<w:styles " + W + "><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:asciiTheme=\"minorHAnsi\" w:hAnsiTheme=\"minorHAnsi\"/><w:sz w:val=\"22\"/></w:rPr></w:rPrDefault>"
        "<w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"259\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>"
        "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"a\"><w:name w:val=\"Normal\"/></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"1\"><w:name w:val=\"heading 1\"/><w:basedOn w:val=\"a\"/><w:pPr><w:keepNext/><w:spacing w:before=\"240\" w:after=\"0\"/><w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:rFonts w:asciiTheme=\"majorHAnsi\" w:hAnsiTheme=\"majorHAnsi\"/><w:color w:val=\"2F5496\"/><w:sz w:val=\"32\"/></w:rPr></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"Custom\"><w:name w:val=\"My Head\"/><w:basedOn w:val=\"1\"/></w:style>"
        "<w:style w:type=\"character\" w:styleId=\"Strong\"><w:name w:val=\"Strong\"/><w:rPr><w:b/></w:rPr></w:style>"
        "</w:styles>"});
    z.push_back({"word/numbering.xml", "<w:numbering " + W + "><w:abstractNum w:abstractNumId=\"0\"><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/></w:lvl><w:lvl w:ilvl=\"1\"><w:numFmt w:val=\"lowerLetter\"/></w:lvl></w:abstractNum>"
        "<w:num w:numId=\"5\"><w:abstractNumId w:val=\"0\"/><w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"4\"/></w:lvlOverride></w:num></w:numbering>"});
    z.push_back({"word/footnotes.xml", "<w:footnotes " + W + "><w:footnote w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/></w:r></w:p></w:footnote>"
        "<w:footnote w:id=\"1\"><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t xml:space=\"preserve\"> Текст сноски</w:t></w:r></w:p></w:footnote></w:footnotes>"});
    z.push_back({"word/settings.xml", "<w:settings " + W + "><w:rsids><w:rsidRoot w:val=\"00A1\"/><w:rsid w:val=\"00A1\"/><w:rsid w:val=\"00B2\"/></w:rsids></w:settings>"});
    z.push_back({"word/comments.xml", "<w:comments " + W + "><w:comment w:id=\"0\" w:author=\"Reviewer\"><w:p><w:r><w:t>note</w:t></w:r></w:p></w:comment></w:comments>"});
    z.push_back({"word/footer1.xml", "<w:ftr " + W + "><w:p><w:pPr><w:jc w:val=\"right\"/></w:pPr><w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText> PAGE </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r><w:t>7</w:t></w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r></w:p></w:ftr>"});
    z.push_back({"word/document.xml", "<w:document " + W + "><w:body>"
        "<w:p w:rsidR=\"00A1\"><w:pPr><w:pStyle w:val=\"Custom\"/></w:pPr><w:r><w:t>Глава</w:t></w:r></w:p>"
        "<w:p><w:r><w:t xml:space=\"preserve\">Обычный </w:t></w:r><w:r><w:rPr><w:rStyle w:val=\"Strong\"/></w:rPr><w:t>сильный</w:t></w:r><w:ins w:author=\"Bob\"><w:r><w:t xml:space=\"preserve\"> вставка</w:t></w:r></w:ins><w:del w:author=\"Bob\"><w:r><w:delText>удалено</w:delText></w:r></w:del>"
        "<w:r><w:footnoteReference w:id=\"1\"/></w:r><w:commentRangeStart w:id=\"0\"/><w:r><w:t xml:space=\"preserve\"> </w:t></w:r><w:r><w:rPr><w:caps/></w:rPr><w:t>caps</w:t></w:r><w:r><w:rPr><w:vanish/></w:rPr><w:t>скрыто</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"5\"/></w:numPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr><w:r><w:t>пункт</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"1\"/><w:numId w:val=\"5\"/></w:numPr></w:pPr><w:r><w:t>подпункт</w:t></w:r></w:p>"
        "<w:p><w:r><w:t xml:space=\"preserve\">Стр. </w:t></w:r><w:fldSimple w:instr=\" NUMPAGES \"><w:r><w:t>3</w:t></w:r></w:fldSimple><w:r><w:br w:type=\"page\"/></w:r><w:r><w:t>дальше</w:t></w:r></w:p>"
        "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>A1</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>B1</w:t></w:r></w:p><w:p><w:r><w:t>B1b</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
        "<w:p><w:pPr><w:pBdr><w:bottom w:val=\"double\" w:sz=\"6\"/></w:pBdr></w:pPr></w:p>"
        "<w:sdt><w:sdtContent><w:p><w:r><w:t>в элементе</w:t></w:r></w:p></w:sdtContent></w:sdt>"
        "<w:sectPr><w:footerReference w:type=\"default\" r:id=\"rId7\"/><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1134\" w:right=\"850\" w:bottom=\"1134\" w:left=\"1701\" w:header=\"708\" w:footer=\"708\"/></w:sectPr>"
        "</w:body></w:document>"});
    Bytes file = zipWrite(z);
    ImportResult r = importDocx(file);
    CHECK(r.ok);
    CHECK(joined(r.doc) == "Глава|Обычный сильный вставка1 CAPS|пункт|подпункт|Стр. 3||дальше|A1|B1|B1b|<hr>|в элементе|<hr>|Примечания|1.  Текст сноски");
    const auto& bl = r.doc.blocks;
    CHECK(bl[0].style == StyleId::H1);                                       // style chain: My Head -> heading 1
    CHECK(charAt(bl[0], 1).font == "Calibri Light" && charAt(bl[0], 1).color == 0x2F5496 && charAt(bl[0], 1).size == 0);
    CHECK(charAt(bl[1], 1).font.empty() && charAt(bl[1], 1).size == 0);   // Calibri 11 is the default body text
    CHECK(charAt(bl[1], 9).bold == 1);                                        // character style
    CHECK(bl[1].pf.spaceAfter == 160 && bl[1].pf.lineSpacing == 107);
    int fnPos = (int)bl[1].text.find(u'1');
    CHECK(charAt(bl[1], fnPos).vert == 1);
    CHECK(bl[2].list.kind == ListKind::Decimal && bl[2].list.start == 4 && bl[2].pf.indentL == 720 && bl[2].pf.firstLine == -360);
    CHECK(bl[3].list.kind == ListKind::LowerLetter && bl[3].list.level == 1 && bl[3].list.id == bl[2].list.id);
    CHECK(bl[3].pf.indentL == kUnset);
    CHECK(bl[5].kind == BlockKind::PageBreak);
    CHECK(bl[10].kind == BlockKind::Separator && bl[10].sepKind == 2);
    // the table stays a table: one row, two cells, the second with two paragraphs
    CHECK(bl[7].cell.in() && bl[7].cell.row == 0 && bl[7].cell.col == 0);
    CHECK(bl[8].cell.col == 1 && bl[9].cell.sameCell(bl[8].cell) && bl[8].cell.table == bl[7].cell.table);
    CHECK(!bl[6].cell.in() && !bl[10].cell.in());
    CHECK(r.doc.firstSection.marginL == 1701 && r.doc.firstSection.marginR == 850);
    CHECK(r.doc.firstSection.pageNumbers == 2 && r.doc.firstSection.footer.empty());
    CHECK(r.report.count("footnotes") == 1 && r.report.count("revisions") >= 2 && r.report.count("tables") == 0);
    CHECK(r.report.count("comments") == 1 && r.report.count("fields") == 1);
    CHECK(r.sourceProps["author"] == "Иван Петров" && r.sourceProps["lastModifiedBy"] == "Admin");
    auto has = [&](const std::string& t) { for (auto& x : r.traces) if (x == t) return true; return false; };
    CHECK(has("rsid:2") && has("comment_author:Reviewer") && has("revision_author:Bob") && has("hidden_text:6"));
    CHECK(r.doc.meta.empty());
}

TEST(docx_list_level_indent) {
    // Shaped like generated files (python-docx, docx-js, Google Docs export): the list indent lives in the
    // numbering level, the paragraph only names "List Paragraph" whose own indent is left 720 without hanging.
    const std::string W = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"";
    std::vector<ZipEntry> z;
    z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
    z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"});
    z.push_back({"word/_rels/document.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/></Relationships>"});
    z.push_back({"word/styles.xml", "<w:styles " + W + "><w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"ListParagraph\"><w:name w:val=\"List Paragraph\"/><w:basedOn w:val=\"Normal\"/><w:pPr><w:ind w:left=\"720\"/><w:contextualSpacing/></w:pPr></w:style></w:styles>"});
    z.push_back({"word/numbering.xml", "<w:numbering " + W + "><w:abstractNum w:abstractNumId=\"0\">"
        "<w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"\u2022\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl>"
        "<w:lvl w:ilvl=\"1\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"o\"/><w:pPr><w:ind w:left=\"1440\" w:hanging=\"360\"/></w:pPr></w:lvl>"
        "</w:abstractNum><w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num></w:numbering>"});
    z.push_back({"word/document.xml", "<w:document " + W + "><w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"ListParagraph\"/><w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr></w:pPr><w:r><w:t>first item that is long enough</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val=\"ListParagraph\"/><w:numPr><w:ilvl w:val=\"1\"/><w:numId w:val=\"1\"/></w:numPr></w:pPr><w:r><w:t>nested</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val=\"ListParagraph\"/><w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr><w:ind w:left=\"1000\" w:hanging=\"500\"/></w:pPr><w:r><w:t>direct indent wins</w:t></w:r></w:p>"
        "</w:body></w:document>"});
    ImportResult r = importDocx(zipWrite(z));
    CHECK(r.ok);
    const auto& bl = r.doc.blocks;
    CHECK(bl.size() >= 3);
    CHECK(bl[0].list.kind == ListKind::Bullet && bl[0].pf.indentL == 720 && bl[0].pf.firstLine == -360);
    CHECK(bl[1].list.level == 1 && bl[1].pf.indentL == 1440 && bl[1].pf.firstLine == -360);
    CHECK(bl[2].pf.indentL == 1000 && bl[2].pf.firstLine == -500);
    // contextual spacing: no gap between items of one list style
    CHECK(bl[0].pf.spaceAfter == 0 && bl[1].pf.spaceBefore == 0 && bl[1].pf.spaceAfter == 0 && bl[2].pf.spaceBefore == 0);
    // the hang decides where the marker goes: left of the text by the hanging indent
    Profile prof = classicProfile();
    ResolvedPara rp = resolvePara(prof, bl[0]);
    CHECK(rp.indentL == 720 && rp.firstLine == -360);
    // saving keeps the hanging indent
    Bytes out = exportDocx(r.doc, {});
    std::string xml = zipText(out, "word/document.xml");
    CHECK(xml.find("w:hanging=\"360\"") != std::string::npos);
}

TEST(docx_embedded_fonts_obfuscated) {
    Document d;
    Block b = d.makeParagraph(u"Jost text");
    applyFmt(b, 0, 4, [](CharFmt& f) { f.font = "Jost"; f.bold = 1; });
    normalizeRuns(b);
    d.blocks.push_back(b);
    static Bytes fake(200);
    for (size_t i = 0; i < fake.size(); ++i) fake[i] = (uint8_t)(i * 7 + 3);
    ExportStyle st;
    st.fontData = [](const std::string& fam, bool, bool) -> const Bytes* { return fam == "Jost" ? &fake : nullptr; };
    Bytes z = exportDocx(d, st);
    std::string table = zipText(z, "word/fontTable.xml");
    CHECK(table.find("<w:embedBold") != std::string::npos);
    CHECK(table.find("Times New Roman\"><w:embed") == std::string::npos);   // system fonts are never embedded
    size_t k = table.find("w:fontKey=\"");
    CHECK(k != std::string::npos);
    std::string guid = table.substr(k + 11, 38);
    std::string font = zipText(z, "word/fonts/font1.odttf");
    CHECK(font.size() == fake.size());
    // de-obfuscate per ECMA-376: XOR the first 32 bytes with the reversed GUID bytes
    std::string hex;
    for (char c : guid) if (isxdigit((unsigned char)c)) hex += c;
    unsigned char key[16];
    for (int i = 0; i < 16; ++i) key[15 - i] = (unsigned char)strtoul(hex.substr((size_t)i * 2, 2).c_str(), nullptr, 16);
    for (int i = 0; i < 32; ++i) font[(size_t)i] = (char)((unsigned char)font[(size_t)i] ^ key[i % 16]);
    CHECK(Bytes(font.begin(), font.end()) == fake);
    CHECK(zipText(z, "word/settings.xml").find("embedTrueTypeFonts") != std::string::npos);
    CHECK(zipText(z, "[Content_Types].xml").find("obfuscatedFont") != std::string::npos);
}

// Manual check: SC_IMPORT_DOCX=<file> prints what the importer makes of a real file.
TEST(docx_import_env) {
    const char* path = getenv("SC_IMPORT_DOCX");
    if (!path) return;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    Bytes data;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
    ImportResult r = importDocx(data);
    printf("ok=%d blocks=%zu\n", (int)r.ok, r.doc.blocks.size());
    for (auto& b : r.doc.blocks) {
        printf("  [%s k%d list%d/%d pf(al%d il%d fl%d sa%d ls%d)] %s\n", styleKey(b.style), (int)b.kind, (int)b.list.kind, b.list.level, (int)b.pf.align,
               b.pf.indentL, b.pf.firstLine, b.pf.spaceAfter, b.pf.lineSpacing, utf8Of(b.text).c_str());
        for (auto& rr : b.runs) printf("      run %d font='%s' size=%d b%d i%d col=%lld\n", rr.len, rr.fmt.font.c_str(), rr.fmt.size, rr.fmt.bold, rr.fmt.italic, (long long)rr.fmt.color);
    }
    for (auto& [k, v] : r.sourceProps) printf("  prop %s = %s\n", k.c_str(), v.c_str());
    for (auto& t : r.traces) printf("  trace %s\n", t.c_str());
    for (auto& t : r.report.notes) printf("  note %s\n", t.c_str());
}

namespace {
// a minimal JPEG with an EXIF block: Make "TestCam", GPS 55°45'21" N, 37°37'2" E
std::string jpegWithGps() {
    std::string t = "II*";
    t += '\0';
    auto u16 = [&](uint16_t v) { t += (char)(v & 0xFF); t += (char)(v >> 8); };
    auto u32 = [&](uint32_t v) { u16((uint16_t)(v & 0xFFFF)); u16((uint16_t)(v >> 16)); };
    u32(8);                            // IFD0 at 8
    u16(2);                            // two entries
    u16(0x010F); u16(2); u32(8); u32(38);        // Make, ASCII, 8 bytes at 38
    u16(0x8825); u16(4); u32(1); u32(46);        // GPS IFD at 46
    u32(0);
    t += std::string("TestCam\0", 8);  // 38..46
    u16(4);                            // GPS IFD: 4 entries
    u16(1); u16(2); u32(2); t += 'N'; t += '\0'; u16(0);
    u16(2); u16(5); u32(3); u32(100);
    u16(3); u16(2); u32(2); t += 'E'; t += '\0'; u16(0);
    u16(4); u16(5); u32(3); u32(124);
    u32(0);
    while (t.size() < 100) t += '\0';
    u32(55); u32(1); u32(45); u32(1); u32(21); u32(1);   // 100: lat
    u32(37); u32(1); u32(37); u32(1); u32(2); u32(1);    // 124: lon
    std::string app1 = std::string("Exif\0\0", 6) + t;
    std::string j = "\xFF\xD8\xFF\xE1";
    size_t len = app1.size() + 2;
    j += (char)(len >> 8);
    j += (char)(len & 0xFF);
    j += app1;
    j += "\xFF\xD9";
    return j;
}
}  // namespace

TEST(exif_gps) {
    ExifInfo e;
    CHECK(readExif(jpegWithGps(), e));
    CHECK(e.gps && e.make == "TestCam");
    CHECK(e.lat > 55.755 && e.lat < 55.757 && e.lon > 37.617 && e.lon < 37.618);
}

TEST(docx_origin_clues) {
    const std::string W = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"";
    std::vector<ZipEntry> z;
    z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
    z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties\" Target=\"docProps/app.xml\"/></Relationships>"});
    z.push_back({"docProps/app.xml", "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>Microsoft Office Word</Application><AppVersion>16.0000</AppVersion></Properties>"});
    z.push_back({"word/_rels/document.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings\" Target=\"settings.xml\"/>"
        "<Relationship Id=\"rId9\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" Target=\"file://FILESRV/share/contracts/a.docx\" TargetMode=\"External\"/></Relationships>"});
    z.push_back({"word/_rels/settings.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/attachedTemplate\" Target=\"file:///C:\\Users\\Ivan\\AppData\\Roaming\\Microsoft\\Templates\\Normal.dotm\" TargetMode=\"External\"/></Relationships>"});
    z.push_back({"word/settings.xml", "<w:settings " + W + "><w:attachedTemplate r:id=\"rId1\"/><w:themeFontLang w:val=\"ru-RU\"/><w:decimalSymbol w:val=\",\"/><w:listSeparator w:val=\";\"/></w:settings>"});
    z.push_back({"word/media/image1.jpeg", jpegWithGps()});
    z.push_back({"word/printerSettings/printerSettings1.bin", std::string("H\0P\0 \0L\0a\0s\0e\0r\0", 16) + std::string(200, '\0')});
    z.push_back({"word/document.xml", "<w:document " + W + "><w:body><w:p><w:r><w:rPr><w:lang w:val=\"cs-CZ\"/></w:rPr><w:t>Text</w:t></w:r></w:p></w:body></w:document>"});
    ImportResult r = importDocx(zipWrite(z));
    CHECK(r.ok);
    auto get = [&](const std::string& k) {
        std::string all;
        for (auto& [kk, v] : r.origin) if (kk == k) { if (!all.empty()) all += "|"; all += v; }
        return all;
    };
    CHECK(get("app") == "Microsoft Office Word 16.0000");
    CHECK(get("os") == "Windows");
    CHECK(get("user") == "Ivan");
    CHECK(get("machine") == "FILESRV");
    CHECK(get("ui_lang") == "ru-RU");
    CHECK(get("decimal") == ",  ;");
    CHECK(get("lang") == "cs-CZ");
    CHECK(get("printer") == "HP Laser");
    CHECK(get("gps").rfind("55.75", 0) == 0);
    CHECK(get("camera") == "TestCam");
    ImportResult plain = importDocx(exportDocx(r.doc, ExportStyle{}));
    CHECK(plain.origin.empty() || get("gps") != "");   // our own export carries none of these clues
    for (auto& [k, v] : plain.origin) CHECK(k != "gps" && k != "user" && k != "printer" && k != "machine");
}

TEST(docx_table_roundtrip) {
    Document d;
    d.blocks.push_back(d.makeParagraph(u"До таблицы"));
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c) {
            Block b = d.makeParagraph(textOf("r" + std::to_string(r) + "c" + std::to_string(c)));
            b.cell = {7, (uint16_t)r, (uint16_t)c, 1, 0, 3000, c == 1 ? (int64_t)0xFFF2CC : -1, r == 0};
            d.blocks.push_back(b);
        }
    // a merged cell spanning two columns in a third row, and a second paragraph in it
    Block m = d.makeParagraph(u"итого");
    m.cell = {7, 2, 0, 2, 0, 6000, -1, false};
    d.blocks.push_back(m);
    Block m2 = d.makeParagraph(u"вторая строка ячейки");
    m2.cell = m.cell;
    d.blocks.push_back(m2);
    Block last = d.makeParagraph(u"x");
    last.cell = {7, 2, 2, 1, 0, 3000, -1, false};
    d.blocks.push_back(last);
    for (auto& b : d.blocks) normalizeRuns(b);
    Bytes z = exportDocx(d, ExportStyle{});
    std::string xml = zipText(z, "word/document.xml");
    CHECK(xml.find("<w:tbl>") != std::string::npos && xml.find("<w:gridSpan w:val=\"2\"/>") != std::string::npos);
    CHECK(xml.find("w:fill=\"FFF2CC\"") != std::string::npos && xml.find("<w:tblHeader/>") != std::string::npos);
    ImportResult r = importDocx(z);
    CHECK(r.ok);
    const auto& bl = r.doc.blocks;
    int cells = 0;
    for (auto& b : bl) cells += b.cell.in();
    CHECK(cells == 9);
    CHECK(bl[1].cell.header && bl[2].cell.shade == 0xFFF2CC && bl[2].cell.width == 3000);
    CHECK(bl[7].cell.span == 2 && bl[8].cell.sameCell(bl[7].cell) && bl[8].text == u"вторая строка ячейки");
    CHECK(bl[9].cell.col == 2 && bl[9].cell.row == 2);
    CHECK(!bl.back().cell.in() || bl.back().text == u"x");
    // cleanup keeps the table and its cells
    uint32_t lid = 1;
    CleanupResult cr = runCleanup(r.doc.blocks, cleanupDefaults(true), [](void* c) { return static_cast<Document*>(c)->newId(); }, &r.doc, lid);
    // cleanup keeps the table and every cell (paragraphs inside one cell may still be joined)
    std::set<std::pair<int, int>> distinct;
    for (auto& b : cr.blocks) if (b.cell.in()) distinct.insert({b.cell.row, b.cell.col});
    CHECK(distinct.size() == 8);
    // other writers
    std::string html = exportHtml(r.doc, ExportStyle{});
    CHECK(html.find("<table") != std::string::npos && html.find("colspan=\"2\"") != std::string::npos);
    std::string md = exportMarkdown(r.doc, false);
    CHECK(md.find("| r0c0 | r0c1 | r0c2 |") != std::string::npos && md.find("| --- | --- | --- |") != std::string::npos);
    Bytes txt = exportText(r.doc, Encoding::Utf8, false);
    std::string ts(txt.begin(), txt.end());
    CHECK(ts.find("r1c0\tr1c1\tr1c2") != std::string::npos);
    // .scroll keeps every cell property
    ImportResult sc = importScroll(exportScroll(r.doc));
    CHECK(sc.ok && sc.doc.blocks[7].cell == r.doc.blocks[7].cell);
}

TEST(html_tables_stay_tables) {
    ImportResult r = importHtml("<p>До</p><table><tr><th>Товар</th><th>Цена</th></tr><tr><td>Стол</td><td>1000</td></tr><tr><td colspan=2>Итого</td></tr></table><p>После</p>");
    const auto& b = r.doc.blocks;
    int cells = 0;
    for (auto& x : b) cells += x.cell.in();
    CHECK(cells == 5);
    CHECK(b[1].cell.header && b[1].text == u"Товар" && b[2].cell.col == 1);
    CHECK(b[5].cell.span == 2 && b[5].cell.row == 2);
    CHECK(!b.front().cell.in() && b.back().text == u"После" && !b.back().cell.in());
}

TEST(docx_header_footer_lines) {
    Document d = sampleDoc();
    d.firstSection.header = u"ООО «Ромашка»\nИНН 123";
    d.firstSection.footer = u"Конфиденциально";
    d.firstSection.pageNumbers = 2;
    d.firstSection.firstDifferent = true;
    d.firstSection.hfColor = 0x0F6FC6;
    Bytes z = exportDocx(d, ExportStyle{});
    std::string hdr = zipText(z, "word/header1.xml");
    CHECK(hdr.find("0F6FC6") != std::string::npos);
    CHECK(hdr.find("<w:br/>") != std::string::npos);
    ImportResult r = importDocx(z);
    CHECK(r.ok);
    CHECK(r.doc.firstSection.header == u"ООО «Ромашка»\nИНН 123");
    CHECK(r.doc.firstSection.footer == u"Конфиденциально");
    CHECK(r.doc.firstSection.pageNumbers == 2);
    CHECK(r.doc.firstSection.firstDifferent);
    CHECK(r.doc.firstSection.hfColor == 0x0F6FC6);
}

static Bytes tinyPng() {
    sc::img::Rgba im;
    im.w = 4;
    im.h = 3;
    im.px.assign(4 * 3 * 4, 0);
    for (int i = 0; i < 12; ++i) { im.px[(size_t)i * 4] = 200; im.px[(size_t)i * 4 + 3] = (u8)(i * 20); }
    return sc::img::encodePng(im);
}

TEST(png_codec_and_base64) {
    Bytes png = tinyPng();
    CHECK(!png.empty());
    sc::img::Info info;
    CHECK(sc::img::probe(png, info) && info.mime == "image/png" && info.w == 4 && info.h == 3);
    sc::img::Rgba back;
    CHECK(sc::img::decodePng(png, back) && back.w == 4 && back.px[3 * 4 + 3] == 60 && back.px[0] == 200);
    std::string b64 = sc::img::base64(png);
    CHECK(sc::img::unbase64(b64) == png);
    CHECK(sc::img::base64(Bytes{'a'}) == "YQ==");
}

TEST(facsimile_processing) {
    sc::img::Rgba im;
    im.w = 20;
    im.h = 10;
    im.px.assign(20 * 10 * 4, 255);   // white sheet
    for (int x = 5; x < 15; ++x) { u8* p = im.at(x, 5); p[0] = p[1] = p[2] = 20; }   // a dark stroke
    sc::img::removeBackground(im, 230, 30);
    CHECK(im.at(0, 0)[3] == 0);
    CHECK(im.at(7, 5)[3] == 255);
    sc::img::autoCrop(im, 1);
    CHECK(im.w == 12 && im.h == 3);
    sc::img::recolor(im, 0x1F3BA8);
    CHECK(im.at(1, 1)[2] == 0xA8 && im.at(1, 1)[3] == 255);
}

TEST(jpeg_strip_exif) {
    // SOI, APP1 Exif with orientation 6, APP0, SOS, data, EOI
    Bytes j = {0xFF, 0xD8};
    Bytes tiff = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0, 0, 0, 0};
    Bytes app1 = {'E', 'x', 'i', 'f', 0, 0};
    app1.insert(app1.end(), tiff.begin(), tiff.end());
    j.push_back(0xFF); j.push_back(0xE1); j.push_back(0); j.push_back((u8)(app1.size() + 2));
    j.insert(j.end(), app1.begin(), app1.end());
    Bytes app0 = {0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 1, 0, 72, 0, 72, 0, 0};
    j.insert(j.end(), app0.begin(), app0.end());
    Bytes sos = {0xFF, 0xDA, 0, 2, 1, 2, 3, 0xFF, 0xD9};
    j.insert(j.end(), sos.begin(), sos.end());
    int orient = 0;
    Bytes clean = sc::img::stripJpeg(j, &orient);
    CHECK(orient == 6);
    CHECK(clean.size() == j.size() - app1.size() - 4);
    CHECK(std::search(clean.begin(), clean.end(), app1.begin(), app1.begin() + 4) == clean.end());
}

TEST(rtf_roundtrip) {
    Document d = sampleDoc();
    Media m;
    m.mime = "image/png";
    m.data = tinyPng();
    m.pxW = 4;
    m.pxH = 3;
    uint64_t mid = d.addMedia(m);
    CharFmt imf;
    imf.img = mid;
    imf.imgW = 600;
    imf.imgH = 450;
    insertText(d.blocks[2], 3, Text(1, kObject), imf);
    d.meta.set("title", "Договор");
    d.firstSection.header = u"ООО «Ромашка»";
    std::string rtf = exportRtf(d, ExportStyle{});
    if (const char* dump = getenv("SC_DUMP")) {
        FILE* f = fopen((std::string(dump) + "/sample.rtf").c_str(), "wb");
        if (f) { fwrite(rtf.data(), 1, rtf.size(), f); fclose(f); }
    }
    CHECK(rtf.rfind("{\\rtf1", 0) == 0);
    CHECK(rtf.find("Scrolls") == std::string::npos);
    CHECK(rtf.find("{\\title ") != std::string::npos);
    ImportResult r = importRtf(Bytes(rtf.begin(), rtf.end()));
    CHECK(r.ok);
    std::vector<std::u16string> texts;
    for (auto& b : r.doc.blocks) if (b.isText()) texts.push_back(b.text);
    CHECK(std::find(texts.begin(), texts.end(), u"Договор аренды") != texts.end());
    CHECK(std::find(texts.begin(), texts.end(), u"Таб\tи\u2028перенос") != texts.end());
    const Block* p = nullptr;
    for (auto& b : r.doc.blocks) if (b.text.find(u"курсив") != Text::npos) p = &b;
    CHECK(p != nullptr);
    if (p) {
        CHECK(charAt(*p, 0).bold == 1);
        CHECK(charAt(*p, 10).italic == 1 && charAt(*p, 10).color == 0xC00000);
        CHECK(p->text[3] == kObject && charAt(*p, 3).img != 0 && charAt(*p, 3).imgW == 600);
        CHECK(charAt(*p, 19).link == "https://example.org/a?b=1&c=2");
        CHECK(p->pf.align == Align::Justify);
    }
    CHECK(r.doc.media.size() == 1 && r.doc.media.begin()->second.data == m.data);
    int lists = 0, pagebreaks = 0, sections = 0;
    for (auto& b : r.doc.blocks) {
        lists += b.list.kind != ListKind::None;
        pagebreaks += b.kind == BlockKind::PageBreak;
        if (b.kind == BlockKind::SectionBreak) { ++sections; CHECK(b.sect.landscape && b.sect.footer == u"Нижний колонтитул" && b.sect.pageNumbers == 2); }
    }
    CHECK(lists == 3 && pagebreaks == 1 && sections == 1);
    CHECK(r.doc.firstSection.header == u"ООО «Ромашка»" && r.doc.firstSection.pageNumbers == 1);
    CHECK(r.sourceProps["title"] == "Договор");
    CHECK(r.doc.meta.empty());
}

TEST(rtf_word_snippet) {
    std::string s =
        "{\\rtf1\\ansi\\ansicpg1250\\deff0{\\fonttbl{\\f0\\froman\\fcharset238 Times New Roman;}{\\f1\\fswiss\\fcharset204 Arial;}}"
        "{\\colortbl;\\red0\\green0\\blue0;\\red255\\green0\\blue0;}"
        "{\\*\\generator Riched20 10.0.19041}\\viewkind4\\uc1 "
        "\\pard\\sa200\\qc\\f0\\fs24 P\\'f8\\'edli\\'9a \\b\\'9elu\\'9dou\\'e8k\\'fd\\b0\\par "
        "\\pard\\f1\\u1055?\\u1088?\\u1080?\\u1074?\\u1077?\\u1090? {\\field{\\*\\fldinst{HYPERLINK \"https://a.cz\"}}{\\fldrslt{\\cf2 odkaz}}}\\par "
        "\\trowd\\trgaph108\\cellx3000\\clcbpat2\\cellx6000\\pard\\intbl A1\\cell B1\\cell\\row "
        "\\trowd\\trgaph108\\cellx3000\\cellx6000\\pard\\intbl A2\\cell B2\\cell\\row "
        "\\pard Konec\\par}";
    ImportResult r = importRtf(Bytes(s.begin(), s.end()));
    CHECK(r.ok);
    std::vector<const Block*> ps;
    for (auto& b : r.doc.blocks) if (b.isText()) ps.push_back(&b);
    CHECK(ps.size() >= 7);
    if (ps.size() >= 7) {
        CHECK(ps[0]->text == u"Příliš žluťoučký" || ps[0]->text == u"Příliš žluťoučký ");
        CHECK(ps[0]->pf.align == Align::Center);
        CHECK(charAt(*ps[0], 8).bold == 1);
        CHECK(ps[1]->text.rfind(u"Привет odkaz", 0) == 0);
        CHECK(charAt(*ps[1], 8).link == "https://a.cz" && charAt(*ps[1], 8).color == 0xFF0000);
        CHECK(ps[2]->cell.in() && ps[2]->text == u"A1" && ps[3]->cell.col == 1 && ps[3]->cell.shade == 0xFF0000);
        CHECK(ps[4]->cell.row == 1 && ps[5]->text == u"B2" && ps[2]->cell.width == 3000);
        CHECK(!ps[6]->cell.in() && ps[6]->text == u"Konec");
    }
}

TEST(docx_pictures_and_floats) {
    Document d = sampleDoc();
    Media m;
    m.mime = "image/png";
    m.data = tinyPng();
    m.pxW = 4;
    m.pxH = 3;
    uint64_t mid = d.addMedia(m);
    CharFmt imf;
    imf.img = mid;
    imf.imgW = 1500;
    imf.imgH = 1125;
    insertText(d.blocks[2], 0, Text(1, kObject), imf);
    Float here;
    here.id = d.newId();
    here.kind = 1;
    here.media = mid;
    here.rule = FloatRule::Here;
    here.anchor = d.blocks[3].id;
    here.x = 6000;
    here.y = -200;
    here.w = 2268;
    here.h = 1134;
    Float all = here;
    all.id = d.newId();
    all.rule = FloatRule::All;
    all.x = 8000;
    all.y = 14000;
    all.behind = true;
    d.floats = {here, all};
    Bytes z = exportDocx(d, ExportStyle{});
    if (const char* dump = getenv("SC_DUMP")) {
        FILE* f = fopen((std::string(dump) + "/pictures.docx").c_str(), "wb");
        if (f) { fwrite(z.data(), 1, z.size(), f); fclose(f); }
    }
    std::string doc = zipText(z, "word/document.xml");
    CHECK(doc.find("<wp:inline") != std::string::npos);
    CHECK(doc.find("<wp:anchor") != std::string::npos && doc.find("relativeFrom=\"paragraph\"") != std::string::npos);
    CHECK(zipHas(z, "word/media/image1.png"));
    std::string hdr = zipText(z, "word/header1.xml");
    CHECK(hdr.find("<wp:anchor") != std::string::npos && hdr.find("behindDoc=\"1\"") != std::string::npos);
    CHECK(zipText(z, "word/_rels/header1.xml.rels").find("media/image1.png") != std::string::npos);
    CHECK(zipText(z, "[Content_Types].xml").find("image/png") != std::string::npos);
    ImportResult r = importDocx(z);
    CHECK(r.ok);
    CHECK(r.doc.media.size() == 1);
    const Block* p = nullptr;
    for (auto& b : r.doc.blocks) if (b.text.find(u"Жирный") != Text::npos) p = &b;
    CHECK(p && p->text[0] == kObject && charAt(*p, 0).img && charAt(*p, 0).imgW == 1500 && charAt(*p, 0).imgH == 1125);
    CHECK(r.doc.floats.size() == 2);
    int nHere = 0, nAll = 0;
    for (auto& f : r.doc.floats) {
        if (f.rule == FloatRule::Here) {
            ++nHere;
            int bi = r.doc.find(f.anchor);
            CHECK(bi >= 0 && r.doc.blocks[(size_t)bi].text == u"первый пункт");
            CHECK(f.x == 6000 && f.y == -200 && f.w == 2268 && !f.behind);
        }
        if (f.rule == FloatRule::All) { ++nAll; CHECK(f.behind && f.x == 8000 && f.y == 14000 && f.yFromPage); }
    }
    CHECK(nHere == 1 && nAll == 1);
    // the document JSON keeps floats and, for .scroll, the pictures
    std::string js = documentToJson(r.doc);
    Document back;
    CHECK(documentFromJson(js, back) && back.floats.size() == 2 && back.media.size() == 1 && back.media.begin()->second.data == m.data);
    std::string noMedia = documentToJson(r.doc, false);
    CHECK(noMedia.find("\"media\"") == std::string::npos);
}

TEST(html_pictures) {
    Document d;
    Block b = d.makeParagraph(u"До  после");
    Media m;
    m.mime = "image/png";
    m.data = tinyPng();
    m.pxW = 4;
    m.pxH = 3;
    uint64_t mid = d.addMedia(m);
    CharFmt f;
    f.img = mid;
    f.imgW = 600;
    f.imgH = 450;
    insertText(b, 3, Text(1, kObject), f);
    d.blocks.push_back(b);
    std::string html = exportHtml(d, ExportStyle{});
    CHECK(html.find("data:image/png;base64,") != std::string::npos && html.find("width=\"40\"") != std::string::npos);
    ImportResult r = importHtml(html);
    CHECK(r.ok && r.doc.media.size() == 1);
    const Block& p = r.doc.blocks[0];
    int k = (int)p.text.find(kObject);
    CHECK(k > 0 && charAt(p, k).imgW == 600 && charAt(p, k).imgH == 450);
    Bytes txt = exportText(d, Encoding::Utf8, false);
    CHECK(std::string(txt.begin(), txt.end()).find("\xEF\xBF\xBC") == std::string::npos);
}

TEST(odt_roundtrip) {
    Document d = sampleDoc();
    Media m;
    m.mime = "image/png";
    m.data = tinyPng();
    m.pxW = 4;
    m.pxH = 3;
    uint64_t mid = d.addMedia(m);
    CharFmt imf;
    imf.img = mid;
    imf.imgW = 1440;
    imf.imgH = 1080;
    insertText(d.blocks[2], 0, Text(1, kObject), imf);
    // a 2x2 table with a shaded header cell
    uint32_t tid = 7;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c) {
            Block b = d.makeParagraph(textOf(std::string(1, (char)('A' + c)) + std::to_string(r + 1)));
            b.cell = {tid, (uint16_t)r, (uint16_t)c, 1, 0, 3000, r == 0 && c == 0 ? 0xFFF2CC : -1, r == 0};
            b.id = d.newId();
            d.blocks.insert(d.blocks.begin() + 3 + r * 2 + c, b);
        }
    Float fl;
    fl.id = d.newId();
    fl.media = mid;
    fl.rule = FloatRule::Here;
    fl.anchor = d.blocks[1].id;
    fl.x = 5000;
    fl.y = 100;
    fl.w = 2000;
    fl.h = 1000;
    d.floats.push_back(fl);
    d.meta.set("title", "Договор");
    d.firstSection.header = u"Шапка";
    ExportStyle st;
    Bytes z = exportOdt(d, st);
    CHECK(sniff(z, "odt") == Format::Odt);
    std::string mime;
    CHECK(zipRead(z, "mimetype", mime) && mime == "application/vnd.oasis.opendocument.text");
    std::string meta = zipText(z, "meta.xml");
    CHECK(meta.find("<dc:title>Договор</dc:title>") != std::string::npos && meta.find("generator") == std::string::npos);
    CHECK(zipHas(z, "Pictures/1.png"));
    if (const char* dump = getenv("SC_DUMP")) {
        FILE* f = fopen((std::string(dump) + "/sample.odt").c_str(), "wb");
        if (f) { fwrite(z.data(), 1, z.size(), f); fclose(f); }
    }
    ImportResult r = importOdt(z);
    CHECK(r.ok);
    std::vector<const Block*> ps;
    for (auto& b : r.doc.blocks) if (b.isText()) ps.push_back(&b);
    auto find = [&](const char16_t* t) -> const Block* { for (auto* b : ps) if (b->text.find(t) != Text::npos) return b; return nullptr; };
    const Block* title = find(u"Договор аренды");
    CHECK(title && title->style == StyleId::Title);
    const Block* h1 = find(u"1. Предмет");
    CHECK(h1 && h1->style == StyleId::H1);
    const Block* p = find(u"Жирный");
    CHECK(p && p->text[0] == kObject && charAt(*p, 0).imgW == 1440 && charAt(*p, 1).bold == 1);
    if (p) CHECK(charAt(*p, 18).link == "https://example.org/a?b=1&c=2" && p->pf.align == Align::Justify);
    const Block* a1 = find(u"A1");
    CHECK(a1 && a1->cell.in() && a1->cell.shade == 0xFFF2CC && a1->cell.header);
    const Block* b2 = find(u"B2");
    CHECK(b2 && b2->cell.row == 1 && b2->cell.col == 1 && b2->cell.table == a1->cell.table);
    const Block* l2 = find(u"второй пункт");
    CHECK(l2 && l2->list.kind == ListKind::Bullet && l2->list.level == 1);
    const Block* n1 = find(u"нумерованный");
    CHECK(n1 && n1->list.kind == ListKind::Decimal);
    CHECK(find(u"Таб\tи перенос") != nullptr);
    int pb = 0, sb = 0, seps = 0;
    for (auto& b : r.doc.blocks) {
        pb += b.kind == BlockKind::PageBreak;
        seps += b.kind == BlockKind::Separator;
        if (b.kind == BlockKind::SectionBreak) { ++sb; CHECK(b.sect.landscape && b.sect.footer == u"Нижний колонтитул" && b.sect.pageNumbers == 2); }
    }
    CHECK(pb == 1 && sb == 1 && seps == 1);
    CHECK(r.doc.firstSection.header == u"Шапка" && r.doc.firstSection.pageNumbers == 1);
    CHECK(r.doc.floats.size() == 1 && r.doc.floats[0].w == 2000 && r.doc.floats[0].x == 5000);
    CHECK(r.sourceProps["title"] == "Договор" && r.doc.meta.empty());
}

TEST(doc97_import) {
    // made by LibreOffice from our own ODT export ("MS Word 97" filter)
    std::string dir = __FILE__;
    dir = dir.substr(0, dir.find_last_of("/\\") + 1);
    FILE* f = fopen((dir + "data/sample97.doc").c_str(), "rb");
    CHECK(f != nullptr);
    if (!f) return;
    Bytes data;
    int c;
    while ((c = fgetc(f)) != EOF) data.push_back((u8)c);
    fclose(f);
    CHECK(sniff(data, "doc") == Format::Doc);
    ImportResult r = importDoc(data);
    CHECK(r.ok);
    std::vector<const Block*> ps;
    for (auto& b : r.doc.blocks) if (b.isText()) ps.push_back(&b);
    auto find = [&](const char16_t* t) -> const Block* { for (auto* b : ps) if (b->text == t) return b; return nullptr; };
    const Block* title = find(u"Договор аренды");
    CHECK(title && title->style == StyleId::Title);
    const Block* h1 = find(u"1. Предмет");
    CHECK(h1 && h1->style == StyleId::H1 && h1->list.kind == ListKind::None);
    const Block* p = find(u"Жирный и курсив, ссылка.");
    CHECK(p && charAt(*p, 0).bold == 1 && charAt(*p, 10).italic == 1 && charAt(*p, 10).color == 0xC00000 && charAt(*p, 18).link == "https://example.org/a?b=1&c=2");
    const Block* b2 = find(u"B2");
    CHECK(b2 && b2->cell.in() && b2->cell.row == 1 && b2->cell.col == 1);
    const Block* n1 = find(u"нумерованный");
    CHECK(n1 && n1->list.kind == ListKind::Decimal);
    const Block* l1 = find(u"первый пункт");
    CHECK(l1 && l1->list.kind == ListKind::Bullet);
    int seps = 0, sects = 0;
    for (auto& b : r.doc.blocks) {
        seps += b.kind == BlockKind::Separator;
        if (b.kind == BlockKind::SectionBreak) { ++sects; CHECK(b.sect.landscape && b.sect.footer == u"Нижний колонтитул"); }
    }
    CHECK(seps == 1 && sects == 1);
    CHECK(r.doc.firstSection.header == u"Шапка" && r.doc.firstSection.pageNumbers == 1);
    CHECK(r.sourceProps["title"] == "Договор");
}

static Bytes minimalPdf(bool rotate) {
    std::vector<std::string> objs = {
        "<< /Type /Catalog /Pages 2 0 R /Metadata 5 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 600 800] >>",
        std::string("<< /Type /Page /Parent 2 0 R /Contents 4 0 R /Resources << /Font << >> >>") + (rotate ? " /Rotate 90" : "") + " >>",
        "<< /Length 18 >>\nstream\n0 0 m 100 100 l S\nendstream",
        "<< /Type /Metadata /Subtype /XML /Length 11 >>\nstream\nOLD-XMP-123\nendstream",
        "<< /Producer (Old Producer) /Author (Old Author) >>"};
    std::string f = "%PDF-1.4\n";
    std::vector<size_t> offs;
    for (size_t i = 0; i < objs.size(); ++i) { offs.push_back(f.size()); f += std::to_string(i + 1) + " 0 obj\n" + objs[i] + "\nendobj\n"; }
    size_t x = f.size();
    f += "xref\n0 " + std::to_string(objs.size() + 1) + "\n0000000000 65535 f \n";
    char b[32];
    for (size_t o : offs) { snprintf(b, sizeof(b), "%010zu 00000 n \n", o); f += b; }
    f += "trailer\n<< /Size 7 /Root 1 0 R /Info 6 0 R >>\nstartxref\n" + std::to_string(x) + "\n%%EOF\n";
    return Bytes(f.begin(), f.end());
}

TEST(pdf_mode_stamp_and_metadata) {
    sc::pdf::Document d;
    std::string err;
    CHECK(d.load(minimalPdf(false), err));
    CHECK(d.pages().size() == 1 && d.pages()[0].viewW() == 600 && d.pages()[0].viewH() == 800);
    CHECK(d.info().at("Author") == "Old Author" && d.info().count("xmp"));
    Media m;
    m.mime = "image/png";
    m.data = tinyPng();
    m.pxW = 4;
    m.pxH = 3;
    std::map<uint64_t, Media> media{{9, m}};
    Meta meta;
    meta.set("title", "Новый");
    Bytes full = d.save({{0, 400, 700, 120, 60, 9}}, meta, media, false);
    std::string s(full.begin(), full.end());
    CHECK(s.find("OLD-XMP-123") == std::string::npos && s.find("Old Author") == std::string::npos && s.find("Old Producer") == std::string::npos);
    CHECK(s.find("/ScFax1 Do") != std::string::npos && s.find("/SMask") != std::string::npos);
    // matrix: x 400, y from the bottom 800-700-60 = 40, size 120 x 60
    CHECK(s.find("120 0 0 60 400 40 cm") != std::string::npos);
    sc::pdf::Document back;
    CHECK(back.load(full, err) && back.pages().size() == 1 && back.info().at("Title") == "Новый" && back.updates() == 0);
    Bytes inc = d.save({{0, 400, 700, 120, 60, 9}}, meta, media, true);
    std::string si(inc.begin(), inc.end());
    CHECK(si.rfind("%PDF-1.4", 0) == 0 && si.find("Old Author") != std::string::npos && si.find("/Prev ") != std::string::npos);
    sc::pdf::Document back2;
    CHECK(back2.load(inc, err) && back2.updates() == 1 && back2.info().at("Title") == "Новый");
    // a page rotated for display: the picture still stands upright where it was put
    sc::pdf::Document r;
    CHECK(r.load(minimalPdf(true), err) && r.pages()[0].rotate == 90 && r.pages()[0].viewW() == 800);
    Bytes rf = r.save({{0, 10, 20, 100, 50, 9}}, Meta{}, media, false);
    std::string rs(rf.begin(), rf.end());
    // view (10,20)-(110,70) on a page turned 90 degrees: unit square maps to x = y0 + ..., see placement()
    CHECK(rs.find("0 100 -50 0 70 10 cm") != std::string::npos);
    CHECK(sc::pdf::isoDate("D:20240301093000+01'00'") == "2024-03-01T08:30:00Z");
    CHECK(sc::pdf::decodeText(std::string("\xFE\xFF\x04\x1F", 4)) == "П");
}

// ---- headers and footers: page fields and alignment (ADR-0027)

TEST(page_fields_expand_and_split) {
    CHECK(hasPageField(u"Страница {PAGE} из {PAGES}") && !hasPageField(u"Страница 3 из 12") && !hasPageField(u"{Имя}"));
    CHECK(expandPageFields(u"Страница {PAGE} из {PAGES}", 3, 12) == u"Страница 3 из 12");
    CHECK(expandPageFields(u"{PAGE}/{PAGES}\n- {PAGE} -", 7, 40) == u"7/40\n- 7 -");
    CHECK(expandPageFields(u"{Имя} {PAGE", 1, 2) == u"{Имя} {PAGE");
    auto p = splitPageFields(u"Стр. {PAGE} из {PAGES}.");
    CHECK(p.size() == 5 && p[0].text == u"Стр. " && p[1].field == 1 && p[2].text == u" из " && p[3].field == 2 && p[4].text == u".");
    CHECK(pageFieldKind(" PAGE ") == 1 && pageFieldKind("PAGE \\* MERGEFORMAT") == 1 && pageFieldKind(" NUMPAGES  \\* Arabic") == 2);
    CHECK(pageFieldKind("SECTIONPAGES") == 2 && pageFieldKind(" PAGEREF _Toc1 \\h ") == 0 && pageFieldKind("DATE") == 0 && pageFieldKind("") == 0);
}

TEST(header_footer_fold) {
    // a page number alone in a centred or right paragraph is the section's own number
    SectionProps a;
    applyHeaderFooter(a, false, {{u"Конфиденциально", Align::Left}, {u"{PAGE}", Align::Right}});
    CHECK(a.footer == u"Конфиденциально" && a.footerAlign == 0 && a.pageNumbers == 2);
    // inside a sentence it stays text, and the section gets no second number
    SectionProps b;
    applyHeaderFooter(b, false, {{u"  Страница {PAGE} из {PAGES} ", Align::Right}});
    CHECK(b.footer == u"Страница {PAGE} из {PAGES}" && b.footerAlign == 2 && b.pageNumbers == 0);
    // a left page number has no slot of its own: it stays text at the left
    SectionProps c;
    applyHeaderFooter(c, false, {{u"{PAGE}", Align::Left}});
    CHECK(c.footer == u"{PAGE}" && c.footerAlign == 0 && c.pageNumbers == 0);
    // header and footer both with a number: neither is lost
    SectionProps e;
    applyHeaderFooter(e, true, {{u"{PAGE}", Align::Right}});
    applyHeaderFooter(e, false, {{u"{PAGE}", Align::Center}});
    CHECK(e.pageNumbers == 3 && e.header.empty() && e.footer == u"{PAGE}" && e.footerAlign == 1);
}

TEST(docx_word_page_x_of_y) {
    // Shaped like Word: "Страница X из Y" in a right aligned footer made of complex fields with split instructions,
    // a left header with a simple field and a date field whose cached text must stay.
    const std::string W = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"";
    auto fld = [](const std::string& a, const std::string& b, const std::string& cached) {
        return "<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\">" + a + "</w:instrText></w:r><w:r><w:instrText>" + b +
               "</w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r><w:rPr><w:noProof/></w:rPr><w:t>" + cached +
               "</w:t></w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r>";
    };
    std::vector<ZipEntry> z;
    z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
    z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"});
    z.push_back({"word/_rels/document.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId6\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/header\" Target=\"header1.xml\"/>"
        "<Relationship Id=\"rId7\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer\" Target=\"footer1.xml\"/></Relationships>"});
    z.push_back({"word/header1.xml", "<w:hdr " + W + "><w:p><w:r><w:t xml:space=\"preserve\">Договор, лист </w:t></w:r>"
        "<w:fldSimple w:instr=\" PAGE   \\* MERGEFORMAT \"><w:r><w:t>5</w:t></w:r></w:fldSimple><w:r><w:t xml:space=\"preserve\"> от </w:t></w:r>" +
        fld(" DATE ", "\\@ \"dd.MM.yyyy\" ", "01.03.2024") + "</w:p></w:hdr>"});
    z.push_back({"word/footer1.xml", "<w:ftr " + W + "><w:p><w:pPr><w:jc w:val=\"right\"/></w:pPr><w:r><w:t xml:space=\"preserve\">Страница </w:t></w:r>" +
        fld(" PA", "GE ", "5") + "<w:r><w:t xml:space=\"preserve\"> из </w:t></w:r>" + fld(" NUMPAGES ", " \\* Arabic ", "17") + "</w:p></w:ftr>"});
    z.push_back({"word/document.xml", "<w:document " + W + "><w:body><w:p><w:r><w:t xml:space=\"preserve\">Текст, страница </w:t></w:r>" + fld(" PAGE ", "", "5") + "</w:p>"
        "<w:sectPr><w:headerReference w:type=\"default\" r:id=\"rId6\"/><w:footerReference w:type=\"default\" r:id=\"rId7\"/><w:pgSz w:w=\"11906\" w:h=\"16838\"/></w:sectPr>"
        "</w:body></w:document>"});
    ImportResult r = importDocx(zipWrite(z));
    CHECK(r.ok);
    const SectionProps& s = r.doc.firstSection;
    CHECK(s.footer == u"Страница {PAGE} из {PAGES}");
    CHECK(s.footerAlign == 2);
    CHECK(s.header == u"Договор, лист {PAGE} от 01.03.2024");
    CHECK(s.headerAlign == 0);
    CHECK(s.pageNumbers == 0);                                   // no second number next to the text
    // in the body a field keeps the text Word cached, as before
    CHECK(r.doc.blocks.size() == 1 && r.doc.blocks[0].text == u"Текст, страница 5");

    // and back: real fields in the file, the same text after reading it again
    Bytes out = exportDocx(r.doc, ExportStyle{});
    std::string ftr = zipText(out, "word/footer1.xml");
    CHECK(ftr.find("w:instr=\" PAGE \"") != std::string::npos && ftr.find("w:instr=\" NUMPAGES \"") != std::string::npos);
    CHECK(ftr.find("{PAGE}") == std::string::npos && ftr.find("<w:jc w:val=\"right\"/>") != std::string::npos);
    CHECK(zipText(out, "word/header1.xml").find("<w:jc w:val=\"left\"/>") != std::string::npos);
    ImportResult r2 = importDocx(out);
    CHECK(r2.ok && r2.doc.firstSection.footer == s.footer && r2.doc.firstSection.header == s.header);
    CHECK(r2.doc.firstSection.footerAlign == 2 && r2.doc.firstSection.headerAlign == 0 && r2.doc.firstSection.pageNumbers == 0);
}

TEST(header_footer_fields_all_formats) {
    Document d = sampleDoc();
    d.firstSection.header = u"ООО «Ромашка»\nлист {PAGE}";
    d.firstSection.headerAlign = 0;
    d.firstSection.footer = u"Страница {PAGE} из {PAGES}";
    d.firstSection.footerAlign = 2;
    d.firstSection.pageNumbers = 0;
    auto same = [&](const SectionProps& s) {
        return s.header == d.firstSection.header && s.footer == d.firstSection.footer && s.headerAlign == 0 && s.footerAlign == 2 && s.pageNumbers == 0;
    };
    {
        ImportResult r = importDocx(exportDocx(d, ExportStyle{}));
        CHECK(r.ok && same(r.doc.firstSection));
    }
    {
        Bytes z = exportOdt(d, ExportStyle{});
        std::string st = zipText(z, "styles.xml");
        CHECK(st.find("<text:page-number") != std::string::npos && st.find("<text:page-count") != std::string::npos && st.find("{PAGE") == std::string::npos);
        ImportResult r = importOdt(z);
        CHECK(r.ok && same(r.doc.firstSection));
    }
    {
        std::string rtf = exportRtf(d, ExportStyle{});
        CHECK(rtf.find("\\fldinst NUMPAGES") != std::string::npos && rtf.find("{PAGE") == std::string::npos);
        ImportResult r = importRtf(Bytes(rtf.begin(), rtf.end()));
        CHECK(r.ok && same(r.doc.firstSection));
    }
    {
        // our own format keeps the alignment; a file saved before it existed reads as centred
        Document back;
        CHECK(documentFromJson(documentToJson(d), back) && same(back.firstSection));
        Document old = sampleDoc();
        old.firstSection.header = u"Шапка";
        std::string js = documentToJson(old);
        CHECK(js.find("\"ha\"") == std::string::npos);
        Document o2;
        CHECK(documentFromJson(js, o2) && o2.firstSection.headerAlign == 1 && o2.firstSection.footerAlign == 1);
    }
    // the plain page number of a section still travels as before, next to an aligned text
    d.firstSection.footer = u"Конфиденциально";
    d.firstSection.footerAlign = 0;
    d.firstSection.pageNumbers = 2;
    for (int k = 0; k < 3; ++k) {
        std::string rtf = exportRtf(d, ExportStyle{});
        ImportResult r = k == 0 ? importDocx(exportDocx(d, ExportStyle{})) : k == 1 ? importOdt(exportOdt(d, ExportStyle{})) : importRtf(Bytes(rtf.begin(), rtf.end()));
        CHECK(r.ok && r.doc.firstSection.footer == u"Конфиденциально" && r.doc.firstSection.footerAlign == 0 && r.doc.firstSection.pageNumbers == 2);
    }
}

// ---- paragraph settings of the Paragraph window travel through every format (ADR-0027)

TEST(paragraph_settings_all_formats) {
    Document d;
    auto para = [&](const char16_t* t) {
        Block b;
        b.id = d.newId();
        b.text = t;
        b.runs.push_back({(int32_t)b.text.size(), CharFmt{}});
        d.blocks.push_back(b);
        return d.blocks.size() - 1;
    };
    para(u"Первый абзац без настроек.");
    size_t k = para(u"Абзац с настройками: интервал 1,3, отступы, красная строка и правила страниц.");
    ParaFmt& pf = d.blocks[k].pf;
    pf.align = Align::Justify;
    pf.lineSpacing = 130;
    pf.spaceBefore = 240;
    pf.spaceAfter = 0;
    pf.indentL = 567;
    pf.indentR = 283;
    pf.firstLine = 709;
    pf.keepNext = 1;
    pf.keepLines = 1;
    para(u"Последний абзац.");
    auto check = [&](const ImportResult& r, const char* what, int tol) {
        CHECK(r.ok);
        const Block* p = nullptr;
        for (auto& b : r.doc.blocks) if (b.isText() && b.text.find(u"Абзац с настройками") == 0) p = &b;
        if (!p) { printf("   %s: the paragraph is lost\n", what); CHECK(false); return; }
        ResolvedPara rp = resolvePara(classicProfile(), *p);
        bool ok = rp.align == Align::Justify && rp.lineSpacing == 130 && std::abs(rp.spaceBefore - 240) <= tol && std::abs(rp.spaceAfter) <= tol &&
                  std::abs(rp.indentL - 567) <= tol && std::abs(rp.indentR - 283) <= tol && std::abs(rp.firstLine - 709) <= tol && rp.keepNext && rp.keepLines;
        if (!ok)
            printf("   %s: align %d line %d before %d after %d left %d right %d first %d keepNext %d keepLines %d\n", what, (int)rp.align, rp.lineSpacing,
                   rp.spaceBefore, rp.spaceAfter, rp.indentL, rp.indentR, rp.firstLine, (int)rp.keepNext, (int)rp.keepLines);
        CHECK(ok);
    };
    check(importDocx(exportDocx(d, ExportStyle{})), "docx", 0);
    check(importOdt(exportOdt(d, ExportStyle{})), "odt", 3);       // ODF lengths are centimetres with three decimals
    std::string rtf = exportRtf(d, ExportStyle{});
    check(importRtf(Bytes(rtf.begin(), rtf.end())), "rtf", 0);
    {
        ImportResult r;
        r.ok = documentFromJson(documentToJson(d), r.doc);
        check(r, "scroll", 0);
    }
}

// ADR-0028: a line above or below a paragraph and the lines of table cells survive every format that has them.
TEST(borders_all_formats) {
    Document d;
    Block h = d.makeParagraph(u"Счёт № 118");
    h.pf.ruleBottom = {18, 0};
    h.pf.ruleColor = 0x1F4E79;
    d.blocks.push_back(h);
    Block t = d.makeParagraph(u"Итого");
    t.pf.ruleTop = {4, 1};
    d.blocks.push_back(t);
    // the first row has no lines but a bold red one below; the second keeps thin lines and a dashed right side
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c) {
            Block b = d.makeParagraph(textOf("r" + std::to_string(r) + "c" + std::to_string(c)));
            b.cell = {3, (uint16_t)r, (uint16_t)c, 1, 0, 3000, -1, false};
            if (r == 0) { b.cell.bT = b.cell.bL = b.cell.bR = {}; b.cell.bB = {18, 0, 0xC00000}; }
            else if (c == 1) b.cell.bR = {8, 2, 0x0F6FC6};   // every side has its own colour
            d.blocks.push_back(b);
        }
    d.blocks.push_back(d.makeParagraph(u"после"));
    for (auto& b : d.blocks) normalizeRuns(b);
    auto check = [&](const ImportResult& r, const char* what) {
        CHECK(r.ok);
        const Block* head = nullptr;
        const Block* total = nullptr;
        const Block* c00 = nullptr;
        const Block* c11 = nullptr;
        const Block* c10 = nullptr;
        for (auto& b : r.doc.blocks) {
            if (b.text == u"Счёт № 118") head = &b;
            if (b.text == u"Итого") total = &b;
            if (b.text == u"r0c0") c00 = &b;
            if (b.text == u"r1c1") c11 = &b;
            if (b.text == u"r1c0") c10 = &b;
        }
        if (!head || !total || !c00 || !c11 || !c10) { printf("  missing blocks in %s\n", what); CHECK(false); return; }
        bool ok = head->pf.ruleBottom == BorderLine{18, 0} && !head->pf.ruleTop.on() && head->pf.ruleColor == 0x1F4E79 &&
                  total->pf.ruleTop == BorderLine{4, 1} && !total->pf.ruleBottom.on() && c00->cell.in() && !c00->cell.bT.on() &&
                  !c00->cell.bL.on() && !c00->cell.bR.on() && c00->cell.bB == BorderLine{18, 0, 0xC00000} && c00->cell.bColor < 0 &&
                  c11->cell.bR == BorderLine{8, 2, 0x0F6FC6} && c11->cell.bT == kThinLine && c11->cell.bL == kThinLine && c10->cell.plainBorders();
        if (!ok)
            printf("  borders differ in %s: head %d/%d c%llx total %d/%d c00 %d %d %d %d c%llx c11 r%d/%d t%d\n", what, head->pf.ruleBottom.w,
                   head->pf.ruleBottom.kind, (long long)head->pf.ruleColor, total->pf.ruleTop.w, total->pf.ruleTop.kind, c00->cell.bT.w, c00->cell.bL.w,
                   c00->cell.bB.w, c00->cell.bR.w, (long long)c00->cell.bB.color, c11->cell.bR.w, c11->cell.bR.kind, c11->cell.bT.w);
        CHECK(ok);
    };
    Bytes docx = exportDocx(d, ExportStyle{});
    std::string xml = zipText(docx, "word/document.xml");
    CHECK(xml.find("<w:pBdr><w:bottom w:val=\"single\" w:sz=\"18\"") != std::string::npos);
    CHECK(xml.find("<w:tcBorders><w:top w:val=\"nil\"/>") != std::string::npos);
    check(importDocx(docx), "docx");
    check(importRtf(bytesOf(exportRtf(d, ExportStyle{}))), "rtf");
    check(importOdt(exportOdt(d, ExportStyle{})), "odt");
    check(importHtml(exportHtml(d, ExportStyle{})), "html");
    {
        ImportResult r;
        r.ok = documentFromJson(documentToJson(d), r.doc);
        check(r, "scroll");
    }
}

// A Word table has the lines its style, its own borders and its cells name, and no others (ADR-0028).
TEST(docx_table_borders_from_style) {
    const std::string W = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"";
    auto build = [&](const std::string& tblPr, const std::string& tcPr) {
        std::vector<ZipEntry> z;
        z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
        z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"});
        z.push_back({"word/_rels/document.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>"});
        z.push_back({"word/styles.xml", "<w:styles " + W + "><w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/></w:style>"
            "<w:style w:type=\"table\" w:styleId=\"TableGrid\"><w:name w:val=\"Table Grid\"/><w:basedOn w:val=\"TableNormal\"/><w:tblPr><w:tblBorders>"
            "<w:top w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/><w:left w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/><w:bottom w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/>"
            "<w:right w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/><w:insideH w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/><w:insideV w:val=\"single\" w:sz=\"4\" w:color=\"auto\"/>"
            "</w:tblBorders></w:tblPr></w:style></w:styles>"});
        std::string cell = "<w:tc><w:tcPr>" + tcPr + "</w:tcPr><w:p><w:r><w:t>x</w:t></w:r></w:p></w:tc>";
        std::string plain = "<w:tc><w:p><w:r><w:t>y</w:t></w:r></w:p></w:tc>";
        z.push_back({"word/document.xml", "<w:document " + W + "><w:body><w:tbl><w:tblPr>" + tblPr + "</w:tblPr><w:tr>" + cell + plain + "</w:tr><w:tr>" + plain + plain +
            "</w:tr></w:tbl><w:p/></w:body></w:document>"});
        return importDocx(zipWrite(z));
    };
    // no style and no borders: a layout table without lines
    ImportResult none = build("", "");
    CHECK(none.ok && none.doc.blocks[0].cell.in());
    for (auto& b : none.doc.blocks)
        if (b.cell.in()) CHECK(!b.cell.bT.on() && !b.cell.bL.on() && !b.cell.bB.on() && !b.cell.bR.on());
    // the grid style gives every cell thin lines
    ImportResult grid = build("<w:tblStyle w:val=\"TableGrid\"/>", "");
    for (auto& b : grid.doc.blocks)
        if (b.cell.in()) CHECK(b.cell.plainBorders());
    // the table's own borders: a bold frame outside, nothing inside; one cell overrides its bottom line
    ImportResult own = build("<w:tblBorders><w:top w:val=\"single\" w:sz=\"12\"/><w:left w:val=\"single\" w:sz=\"12\"/><w:bottom w:val=\"single\" w:sz=\"12\"/>"
                             "<w:right w:val=\"single\" w:sz=\"12\"/></w:tblBorders>",
                             "<w:tcBorders><w:bottom w:val=\"double\" w:sz=\"6\" w:color=\"FF0000\"/></w:tcBorders>");
    const CellRef& a = own.doc.blocks[0].cell;    // top left
    const CellRef& b2 = own.doc.blocks[3].cell;   // bottom right
    CHECK(a.bT == BorderLine{12, 0} && a.bL == BorderLine{12, 0} && !a.bR.on() && a.bB == BorderLine{6, 1, 0xFF0000} && a.bColor < 0);
    CHECK(b2.bB == BorderLine{12, 0} && b2.bR == BorderLine{12, 0} && !b2.bT.on() && !b2.bL.on());
    // an empty paragraph with a bottom border is still a separator, one with text keeps its line
    {
        std::vector<ZipEntry> z;
        z.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
        z.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"});
        z.push_back({"word/document.xml", "<w:document " + W + "><w:body><w:p><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"18\" w:space=\"1\" w:color=\"auto\"/></w:pBdr></w:pPr>"
            "<w:r><w:t>INVOICE</w:t></w:r></w:p><w:p><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\"/></w:pBdr></w:pPr></w:p><w:p><w:r><w:t>z</w:t></w:r></w:p></w:body></w:document>"});
        ImportResult r = importDocx(zipWrite(z));
        CHECK(r.ok && r.doc.blocks.size() == 3);
        CHECK(r.doc.blocks[0].pf.ruleBottom == BorderLine{18, 0} && r.doc.blocks[0].pf.ruleColor < 0);
        CHECK(r.doc.blocks[1].kind == BlockKind::Separator && !r.doc.blocks[2].pf.ruleBottom.on());
    }
}

// Cells pasted from Excel and Word bring their borders: inline styles and the class rules of a <style> block.
TEST(hyphenation_setting_roundtrip) {
    Document d;
    d.blocks.push_back(d.makeParagraph(u"Автоматические переносы"));
    d.autoHyphen = true;
    ExportStyle st;
    ImportResult x = importDocx(exportDocx(d, st));
    CHECK(x.ok && x.doc.autoHyphen);
    ImportResult o = importOdt(exportOdt(d, st));
    CHECK(o.ok && o.doc.autoHyphen);
    std::string rtf = exportRtf(d, st, false);
    ImportResult r = importRtf(Bytes(rtf.begin(), rtf.end()));
    CHECK(r.ok && r.doc.autoHyphen);
    Document back;
    CHECK(documentFromJson(documentToJson(d, false), back) && back.autoHyphen);
    d.autoHyphen = false;
    CHECK(!importDocx(exportDocx(d, st)).doc.autoHyphen && !importOdt(exportOdt(d, st)).doc.autoHyphen);
    std::string rtf0 = exportRtf(d, st, false);
    CHECK(!importRtf(Bytes(rtf0.begin(), rtf0.end())).doc.autoHyphen);
}

TEST(html_cell_borders) {
    ImportResult r = importHtml(
        "<html><head><style><!--td {border:none; padding:0}\n.xl65 {border:.5pt solid windowtext; background:#D9E2F3}\n"
        ".xl66 {border-top:1.5pt solid #C00000; border-bottom:2.25pt double windowtext}\n--></style></head><body>"
        "<table><tr><td class=xl65>a</td><td>b</td></tr><tr><td class=\"xl66\">c</td>"
        "<td style='border:solid windowtext 1.0pt;border-left:none'>d</td></tr></table>"
        "<p style=\"border-bottom:2.25pt solid #000\">Заголовок</p>"
        "<div style='border:none;border-bottom:solid windowtext 1.5pt;padding:0cm 0cm 1.0pt 0cm'><p style='border:none'>Word</p></div></body></html>");
    const auto& b = r.doc.blocks;
    CHECK(r.ok && b.size() >= 6 && b[0].cell.in());
    CHECK(b[0].cell.plainBorders() && b[0].cell.shade == 0xD9E2F3);                                   // .5pt solid on every side
    CHECK(!b[1].cell.bT.on() && !b[1].cell.bL.on() && !b[1].cell.bB.on() && !b[1].cell.bR.on());      // td {border:none}
    CHECK(b[2].cell.bT == BorderLine{12, 0, 0xC00000} && b[2].cell.bB == BorderLine{6, 1} && !b[2].cell.bL.on());
    CHECK(b[3].cell.bT == BorderLine{8, 0} && !b[3].cell.bL.on() && b[3].cell.bR == BorderLine{8, 0});
    CHECK(b[4].text == u"Заголовок" && b[4].pf.ruleBottom == BorderLine{18, 0});
    CHECK(b[5].text == u"Word" && b[5].pf.ruleBottom == BorderLine{12, 0} && !b[5].pf.ruleTop.on());
    // a table that names no borders keeps thin lines; border="0" means none
    ImportResult plain = importHtml("<table><tr><td>a</td></tr></table>");
    CHECK(plain.doc.blocks[0].cell.plainBorders());
    // the background of a cell is the cell's, not a highlight of its text; a span inside keeps its own
    ImportResult bg = importHtml("<table><tr><td style='background:#BBDEFB'>a<span style='background:#FFE082'>b</span></td></tr></table>");
    CHECK(bg.doc.blocks[0].cell.shade == 0xBBDEFB && bg.doc.blocks[0].runs.size() == 2);
    CHECK(bg.doc.blocks[0].runs[0].fmt.highlight < 0 && bg.doc.blocks[0].runs[1].fmt.highlight == 0xFFE082);
    ImportResult zero = importHtml("<table border=0><tr><td>a</td></tr></table>");
    CHECK(!zero.doc.blocks[0].cell.bT.on() && !zero.doc.blocks[0].cell.bR.on());
}
