#pragma once
// Spreadsheets (ADR-0026): a small workbook model, XLSX and CSV reading and writing, and simple formulas.
// Portable: no Windows headers. Everything a file holds that this model does not keep (charts, macros, pivot
// tables, pictures, conditional formats) is reported, so the app can warn before such a file is overwritten.
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/base.h"

namespace sc::sheet {

constexpr int kMaxRows = 1048576, kMaxCols = 16384;

// One side of a cell border (ADR-0028). kind is an index into borderNames(): 0 none, 1 thin, 2 medium, 3 thick,
// 4 double, 5 hair, 6 dashed, 7 dotted, 8 mediumDashed and the dash-dot kinds after it.
struct Side {
    uint8_t kind = 0;
    int64_t color = -1;          // 0xRRGGBB or -1 (automatic: black)
    bool on() const { return kind != 0; }
    bool operator==(const Side&) const = default;
};
constexpr int kBorderKinds = 14;
const char* borderName(int kind);                 // the XLSX name of a kind, "" for 0
int borderKind(const char* name);                 // 0 for an unknown name
int borderPx(int kind);                           // 1, 2 or 3 screen pixels at zoom 1
int borderPattern(int kind);                      // 0 solid, 1 double, 2 dashed, 3 dotted

struct Style {
    bool bold = false, italic = false, underline = false, strike = false, wrap = false;
    int8_t align = 0;            // 0 general, 1 left, 2 center, 3 right
    int8_t valign = 0;           // 0 bottom, 1 center, 2 top
    int64_t fill = -1;           // 0xRRGGBB or -1
    int64_t color = -1;          // text colour or -1
    float size = 0;              // points, 0 = default (11)
    std::string font;            // empty = default
    int numFmt = 0;              // built-in id (0 General, 2 "0.00", 14 date...) or >= 164 custom
    std::string fmtCode;         // the code for custom formats
    Side bL, bR, bT, bB;         // the cell's borders: left, right, top, bottom
    bool anyBorder() const { return bL.on() || bR.on() || bT.on() || bB.on(); }
    bool operator==(const Style&) const = default;
};

enum class VType : uint8_t { Empty, Num, Str, Bool, Err };

struct Cell {
    VType type = VType::Empty;   // the value; for a formula, its last result
    double num = 0;              // Num, Bool (0/1)
    std::string str;             // Str, Err ("#DIV/0!"), UTF-8
    std::string formula;         // without '='; empty when the cell holds a constant
    uint16_t style = 0;
    bool keepCached = false;     // the formula uses something we cannot compute: keep the value from the file
};

struct Range {
    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;   // inclusive, 0-based
    bool contains(int r, int c) const { return r >= r0 && r <= r1 && c >= c0 && c <= c1; }
};

inline uint64_t key(int r, int c) { return ((uint64_t)(uint32_t)r << 16) | (uint32_t)c; }
inline int keyRow(uint64_t k) { return (int)(k >> 16); }
inline int keyCol(uint64_t k) { return (int)(k & 0xFFFF); }

struct Sheet {
    std::string name = "Sheet1";
    std::map<uint64_t, Cell> cells;        // row-major order
    std::map<int, float> colW;             // width in characters (Excel units)
    std::map<int, float> rowH;             // height in points
    std::set<int> autoRows;                // rows of rowH whose height follows the text (not set by hand)
    float defColW = 8.43f, defRowH = 15.0f;
    std::vector<Range> merges;
    int freezeRows = 0, freezeCols = 0;
    bool hidden = false;

    const Cell* at(int r, int c) const {
        auto it = cells.find(key(r, c));
        return it == cells.end() ? nullptr : &it->second;
    }
    Cell& ref(int r, int c) { return cells[key(r, c)]; }
    float colWidth(int c) const { auto it = colW.find(c); return it == colW.end() ? defColW : it->second; }
    float rowHeight(int r) const { auto it = rowH.find(r); return it == rowH.end() ? defRowH : it->second; }
    int usedRows() const { return cells.empty() ? 0 : keyRow(cells.rbegin()->first) + 1; }
    int usedCols() const;
    const Range* mergeAt(int r, int c) const {
        for (auto& m : merges) if (m.contains(r, c)) return &m;
        return nullptr;
    }
};

struct Workbook {
    std::vector<Sheet> sheets;
    std::vector<Style> styles{Style{}};    // index 0 is the default style
    int active = 0;
    bool date1904 = false;
    // what the file had that this model drops when it is written again
    std::vector<std::string> lost;         // "charts", "macros", "pivots", "pictures", "condformats", "validation", "comments"
    int csvDelimiter = ',';                // CSV: the separator found in the file
    bool csvDecimalComma = false;          // CSV: numbers were written with a decimal comma
    std::string csvEncoding = "utf-8";

    int sheetIndex(const std::string& name) const;
    uint16_t styleId(const Style& s);      // finds or adds
    void recalc();                         // computes every formula (see formula.cpp)
};

// ---- files
struct LoadResult {
    bool ok = false;
    std::string error;                     // "encrypted", "corrupt", "toolarge"
};
LoadResult readXlsx(const Bytes& data, Workbook& wb);
Bytes writeXlsx(const Workbook& wb);
LoadResult readCsv(const Bytes& data, Workbook& wb, const std::string& extLower);
Bytes writeCsv(const Workbook& wb, int sheet);

// ---- addresses
std::string colName(int c);                          // 0 -> "A"
std::string cellName(int r, int c);                  // (0,0) -> "A1"
bool parseCellName(const std::string& s, int& r, int& c);

// ---- values and display
// what the user typed: a number, a date, TRUE/FALSE, a formula (=...) or text; returns the suggested number format
// (14 for a typed date, 10 for 12.5%) or -1
int parseInput(const std::string& utf8, Cell& out, bool decimalComma);
// the text a cell shows; decimal is '.' or ','
std::string display(const Workbook& wb, const Cell& c, char decimal = '.');
std::string editText(const Workbook& wb, const Cell& c, char decimal = '.');   // what the formula bar shows
std::string numberText(double v, char decimal = '.');                            // General format
std::string formatWith(double v, const std::string& code, char decimal = '.');   // a number format code, e.g. "#,##0.00"
double dateSerial(int y, int m, int d);
void serialToDate(double serial, int& y, int& m, int& d, int& hh, int& mm, int& ss);

// ---- structure edits (formulas everywhere follow the moved cells)
void insertRows(Workbook& wb, int sheet, int at, int n);
void deleteRows(Workbook& wb, int sheet, int at, int n);
void insertCols(Workbook& wb, int sheet, int at, int n);
void deleteCols(Workbook& wb, int sheet, int at, int n);
void renameSheet(Workbook& wb, int sheet, const std::string& name);

// ---- formulas (formula.cpp)
// moves the relative references of a formula by (dr, dc), as Excel does when a formula is copied
std::string shiftFormula(const std::string& f, int dr, int dc);
// rewrites references after rows or columns were inserted (n > 0) or deleted (n < 0) at `at` on sheet `target`;
// `own` is the sheet holding the formula. References into deleted cells become #REF!.
std::string adjustFormula(const std::string& f, const std::string& own, const std::string& target, bool rows, int at, int n);
std::string renameInFormula(const std::string& f, const std::string& from, const std::string& to);
bool knownFunction(const std::string& upperName);
std::string normalizeFormula(const std::string& typed);   // ';' -> ',', names upper case

}  // namespace sc::sheet
