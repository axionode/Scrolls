// Spreadsheets (ADR-0026): input, formats, formulas, structure edits, XLSX and CSV round trips.
#include <cmath>
#include <string>

#include "formats/formats.h"
#include "formats/sheet.h"
#include "runner.h"

using namespace sc;
using namespace sc::sheet;

namespace {

void set(Workbook& wb, const char* addr, const std::string& in, int sheet = 0) {
    int r, c;
    parseCellName(addr, r, c);
    Cell& cell = wb.sheets[(size_t)sheet].ref(r, c);
    int f = parseInput(in, cell, false);
    if (f > 0) { Style s; s.numFmt = f; cell.style = wb.styleId(s); }
}
std::string show(const Workbook& wb, const char* addr, int sheet = 0) {
    int r, c;
    parseCellName(addr, r, c);
    const Cell* cell = wb.sheets[(size_t)sheet].at(r, c);
    return cell ? display(wb, *cell) : "";
}
double val(const Workbook& wb, const char* addr, int sheet = 0) {
    int r, c;
    parseCellName(addr, r, c);
    const Cell* cell = wb.sheets[(size_t)sheet].at(r, c);
    return cell ? cell->num : -999;
}
std::string zipText(const Bytes& z, const std::string& n) {
    std::string s;
    fmt::zipRead(z, n, s);
    return s;
}
Workbook book() {
    Workbook wb;
    wb.sheets.push_back(Sheet{});
    return wb;
}

}  // namespace

TEST(sheet_addresses) {
    CHECK(colName(0) == "A");
    CHECK(colName(25) == "Z");
    CHECK(colName(26) == "AA");
    CHECK(colName(16383) == "XFD");
    int r, c;
    CHECK(parseCellName("B3", r, c) && r == 2 && c == 1);
    CHECK(parseCellName("$AA$10", r, c) && r == 9 && c == 26);
    CHECK(!parseCellName("A0", r, c));
    CHECK(!parseCellName("XFE1", r, c));
}

TEST(sheet_input_values) {
    Cell c;
    CHECK(parseInput("12.5", c, false) == -1 && c.type == VType::Num && c.num == 12.5);
    CHECK(parseInput("1,5", c, true) == -1 && c.num == 1.5);
    CHECK(parseInput("1 234,5", c, true) == -1 && c.num == 1234.5);
    CHECK(parseInput("1,234,567.5", c, false) == -1 && c.num == 1234567.5);
    CHECK(parseInput("007", c, false) == -1 && c.type == VType::Str && c.str == "007");
    CHECK(parseInput("15%", c, false) == 10 && std::fabs(c.num - 0.15) < 1e-12);
    CHECK(parseInput("13.12.2026", c, false) == 14 && c.type == VType::Num);
    int y, m, d, hh, mm, ss;
    serialToDate(c.num, y, m, d, hh, mm, ss);
    CHECK(y == 2026 && m == 12 && d == 13);
    CHECK(parseInput("'=not a formula", c, false) == -1 && c.type == VType::Str && c.str == "=not a formula");
    CHECK(parseInput("=sum(a1;a2)", c, false) == -1 && c.formula == "SUM(A1,A2)");
    CHECK(parseInput("=A1*1,5", c, false) == -1 && c.formula == "A1*1,5");   // ',' separator stays without ';'
    CHECK(parseInput("=ROUND(A1*1,5;0)", c, false) == -1 && c.formula == "ROUND(A1*1.5,0)");
    CHECK(parseInput("TRUE", c, false) == -1 && c.type == VType::Bool && c.num == 1);
    CHECK(parseInput("Привет", c, false) == -1 && c.type == VType::Str);
    // the famous dates
    CHECK(dateSerial(1900, 1, 1) == 1);
    CHECK(dateSerial(1900, 3, 1) == 61);
    CHECK(dateSerial(2026, 12, 13) == 46369);
}

TEST(sheet_number_formats) {
    Workbook wb = book();
    Cell c;
    c.type = VType::Num;
    c.num = 1234567.891;
    CHECK(display(wb, c) == "1234567.891");
    Style s;
    s.numFmt = 4;
    c.style = wb.styleId(s);
    CHECK(display(wb, c) == "1,234,567.89");
    CHECK(display(wb, c, ',') == "1 234 567,89");
    s = {};
    s.numFmt = 10;
    c.style = wb.styleId(s);
    c.num = 0.1234;
    CHECK(display(wb, c) == "12.34%");
    s = {};
    s.numFmt = 14;
    c.style = wb.styleId(s);
    c.num = 46369;
    CHECK(display(wb, c) == "13.12.2026");
    s = {};
    s.numFmt = 170;
    s.fmtCode = "#,##0.00\\ \"\xE2\x82\xBD\"";
    c.style = wb.styleId(s);
    c.num = -1500;
    CHECK(display(wb, c) == "-1,500.00 \xE2\x82\xBD");
    s.fmtCode = "yyyy-mm-dd hh:mm";
    c.style = wb.styleId(s);
    c.num = 46369.5;
    CHECK(display(wb, c) == "2026-12-13 12:00");
    CHECK(numberText(0.1 + 0.2) == "0.3");
    CHECK(numberText(1.0 / 3) == "0.333333333");
    CHECK(numberText(1e15) == "1E+15");
}

TEST(sheet_formulas_basic) {
    Workbook wb = book();
    set(wb, "A1", "10");
    set(wb, "A2", "20");
    set(wb, "A3", "text");
    set(wb, "A4", "=SUM(A1:A3)");
    set(wb, "A5", "=AVERAGE(A1:A2)");
    set(wb, "A6", "=A1/0");
    set(wb, "A7", "=IF(A1>5;\"big\";\"small\")");
    set(wb, "A8", "=ROUND(2.675;2)");
    set(wb, "A9", "=A1&\" шт\"");
    set(wb, "A10", "=COUNT(A1:A3)+COUNTA(A1:A3)");
    set(wb, "B1", "=MAX(A1:A2)-MIN(A1:A2)");
    set(wb, "B2", "=SUMIF(A1:A3;\">15\")");
    set(wb, "B3", "=VLOOKUP(20;A1:B3;2;FALSE)");
    set(wb, "B4", "=IFERROR(A6;-1)");
    set(wb, "B5", "=2^10+5%");
    set(wb, "B6", "=LEN(\"Привет\")&LEFT(\"Прага\";2)");
    set(wb, "B7", "=UNKNOWNFN(1)");
    set(wb, "B8", "=A1+");
    wb.recalc();
    CHECK(val(wb, "A4") == 30);
    CHECK(val(wb, "A5") == 15);
    CHECK(show(wb, "A6") == "#DIV/0!");
    CHECK(show(wb, "A7") == "big");
    CHECK(val(wb, "A8") == 2.68);
    CHECK(show(wb, "A9") == "10 шт");
    CHECK(val(wb, "A10") == 5);
    CHECK(val(wb, "B1") == 10);
    CHECK(val(wb, "B2") == 20);
    CHECK(val(wb, "B3") == 20);   // the row of 20 is row 2; column 2 there is B2 = SUMIF = 20
    CHECK(val(wb, "B4") == -1);
    CHECK(std::fabs(val(wb, "B5") - 1024.05) < 1e-9);
    CHECK(show(wb, "B6") == "6Пр");
    CHECK(show(wb, "B7") == "#NAME?");
    CHECK(show(wb, "B8") == "#NAME?");
}

TEST(sheet_formulas_cycles_chains_sheets) {
    Workbook wb = book();
    Sheet s2;
    s2.name = "Цены 2026";
    wb.sheets.push_back(s2);
    set(wb, "A1", "=B1");
    set(wb, "B1", "=A1");
    // a long chain, deeper than the evaluator's recursion limit
    set(wb, "C1", "1");
    for (int r = 2; r <= 3000; ++r) set(wb, ("C" + std::to_string(r)).c_str(), "=C" + std::to_string(r - 1) + "+1");
    set(wb, "A1", "5", 1);
    set(wb, "D1", "='Цены 2026'!A1*2");
    wb.recalc();
    CHECK(show(wb, "A1") == "#REF!");
    CHECK(val(wb, "C3000") == 3000);
    CHECK(val(wb, "D1") == 10);
    renameSheet(wb, 1, "Prices");
    int r, c;
    parseCellName("D1", r, c);
    CHECK(wb.sheets[0].at(r, c)->formula == "Prices!A1*2");
}

TEST(sheet_structure_edits) {
    Workbook wb = book();
    set(wb, "A1", "1");
    set(wb, "A2", "2");
    set(wb, "A3", "3");
    set(wb, "B1", "=SUM(A1:A3)");
    set(wb, "B2", "=$A$3*2");
    wb.sheets[0].merges.push_back({0, 2, 1, 3});
    wb.sheets[0].rowH[2] = 30;
    wb.recalc();
    insertRows(wb, 0, 1, 2);   // two rows before row 2
    int r, c;
    parseCellName("B1", r, c);
    CHECK(wb.sheets[0].at(r, c)->formula == "SUM(A1:A5)");
    CHECK(val(wb, "A5") == 3);
    CHECK(val(wb, "B1") == 6);
    CHECK(wb.sheets[0].rowH.count(4) == 1);
    CHECK(wb.sheets[0].merges[0].r1 == 3);
    parseCellName("B4", r, c);
    CHECK(wb.sheets[0].at(r, c)->formula == "$A$5*2");
    deleteRows(wb, 0, 4, 1);   // the row with 3
    CHECK(wb.sheets[0].at(r, c)->formula == "#REF!*2");
    CHECK(show(wb, "B4") == "#REF!");
    parseCellName("B1", r, c);
    CHECK(wb.sheets[0].at(r, c)->formula == "SUM(A1:A4)");
    insertCols(wb, 0, 0, 1);
    parseCellName("C1", r, c);
    CHECK(wb.sheets[0].at(r, c)->formula == "SUM(B1:B4)");
    deleteCols(wb, 0, 0, 1);
    CHECK(shiftFormula("A1+$B$2+C$3+SUM(D4:E5)", 1, 1) == "B2+$B$2+D$3+SUM(E5:F6)");
    CHECK(shiftFormula("A1", -1, 0) == "#REF!");
    CHECK(shiftFormula("\"A1\"&A1", 1, 0) == "\"A1\"&A2");
}

TEST(sheet_xlsx_roundtrip) {
    Workbook wb = book();
    wb.sheets[0].name = "Отчёт";
    set(wb, "A1", "Товар");
    set(wb, "B1", "Цена");
    set(wb, "A2", "Арматура B500B");
    set(wb, "B2", "610");
    set(wb, "B3", "=B2*1.21");
    set(wb, "C2", "13.12.2026");
    Style bold;
    bold.bold = true;
    bold.fill = 0xFFEE88;
    bold.align = 2;
    wb.sheets[0].ref(0, 0).style = wb.styleId(bold);
    wb.sheets[0].colW[0] = 24;
    wb.sheets[0].rowH[0] = 22;
    wb.sheets[0].merges.push_back({5, 0, 5, 2});
    wb.sheets[0].freezeRows = 1;
    Sheet s2;
    s2.name = "Data & more";
    wb.sheets.push_back(s2);
    set(wb, "A1", "='Отчёт'!B3", 1);
    wb.recalc();
    Bytes x = writeXlsx(wb);
    CHECK(fmt::sniff(x, "xlsx") != fmt::Format::Unknown);
    Workbook back;
    LoadResult lr = readXlsx(x, back);
    CHECK(lr.ok);
    CHECK(back.sheets.size() == 2);
    CHECK(back.sheets[0].name == "Отчёт");
    CHECK(back.sheets[1].name == "Data & more");
    CHECK(show(back, "A2") == "Арматура B500B");
    CHECK(std::fabs(val(back, "B3") - 738.1) < 1e-9);
    CHECK(show(back, "C2") == "13.12.2026");
    CHECK(std::fabs(val(back, "A1", 1) - 738.1) < 1e-9);
    const Cell* a1 = back.sheets[0].at(0, 0);
    CHECK(a1 && back.styles[a1->style].bold && back.styles[a1->style].fill == 0xFFEE88 && back.styles[a1->style].align == 2);
    CHECK(std::fabs(back.sheets[0].colWidth(0) - 24) < 0.01);
    CHECK(std::fabs(back.sheets[0].rowHeight(0) - 22) < 0.01);
    CHECK(back.sheets[0].merges.size() == 1 && back.sheets[0].merges[0].c1 == 2);
    CHECK(back.sheets[0].freezeRows == 1);
    CHECK(back.lost.empty());
    Workbook bad;
    CHECK(!readXlsx(Bytes{1, 2, 3}, bad).ok);
}

TEST(sheet_csv) {
    std::string src = "Name;Price;Date\r\n\"Smith; John\";1,5;13.12.2026\r\nИванов;007;\"line\nbreak\"\r\n";
    Workbook wb;
    CHECK(readCsv(Bytes(src.begin(), src.end()), wb, "csv").ok);
    CHECK(wb.csvDelimiter == ';');
    CHECK(show(wb, "A2") == "Smith; John");
    CHECK(val(wb, "B2") == 1.5);
    CHECK(show(wb, "B3") == "007");
    CHECK(show(wb, "C3") == "line\nbreak");
    CHECK(show(wb, "C2") == "13.12.2026");
    Bytes out = writeCsv(wb, 0);
    std::string o(out.begin(), out.end());
    CHECK(o.find("\"Smith; John\";1,5;13.12.2026") != std::string::npos);
    CHECK(o.find("\"line\nbreak\"") != std::string::npos);
    std::string tsv = "a\tb\n1\t2\n";
    Workbook t;
    CHECK(readCsv(Bytes(tsv.begin(), tsv.end()), t, "txt").ok && t.csvDelimiter == '\t' && val(t, "B2") == 2);
}

// ADR-0028: cell borders, theme colours and fitted row heights of a workbook.
TEST(sheet_borders_roundtrip) {
    Workbook wb = book();
    set(wb, "B2", "Итого");
    Style st;
    st.bT = {4, -1};            // double
    st.bB = {3, 0xC00000};      // thick, red
    st.bL = {1, -1};            // thin
    st.bR = {6, -1};            // dashed
    wb.sheets[0].ref(1, 1).style = wb.styleId(st);
    Style only;
    only.bB = {2, -1};          // an empty cell that only carries a line
    wb.sheets[0].ref(3, 0).style = wb.styleId(only);
    wb.sheets[0].rowH[5] = 26.25f;
    wb.sheets[0].autoRows.insert(5);
    wb.sheets[0].rowH[6] = 30;
    Bytes x = writeXlsx(wb);
    std::string styles = zipText(x, "xl/styles.xml");
    CHECK(styles.find("<top style=\"double\">") != std::string::npos && styles.find("<bottom style=\"thick\"><color rgb=\"FFC00000\"/>") != std::string::npos);
    std::string sheet1 = zipText(x, "xl/worksheets/sheet1.xml");
    CHECK(sheet1.find("<row r=\"6\" ht=\"26.25\">") != std::string::npos && sheet1.find("<row r=\"7\" ht=\"30\" customHeight=\"1\">") != std::string::npos);
    Workbook back;
    CHECK(readXlsx(x, back).ok);
    const Cell* c = back.sheets[0].at(1, 1);
    CHECK(c != nullptr);
    if (c) {
        const Style& s = back.styles[c->style];
        CHECK(s.bT == (Side{4, -1}) && s.bB == (Side{3, 0xC00000}) && s.bL == (Side{1, -1}) && s.bR == (Side{6, -1}));
    }
    const Cell* e = back.sheets[0].at(3, 0);
    CHECK(e && back.styles[e->style].bB.kind == 2 && !back.styles[e->style].bT.on());
    CHECK(back.sheets[0].autoRows.count(5) == 1 && std::fabs(back.sheets[0].rowHeight(5) - 26.25f) < 0.01f);
    CHECK(back.sheets[0].autoRows.count(6) == 0 && std::fabs(back.sheets[0].rowHeight(6) - 30) < 0.01f);
    CHECK(borderKind("mediumDashed") == 8 && borderPx(2) == 2 && borderPx(3) == 3 && borderPattern(4) == 1 && borderPattern(7) == 3);
    // inserting a row above moves the fitted height with its row
    insertRows(back, 0, 2, 1);
    CHECK(back.sheets[0].autoRows.count(6) == 1 && back.sheets[0].autoRows.count(5) == 0);
}

TEST(sheet_theme_colours_and_fitted_rows) {
    // a workbook as a library writes it: theme fills and borders, large type, no row heights
    auto z = [](const std::string& sheetRows) {
        std::vector<fmt::ZipEntry> e;
        e.push_back({"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"});
        e.push_back({"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"});
        e.push_back({"xl/workbook.xml", "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"S\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"});
        e.push_back({"xl/_rels/workbook.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
            "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>"});
        e.push_back({"xl/theme/theme1.xml", "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:themeElements><a:clrScheme name=\"x\">"
            "<a:dk1><a:sysClr val=\"windowText\" lastClr=\"000000\"/></a:dk1><a:lt1><a:sysClr val=\"window\" lastClr=\"FFFFFF\"/></a:lt1><a:dk2><a:srgbClr val=\"112233\"/></a:dk2>"
            "<a:lt2><a:srgbClr val=\"EEECE1\"/></a:lt2><a:accent1><a:srgbClr val=\"804020\"/></a:accent1></a:clrScheme></a:themeElements></a:theme>"});
        e.push_back({"xl/styles.xml", "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
            "<font><sz val=\"20\"/><name val=\"Calibri\"/></font></fonts><fills count=\"3\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>"
            "<fill><patternFill patternType=\"solid\"><fgColor theme=\"4\"/></patternFill></fill></fills>"
            "<borders count=\"2\"><border><left/><right/><top/><bottom/></border><border><left style=\"thin\"><color theme=\"3\"/></left><right/><top/><bottom style=\"medium\"><color indexed=\"64\"/></bottom></border></borders>"
            "<cellXfs count=\"3\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/><xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"1\"/>"
            "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"2\" borderId=\"0\"/></cellXfs></styleSheet>"});
        e.push_back({"xl/worksheets/sheet1.xml", "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>" + sheetRows + "</sheetData></worksheet>"});
        return fmt::zipWrite(e);
    };
    Workbook wb;
    CHECK(readXlsx(z("<row r=\"1\"><c r=\"A1\" s=\"1\" t=\"inlineStr\"><is><t>INVOICE</t></is></c></row><row r=\"2\"><c r=\"A2\" s=\"2\"><v>5</v></c></row>"
                     "<row r=\"3\" ht=\"40\"><c r=\"A3\" s=\"1\"><v>1</v></c></row>"), wb).ok);
    const Style& s = wb.styles[wb.sheets[0].at(0, 0)->style];
    CHECK(s.fill == 0x804020);                       // accent1 of this file's theme
    CHECK(s.bL == (Side{1, 0x112233}) && s.bB == (Side{2, -1}) && !s.bT.on());
    // 20 pt type with no height in the file: the row grows as Excel would grow it, and stays automatic
    CHECK(std::fabs(wb.sheets[0].rowHeight(0) - 26.25f) < 0.01f && wb.sheets[0].autoRows.count(0) == 1);
    CHECK(std::fabs(wb.sheets[0].rowHeight(1) - 15) < 0.01f);
    CHECK(std::fabs(wb.sheets[0].rowHeight(2) - 40) < 0.01f && wb.sheets[0].autoRows.count(2) == 1);
}
