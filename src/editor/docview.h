#pragma once
// DocView: pages, layout, caret, selection, input (ADR-0005). One instance per open document.
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <functional>
#include <unordered_map>
#include <vector>

#include "doc/edit.h"
#include "doc/profile.h"
#include "ui/ui.h"

namespace sc::editor {

using Microsoft::WRL::ComPtr;

struct ParaLayout {
    uint32_t version = 0;
    float width = -1;
    uint64_t profileRev = 0;
    int devGen = -1;
    ComPtr<IDWriteTextLayout> layout;
    int pre = 0;                         // extra units before the model text (first-line indent object)
    // Automatic hyphenation (ADR-0029): the layout text carries a soft hyphen before each of these model offsets.
    std::vector<uint32_t> ins;
    bool hyph = false;                   // built with automatic hyphenation on
    // model offset -> layout position (after the hyphen that stands before it) and back
    uint32_t lp(int off) const {
        uint32_t n = 0;
        while (n < ins.size() && (int)ins[n] <= off) ++n;
        return (uint32_t)(pre + off) + n;
    }
    uint32_t lpb(int off) const {        // the same, before that hyphen: runs of formatting take their hyphens along
        uint32_t n = 0;
        while (n < ins.size() && (int)ins[n] < off) ++n;
        return (uint32_t)(pre + off) + n;
    }
    int mp(int pos) const {
        int q = pos - pre, n = 0;
        while ((size_t)n < ins.size() && q > (int)ins[(size_t)n] + n) ++n;
        return q - n;
    }
    std::vector<float> lineTop, lineH;   // per line, layout coordinates
    std::vector<float> lineBase;         // baseline from the line top
    std::vector<uint32_t> lineStart, lineLen;
    float textH = 0;
    float before = 0, after = 0, indentL = 0, indentR = 0;
    float ruleT = 0, ruleB = 0;          // room of the line above and below the paragraph, already in before and after
    float hang = 0;                      // list marker room left of the text (the hanging indent)
    bool keepNext = false, keepLines = false, pageBreakBefore = false;
    int64_t shade = -1;
    // A line that ends at a soft hyphen (U+00AD) shows a hyphen there: where, how wide, in which font and colour.
    struct LineHyphen { int line = 0; uint32_t pos = 0; float w = 0; IDWriteTextFormat* tf = nullptr; uint32_t color = 0; };
    std::vector<LineHyphen> hyphens;
    Text label;                          // list marker
    float fixedH = 0;                    // separator and break blocks
};

struct Frag {
    int block = 0;
    int line0 = 0, line1 = 0;            // [line0, line1)
    float y = 0, h = 0;                  // page coordinates (DIP) of the fragment text top and height
    float x = 0, w = 0;                  // table cells: offset from the left margin and width (w == 0: full width)
};

struct CellBox {
    float x = 0, y = 0, w = 0, h = 0;    // x from the left margin, page coordinates
    int64_t shade = -1;
    bool continued = false;              // vertical merge: no line between this cell and the one above
    doc::BorderLine b[4];                      // the cell's lines: top, left, bottom, right
    int64_t color = -1;
    uint32_t table = 0;                  // which cell this is: for the selection of cells
    uint16_t row = 0, col = 0, span = 1;
};

struct FloatPlace {
    int idx = 0;                         // index in Document::floats
    int page = 0;
    float x = 0, y = 0, w = 0, h = 0;    // page coordinates (DIP)
};

struct Page {
    doc::SectionProps sect;
    float w = 0, h = 0;                  // DIP
    float top = 0;                       // document space
    float mL = 0, mR = 0, mT = 0, mB = 0;
    std::vector<Frag> frags;
    std::vector<CellBox> cells;
    int sectBlock = -1;                  // block index of the SectionBreak that starts this section, -1 first section
};

class DocView {
public:
    DocView();
    ~DocView();
    void attach(doc::Document* d, doc::History* h);
    void setProfile(const doc::Profile& p);
    const doc::Profile& profile() const { return profile_; }

    // input + drawing for one frame inside r; keyboard = the document has keyboard focus
    void frame(ui::Ctx& c, const ui::Rect& r, bool keyboard);

    // edits (record into history, notify onChange, relayout)
    void apply(doc::Change ch, bool record = true);
    void undo();
    void redo();
    void typeText(const Text& t);
    void copy();
    void cut();
    void paste(bool plain);
    void pasteBlocks(std::vector<doc::Block> blocks, const std::map<uint64_t, doc::Media>* media = nullptr);
    void selectAll();
    void toggleChar(int8_t doc::CharFmt::*field);
    void setCharFmt(const std::function<void(doc::CharFmt&)>& fn);
    void clearCharFormatting();
    void setStyle(doc::StyleId s);
    void setAlign(doc::Align a);
    void setLineSpacing(int percent);
    void setParaFmt(const std::function<void(doc::Block&)>& fn);   // the paragraphs of the selection, one undo step
    void toggleList(doc::ListKind k);
    void indent(int delta);
    void insertBlock(doc::BlockKind k);

    // tables (ADR-0004)
    enum TableOp { RowAbove, RowBelow, ColLeft, ColRight, DelRow, DelCol, DelTable };
    bool inTable() const;
    void insertTable(int rows, int cols);
    void tableOp(TableOp op);
    // The lines of the table cells (ADR-0028): of the selected cells, or of the whole table when nothing is
    // selected. BelowThick is the line under the selected rows, or under the row of the caret.
    enum BorderSet { BordersAll, BordersNone, BordersOuter, BordersOuterThick, BordersBelowThick };
    void tableBorders(BorderSet set);
    // The look of table cells in one step (ADR-0028). scope: 0 the selected cells (or the cell of the caret),
    // 1 their rows, 2 their columns, 3 the whole table. lines: -1 keep, 0 all sides, 1 none, 2 outside only
    // (inner lines go), 3 outside (inner lines stay), 4 bottom, 5 top, 6 inside only, 7 left, 8 right.
    // clear removes the chosen lines instead of drawing them. fill: -2 keep, -1 none.
    struct CellLook { int scope = 0; int lines = -1; doc::BorderLine line = doc::kThinLine; int64_t color = -1; int64_t fill = -2; bool clear = false; };
    void tableLook(const CellLook& op);
    // The cells the selection covers: a rectangle between the cell where it starts and the cell where it ends.
    // multi is false while the selection stays inside one cell.
    bool cellRange(uint32_t& table, int& r0, int& r1, int& c0, int& c1, bool& multi) const;
    const doc::CellRef* caretCell() const;
    // The lines above and below the paragraphs of the selection, with their colour: above the first one, below
    // the last one.
    void setParaRules(doc::BorderLine top, doc::BorderLine bottom, int64_t color);
    void paraRules(doc::BorderLine& top, doc::BorderLine& bottom, int64_t& color) const;
    bool wantsRuleDialog();   // a double click on a paragraph's line asks for its window
    // a line under or above the paragraphs of the selection: 0 below thin, 1 below bold, 2 below double,
    // 3 above thin, 4 above bold, 5 none
    void setParaRule(int kind);
    bool nextCell(int dir);   // Tab / Shift+Tab; false when there is no cell in that direction

    // headers and footers (ADR-0013): double click in the top or bottom margin asks for the editor
    bool wantsHeaderFooter(int& sectBlock, bool& header);
    int sectionAtCaret() const;
    const doc::SectionProps& sectionProps(int sectBlock) const;
    // Changes the section that starts at sectBlock (-1: the first one) or every section, as one undo step.
    void editSections(int sectBlock, bool allSections, const std::function<void(doc::SectionProps&)>& fn);
    void setHeaderFooter(int sectBlock, bool allSections, const Text& header, const Text& footer, int8_t pageNumbers, bool firstDifferent,
                         int64_t color, int8_t headerAlign = 1, int8_t footerAlign = 1);
    int sectionCount() const;
    std::wstring hfTipHeader, hfTipFooter;   // hover hints over the margins, set by the app
    void setSelection(doc::Sel s, bool scroll = true);

    // pictures and floats (ADR-0012)
    void insertImage(const doc::Media& m);                    // inline at the caret
    void addFloat(const doc::Media& m, uint8_t kind, const std::string& name, int32_t wTw, int32_t hTw);
    const doc::Float* selectedFloat() const;
    void selectFloat(uint64_t id) { selFloat_ = id; }
    void setFloatRule(doc::FloatRule r, const std::string& pages = {});
    void setFloatBehind(bool behind);
    void setFloatFromCorner(bool fromRightBottom);
    void setFloatSize(int32_t wTw, int32_t hTw);
    void resetFloatSize();
    void deleteFloat();
    bool selectedFloatRect(ui::Rect& screen) const;           // last frame, for the floating bar
    bool wantsFloatMenu(float& x, float& y);
    bool imageSelected(int* block = nullptr, int* off = nullptr) const;   // one inline picture is the selection
    void floatToInline();                                     // the selected float becomes an inline picture
    void imageToFloat();                                      // the selected inline picture starts floating
    void resetImageSize();
    std::vector<int> missingListPages() const;                 // "on pages 9-10": numbers past the end
    // floats by page number: page (1-based) and the first paragraph that starts on it, for writers without pages
    struct PagePlacement { uint64_t floatId; int page; size_t block; };
    std::vector<PagePlacement> pagePlacements() const;
    void drawInlineImage(uint64_t media, float x, float y, float w, float h);   // called by the inline object
    uint64_t mediaOfBitmap(ID2D1Bitmap* b) const;             // PDF export: which picture a bitmap shows
    std::function<void(const doc::Media&)> onMedia;           // a picture entered the document (session stores it)
    const std::vector<FloatPlace>& floatPlacements() const { return placed_; }
    // PDF mode (ADR-0024): pages come from the PDF, the text cannot be edited, pictures can be placed
    bool readOnly = false;
    std::function<void(ui::Gfx&, int page, float w, float h, float zoom)> pageBackground;
    int visiblePage() const;

    // state for toolbar and status bar
    doc::CharFmt caretFormat() const;          // effective direct format at the caret (pending wins)
    doc::ResolvedChar caretResolved() const;
    const doc::Block* caretBlock() const;
    int pageCount() const { return (int)pages_.size(); }
    int currentPage() const;
    uint64_t rev() const { return rev_; }
    bool wantsContextMenu(float& x, float& y);   // right click happened this frame
    void ensureCaretVisible() { scrollToCaret_ = softScroll_ = true; }
    void setZoom(float z);
    float zoom() const { return zoom_; }
    void zoomToWidth() { fitWidth_ = true; }

    // export and print: lay out every page, then draw one page at a time onto the current D2D target (ADR-0023)
    bool layoutForExport(ui::Gfx& g);
    void drawPageForExport(ui::Gfx& g, int i);
    float pageW(int i) const { return pages_[(size_t)i].w; }
    float pageH(int i) const { return pages_[(size_t)i].h; }

    doc::Sel sel;
    doc::CharFmt pending;
    bool hasPending = false;
    bool invisibles = false;
    bool spellCheck = true;
    std::vector<std::pair<doc::Pos, doc::Pos>> highlights;   // find results
    std::function<void(const doc::Change&)> onChange;
    // clipboard import of other programs' formats ("HTML Format", "Rich Text Format") and export for copy
    std::function<doc::Document(const wchar_t* format, const std::string& raw)> clipboardToDoc;
    std::function<void(const std::vector<doc::Block>&, const std::map<uint64_t, doc::Media>&, std::string& html, std::string& rtf)> clipboardFormats;

private:
    void relayout(ui::Gfx& g);
    ParaLayout& layoutOf(int i, ui::Gfx& g);
    void paginate(ui::Gfx& g);
    void draw(ui::Ctx& c, const ui::Rect& r);
    void drawPage(ui::Gfx& g, const Page& p, float x, float y);
    IDWriteTextFormat* hfFormat(float& lineH);
    float hfTextHeight(const std::wstring& t, float w);
    void drawHeaderFooter(ui::Gfx& g, const Page& p, int pageIdx);
    void handleMouse(ui::Ctx& c, const ui::Rect& r);
    void handleKeys(ui::Ctx& c);
    bool caretRect(doc::Pos p, float& x, float& y, float& h);   // document space
    void anchorView();                                           // keep the view still through the next relayout
    bool blockTop(int b, float& y) const;                        // document space
    void undoScroll(const doc::Sel& was, bool floatsOnly);
    doc::Pos hit(float x, float y);                              // document space
    doc::Pos lineEdge(doc::Pos p, bool end);
    doc::Pos vertical(doc::Pos p, int dir, float& keepX);
    float pageX(const Page& p) const;
    ID2D1SolidColorBrush* brushFor(ui::Gfx& g, uint32_t rgb, float alpha = 1.0f);
    void moveCaret(doc::Pos p, bool extend);
    void imePosition(ui::Ctx& c);
    void placeFloats();
    void drawFloats(ui::Gfx& g, const Page& p, int pageIdx, bool behind);
    bool floatMouse(ui::Ctx& c, const ui::Rect& r);             // presses and drags on floats and picture handles
    bool floatKeys(ui::Ctx& c);
    ID2D1Bitmap1* bitmapFor(uint64_t media);
    int floatAt(float docX, float docY, int* page, int* handle) const;   // index into placed_, -1 none
    doc::Float rerule(const doc::Float& f, int page, float x, float y) const;   // keeps the rule, moves to (x, y) on page
    bool imageRect(doc::Pos p, float& x, float& y, float& w, float& h);   // document space
    // heading rail: one short bar per heading at the left edge of the view, a click jumps to that heading
    struct RailEntry { int block; int level; float y; };
    void railLayout(const ui::Rect& r);
    bool railInput(ui::Ctx& c);
    void railDraw(ui::Ctx& c);

    doc::Document* doc_ = nullptr;
    doc::History* hist_ = nullptr;
    doc::Profile profile_;
    uint64_t profileRev_ = 1;
    std::unordered_map<uint64_t, ParaLayout> cache_;
    std::vector<Page> pages_;
    std::vector<std::vector<std::pair<int, int>>> blockFrags_;   // per block: (page, frag)
    std::vector<uint64_t> laidIds_;                               // block ids as of the last pagination
    std::vector<Text> labels_;
    uint64_t rev_ = 1, laidRev_ = 0;
    int devGen_ = -1;
    std::unordered_map<uint64_t, ComPtr<ID2D1SolidColorBrush>> brushes_;
    float zoom_ = 1.0f;
    bool fitWidth_ = false;
    float scrollY_ = 0, scrollTarget_ = 0;
    float docW_ = 0, docH_ = 0;
    ui::Rect view_{};
    float keepX_ = -1;
    bool dragging_ = false, scrollDrag_ = false;
    float scrollDragOff_ = 0;
    double lastClick_ = 0;
    int clicks_ = 0;
    float lastClickX_ = 0, lastClickY_ = 0;
    int scrollToFloat_ = 0;              // frames left to bring a just placed picture into view
    bool scrollToCaret_ = true;
    bool softScroll_ = false;            // scrollToCaret_ that leaves alone a selection still partly in view
    int anchorBlock_ = -1;               // block to hold in place through the next relayout (anchorView)
    uint64_t anchorId_ = 0;
    float anchorY_ = 0;
    double caretSince_ = 0;
    bool ctxMenu_ = false;
    bool focused_ = false;
    bool exporting_ = false;
    bool hfReq_ = false, hfHeader_ = true;
    bool ruleReq_ = false;
    int hfSect_ = -1;
    double lastMarginClick_ = 0;
    float lastMarginX_ = 0, lastMarginY_ = 0;
    float ctxX_ = 0, ctxY_ = 0;
    ComPtr<IDWriteTextFormat> labelFmt_;
    std::vector<FloatPlace> placed_;
    uint64_t selFloat_ = 0;
    int floatDrag_ = 0;                  // 0 none, 1 move, 2 resize (corner in dragCorner_)
    int dragCorner_ = 0;                 // 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left
    int dragPage_ = 0;
    float dragX0_ = 0, dragY0_ = 0;      // document space at press
    FloatPlace dragStart_{}, dragNow_{};
    bool dragMoved_ = false;
    bool floatMenu_ = false;
    float floatMenuX_ = 0, floatMenuY_ = 0;
    ui::Rect floatScreen_{};
    bool floatScreenValid_ = false;
    int imgDrag_ = 0;                    // inline picture resize: 0 none, else corner + 1
    doc::Pos imgPos_{};
    float imgW0_ = 0, imgH0_ = 0, imgW_ = 0, imgH_ = 0;
    std::unordered_map<uint64_t, ComPtr<ID2D1Bitmap1>> bitmaps_;
    ID2D1DeviceContext* drawDc_ = nullptr;
    std::vector<RailEntry> rail_;
    ui::Rect railArea_{}, railHit_{};
    float railStep_ = 0;
    int railHover_ = -1;
};

}  // namespace sc::editor
