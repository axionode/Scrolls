#pragma once
// Document model (ADR-0004). Portable: no Windows headers. Lengths in twips, font sizes in 1/20 pt.
#include <climits>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/base.h"
#include "core/u16.h"

namespace sc::doc {

constexpr int32_t kUnset = INT32_MIN;
constexpr char16_t kLineBreak = 0x2028;   // manual line break inside a paragraph
constexpr char16_t kObject = 0xFFFC;      // inline object placeholder

enum class StyleId : uint8_t { Normal = 0, Title, H1, H2, H3, H4, H5, H6, Quote, Code, Count };
const char* styleKey(StyleId s);           // "normal", "title", "h1"...
StyleId styleFromKey(const std::string& k);

struct CharFmt {
    int8_t bold = -1, italic = -1, underline = -1, strike = -1;  // -1 = from style
    int8_t vert = -1;                 // 0 baseline, 1 superscript, 2 subscript
    int32_t size = 0;                 // 1/20 pt, 0 = from style
    int64_t color = -1;               // 0xRRGGBB, -1 = from style ("auto")
    int64_t highlight = -1;           // 0xRRGGBB, -1 = none
    std::string font;                 // family, empty = from style
    std::string link;                 // URL, empty = none
    uint64_t img = 0;                 // inline picture on a kObject character: media id (ADR-0012)
    int32_t imgW = 0, imgH = 0;       // its size, twips
    bool empty() const { return *this == CharFmt{}; }
    bool operator==(const CharFmt&) const = default;
};

struct Run {
    int32_t len = 0;
    CharFmt fmt;
    bool operator==(const Run&) const = default;
};

enum class Align : int8_t { Unset = -1, Left = 0, Center, Right, Justify };

struct TabStop {
    int32_t pos = 0;      // twips from the left indent
    int8_t kind = 0;      // 0 left, 1 center, 2 right, 3 decimal
    bool operator==(const TabStop&) const = default;
};

// A line of a border: above or below a paragraph, on a side of a table cell (ADR-0028).
struct BorderLine {
    uint8_t w = 0;        // eighths of a point (4 = 0.5 pt, 12 = 1.5 pt, 18 = 2.25 pt); 0 = no line
    uint8_t kind = 0;     // 0 single, 1 double, 2 dashed, 3 dotted
    int32_t color = -1;         // a table cell's side: its own colour 0xRRGGBB, -1 = the cell's colour (bColor)
    bool on() const { return w > 0; }
    bool operator==(const BorderLine&) const = default;
};
inline constexpr BorderLine kThinLine{4, 0};

struct ParaFmt {
    Align align = Align::Unset;
    int32_t indentL = kUnset, indentR = kUnset, firstLine = kUnset;   // twips; firstLine < 0 = hanging
    int32_t spaceBefore = kUnset, spaceAfter = kUnset;                // twips
    int32_t lineSpacing = kUnset;                                     // percent: 100 single, 115, 150...
    int8_t keepNext = -1, keepLines = -1, pageBreakBefore = -1;
    BorderLine ruleTop, ruleBottom;                                         // a line above and below the paragraph
    int64_t ruleColor = -1;                                           // 0xRRGGBB, -1 = the text colour
    std::vector<TabStop> tabs;
    bool empty() const { return *this == ParaFmt{}; }
    bool operator==(const ParaFmt&) const = default;
};

enum class ListKind : uint8_t { None = 0, Bullet, Decimal, LowerLetter, UpperLetter, LowerRoman, UpperRoman };

struct ListRef {
    ListKind kind = ListKind::None;
    uint8_t level = 0;      // 0..8
    uint32_t id = 0;        // paragraphs with the same id and level share numbering
    int32_t start = 1;
    bool operator==(const ListRef&) const = default;
};

struct SectionProps {
    int32_t pageW = 11906, pageH = 16838;          // A4 portrait, twips
    bool landscape = false;                         // swaps width and height
    int32_t marginT = 1134, marginB = 1134, marginL = 1134, marginR = 1134;   // 20 mm
    int32_t headerDist = 709, footerDist = 709;
    Text header, footer;                            // header and footer text, lines split by '\n' (ADR-0013);
                                                    // "{PAGE}" and "{PAGES}" in it are the page number and the page count
    int8_t headerAlign = 1, footerAlign = 1;        // 0 left, 1 centre, 2 right
    int8_t pageNumbers = 0;                         // 0 none, 1 bottom center, 2 bottom right, 3 top right
    bool firstDifferent = false;
    int64_t hfColor = -1;                           // header and footer text 0xRRGGBB, -1 = muted text colour
    int32_t width() const { return landscape ? pageH : pageW; }
    int32_t height() const { return landscape ? pageW : pageH; }
    bool operator==(const SectionProps&) const = default;
};

enum class BlockKind : uint8_t { Paragraph = 0, Separator, PageBreak, SectionBreak };

// Tables (ADR-0004): every paragraph of a cell is an ordinary block that knows its cell. Consecutive blocks with
// the same table id form one table; blocks with the same row and col are the paragraphs of one cell.
struct CellRef {
    uint32_t table = 0;         // 0 = not in a table
    uint16_t row = 0, col = 0;  // grid position of the cell's first column
    uint16_t span = 1;          // columns covered (gridSpan)
    int8_t vmerge = 0;          // 0 none, 1 starts a vertical merge, 2 continues the cell above
    int32_t width = 0;          // twips, 0 = share the rest equally
    int64_t shade = -1;         // background 0xRRGGBB, -1 none
    bool header = false;        // repeat as header row (row flag, the same in every cell of the row)
    BorderLine bT = kThinLine, bL = kThinLine, bB = kThinLine, bR = kThinLine;   // the cell's own lines: top, left, bottom, right
    int64_t bColor = -1;        // their colour 0xRRGGBB when a side names none, -1 = black
    int64_t lineColor(const BorderLine& l) const { return l.color >= 0 ? l.color : bColor; }
    bool plainBorders() const { return bT == kThinLine && bL == kThinLine && bB == kThinLine && bR == kThinLine && bColor < 0; }
    bool in() const { return table != 0; }
    bool sameCell(const CellRef& o) const { return table == o.table && row == o.row && col == o.col; }
    bool operator==(const CellRef&) const = default;
};

struct Block {
    uint64_t id = 0;
    BlockKind kind = BlockKind::Paragraph;
    StyleId style = StyleId::Normal;
    Text text;
    std::vector<Run> runs;
    ParaFmt pf;
    ListRef list;
    int8_t sepKind = 0;           // Separator: 0 thin, 1 thick, 2 double
    SectionProps sect;            // SectionBreak: props of the section that starts here
    CellRef cell;                 // table cell this paragraph belongs to
    uint32_t version = 0;         // bumps on every change (layout cache key)

    bool isText() const { return kind == BlockKind::Paragraph; }
    int length() const { return (int)text.size(); }
    bool sameContent(const Block& o) const;
};

struct CustomProp {
    std::string name, type, value;   // type: text, number, date, bool
    bool operator==(const CustomProp&) const = default;
};

// ADR-0010: every field empty by default; only filled fields are ever written.
struct Meta {
    std::map<std::string, std::string> fields;   // title, subject, author, keywords, description, category, status,
                                                 // language, company, manager, lastModifiedBy, revision, version,
                                                 // template, created, modified, printed, application, appVersion,
                                                 // producer, identifier (dates ISO 8601 UTC)
    std::vector<CustomProp> custom;
    std::string get(const std::string& k) const {
        auto it = fields.find(k);
        return it == fields.end() ? std::string() : it->second;
    }
    void set(const std::string& k, const std::string& v) {
        if (v.empty()) fields.erase(k);
        else fields[k] = v;
    }
    bool empty() const { return fields.empty() && custom.empty(); }
    bool operator==(const Meta&) const = default;
};
extern const char* const kMetaKeys[];
extern const int kMetaKeyCount;

enum class ProfileMode : uint8_t { AsFile = 0, Classic, Custom };

// Pictures (ADR-0012). The store keeps PNG and JPEG only; everything else is converted when it comes in.
struct Media {
    std::string mime;                 // image/png, image/jpeg
    Bytes data;
    int32_t pxW = 0, pxH = 0;
    bool operator==(const Media&) const = default;
};

// Floating picture or facsimile: drawn over (or under) the page, the text does not flow around it.
enum class FloatRule : uint8_t { Here = 0, Page, All, List, First, Last, AllButFirst, Even, Odd };
struct Float {
    uint64_t id = 0;
    uint8_t kind = 0;                 // 0 picture, 1 facsimile
    uint64_t media = 0;
    FloatRule rule = FloatRule::Here;
    uint64_t anchor = 0;              // Here: block id of the paragraph it moves with
    bool yFromPage = false;           // Here: y is from the top of the anchor's page instead of the paragraph top
    int32_t page = 1;                 // Page: 1-based page number
    std::string pages;                // List: "1, 3, 5-7"
    int32_t x = 0, y = 0, w = 0, h = 0;   // twips; x from the left page edge, y see above / from the top page edge
    bool fromRight = false, fromBottom = false;   // page rules: x, y measured from the right / bottom edge
    bool behind = false;              // under the text instead of over it
    std::string name;
    bool operator==(const Float&) const = default;
};
// Page fields of headers and footers: "Page {PAGE} of {PAGES}" is drawn as "Page 3 of 12" on the third page.
extern const char16_t kPageField[];    // "{PAGE}"
extern const char16_t kPagesField[];   // "{PAGES}"
bool hasPageField(const Text& t);
Text expandPageFields(const Text& t, int page, int pages);
// One line of a header or footer cut into literal text and fields, for writers that have real fields.
struct HfPiece { Text text; int field = 0; };   // field: 0 text, 1 page number, 2 page count
std::vector<HfPiece> splitPageFields(const Text& line);

bool floatOnPage(const Float& f, int page, int pageCount);     // page rules only (1-based page)
std::vector<int> parsePageList(const std::string& s);           // "1, 3, 5-7" -> 1 3 5 6 7

struct Document {
    std::vector<Block> blocks;
    SectionProps firstSection;
    Meta meta;
    ProfileMode profile = ProfileMode::Classic;
    std::string customProfile = "nordic";
    bool autoHyphen = false;      // words are broken at line ends by the rules (ADR-0029); off as in Word
    uint64_t nextId = 1;
    uint32_t verSeq = 0;          // last block version handed out; versions only grow
    std::map<uint64_t, Media> media;   // pictures used by inline images and floats
    std::vector<Float> floats;

    uint64_t newId() { return nextId++; }
    uint64_t addMedia(Media m);       // returns the id of an identical picture if there is one
    Block makeParagraph(Text text = {}, StyleId style = StyleId::Normal);
    void ensureNotEmpty();           // a document always has at least one paragraph
    int find(uint64_t blockId) const;
};

// ---- paragraph text operations (keep runs consistent; all positions in UTF-16 code units)
void normalizeRuns(Block& b);
CharFmt fmtAt(const Block& b, int pos);          // format a character typed at pos would get
void insertText(Block& b, int pos, const Text& t, const CharFmt& f);
void insertRich(Block& b, int pos, const Block& src);   // inserts all text and runs of src at pos
void eraseText(Block& b, int a, int e);
Block splitTail(Block& b, int pos, uint64_t newId);    // b keeps [0,pos), returns [pos,end) as new block
void appendBlock(Block& dst, const Block& src);        // appends text and runs
Block sliceBlock(const Block& b, int a, int e);         // copy of [a,e) with runs, same paragraph props
template <class F> void applyFmt(Block& b, int a, int e, F mutate);
bool rangeAll(const Block& b, int a, int e, int8_t CharFmt::*field);   // every char in range has field == 1

// clusters: never put the caret inside a surrogate pair or before a combining mark
int prevCluster(const Text& t, int pos);
int nextCluster(const Text& t, int pos);
bool isWordChar(char32_t c);
int wordStart(const Text& t, int pos);
int wordEnd(const Text& t, int pos);

template <class F> void applyFmt(Block& b, int a, int e, F mutate) {
    if (a >= e) return;
    std::vector<Run> out;
    int p = 0;
    for (auto& r : b.runs) {
        int rs = p, re = p + r.len;
        p = re;
        if (re <= a || rs >= e) { out.push_back(r); continue; }
        if (rs < a) out.push_back({a - rs, r.fmt});
        Run mid{std::min(re, e) - std::max(rs, a), r.fmt};
        mutate(mid.fmt);
        out.push_back(mid);
        if (re > e) out.push_back({re - e, r.fmt});
    }
    b.runs = std::move(out);
    normalizeRuns(b);
}

}  // namespace sc::doc
