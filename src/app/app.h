#pragma once
// Scrolls application shell (ADR-0002, ADR-0020): window, menu bar, document tabs, start screen, editor screen,
// dialogs and toasts. Documents live in OpenDoc; the session service keeps every change safe (ADR-0017).
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/i18n.h"
#include "doc/cleanup.h"
#include "doc/edit.h"
#include "doc/profile.h"
#include "editor/docview.h"
#include "editor/pdfrender.h"
#include "formats/pdfdoc.h"
#include "formats/formats.h"
#include "formats/sheet.h"
#include "services/library.h"
#include "services/session.h"
#include "ui/ui.h"

namespace sc {

using ui::Align;
using ui::Color;
using ui::Font;
using ui::Icon;
using ui::Id;
using ComPtrBitmap = Microsoft::WRL::ComPtr<ID2D1Bitmap1>;
using ui::makeId;
using ui::Rect;

class App;

struct Dialog {
    virtual ~Dialog() = default;
    virtual float width() const { return 520; }
    virtual float height(App& a) const = 0;
    virtual void draw(App& a, ui::Ctx& c, const Rect& r) = 0;
    bool done = false;
};

struct Toast {
    std::wstring text;
    bool error = false;
    double until = 0;
    std::wstring actionLabel;
    std::function<void()> action;
};

struct OpenDoc {
    std::string id;                    // session id (uuid)
    doc::Document doc;
    doc::History hist;
    editor::DocView view;
    std::wstring path;                 // empty for new documents
    fmt::Format format = fmt::Format::Unknown;
    std::string encoding = "utf-8";
    bool dirtyFile = false;            // changes not written to the file
    std::wstring title;
    fmt::ImportReport report;
    bool reportShown = false;
    std::map<std::string, std::string> sourceProps;
    std::vector<std::string> traces;
    std::vector<std::pair<std::string, std::string>> origin;   // where the file was made, from the file itself
    bool snapshotPending = false;
    double lastChange = 0, lastSnapshot = 0;
    std::map<std::string, std::string> fieldValues;   // template fields last used in export
    std::string templateId;            // set while editing a template itself (ADR-0011)
    // PDF mode (ADR-0024): the original file, its parsed form and the page renderer
    bool pdfMode = false;
    Bytes pdfBytes;
    std::shared_ptr<pdf::Document> pdfDoc;
    std::shared_ptr<editor::PdfRender> pdfRender;
    // spreadsheet mode (ADR-0026): the book and the state of its grid
    std::shared_ptr<sheet::Workbook> book;
    std::shared_ptr<struct SheetState> sheetUi;
};

enum Cmd : int {
    CmdNone = 0,
    CmdNewDoc = 1, CmdOpenFile, CmdFromTemplateDlg, CmdSaveDoc, CmdSaveAsDoc, CmdSaveTemplateDlg, CmdExportDlg, CmdPrintDlg,
    CmdVersionsDlg, CmdExitApp, CmdClearRecentList, CmdCloseTab, CmdPdfToDoc, CmdNewSheet,
    CmdUndoEdit = 20, CmdRedoEdit, CmdCutSel, CmdCopySel, CmdPasteClip, CmdPastePlainClip, CmdPasteCleanClip, CmdFindDlg,
    CmdReplaceDlg, CmdSelectAllText,
    CmdInsertTable = 40, CmdInsertImage, CmdInsertFacsimile, CmdInsertSeparator, CmdInsertPageBreak, CmdInsertHeaderFooter,
    CmdFmtBold = 60, CmdFmtItalic, CmdFmtUnderline, CmdFmtStrike, CmdFmtParagraph, CmdFmtPageSetup, CmdFmtOrientation,
    CmdFmtProfiles, CmdFmtLandscape, CmdFmtPortrait, CmdFmtHyphenation,
    CmdToolCleanText = 80, CmdToolCleanKeep, CmdToolCleanDlg, CmdToolListsToDash, CmdToolSpelling, CmdToolProperties,
    CmdToolTemplates, CmdToolSettings,
    CmdViewInvisibles = 100, CmdViewZoom, CmdLangEn, CmdLangRu, CmdViewFitWidth, CmdView100,
    CmdHelpTopics = 120, CmdHelpKeys, CmdHelpAbout,
    CmdSpellAdd = 150, CmdSpellIgnore, CmdSpellBase = 160,   // + suggestion index (up to 10)
    CmdTableRowAbove = 170, CmdTableRowBelow, CmdTableColLeft, CmdTableColRight, CmdTableDelRow, CmdTableDelCol, CmdTableDelete,
    CmdFloatRuleBase = 180,    // + FloatRule
    CmdFloatFront = 190, CmdFloatBehind, CmdFloatCorner, CmdFloatResetSize, CmdFloatInline, CmdFloatDelete, CmdImageToFloat,
    CmdImageResetSize, CmdFloatSize,
    CmdStyleBase = 200,        // + StyleId
    CmdLineSpacingBase = 240,  // + index in kLineSpacings
    CmdInsertSoftHyphen = 250, CmdInsertNbHyphen, CmdInsertNbSpace,
    CmdViewThemeClassic = 256, CmdViewThemeCustom,
    CmdRuleBase = 260,         // + 0 below thin, 1 below bold, 2 below double, 3 above thin, 4 above bold, 5 none
    CmdRuleDialog = 267,       // the window: where, thickness, kind, colour
    CmdTblBorderBase = 270,    // + DocView::BorderSet
    CmdCellsDialog = 276,      // the window: background and lines of table cells
    CmdRecentBase = 1000,      // + index in the recent list
};

class App {
public:
    bool init(HWND h);
    void shutdown();
    void frame();
    void onActivity() {}
    bool onTimer();
    float uiScale() const { return uiScale_ / 100.0f; }
    void openFiles(const std::vector<std::wstring>& paths);

    bool maximized = false;
    HWND hwnd = nullptr;
    ui::Gfx gfx;
    ui::Ctx ctx{gfx};
    Library lib;
    Session session;
    std::unique_ptr<Dialog> dialog;

    void showDialog(std::unique_ptr<Dialog> d);
    void showToast(const std::wstring& text, bool error = false);
    void showToastAction(const std::wstring& text, const std::wstring& label, std::function<void()> fn);
    void runCommand(int cmd);
    void later(std::function<void()> fn) { deferred_ = std::move(fn); }

    // documents
    OpenDoc* active() { return activeIdx_ >= 0 && activeIdx_ < (int)docs_.size() ? docs_[(size_t)activeIdx_].get() : nullptr; }
    OpenDoc* newDocument(doc::Document d, const std::wstring& title);
    void activate(int idx);
    void closeTab(int idx, bool force = false);
    bool saveDoc(OpenDoc& d, bool saveAs);
    bool writeFile(const std::wstring& path, const Bytes& data);
    bool exportTo(OpenDoc& d, fmt::Format f, const std::wstring& path, const fmt::ExportStyle& st, const doc::Meta& meta,
                  bool fileDates);
    std::wstring pickSave(const std::wstring& defName, fmt::Format& f, bool allowAll);
    void showInFolder(const std::wstring& file);   // Explorer with the file selected; never blocks the window
    void openFolder(const std::wstring& folder);
    void runCleanup(bool modeA, const doc::CleanupOptions* custom = nullptr);
    void runListsToDash();
    doc::Profile customProfile() const { return custom_; }
    doc::Profile profileFor(const doc::Document& d) const;
    void applyProfile(OpenDoc& d);
    void restoreSessionDoc(const std::string& id);
    std::vector<SessionDoc> unclosed;      // session docs not open in a tab
    std::vector<std::string> tbOverflow_;   // toolbar buttons that did not fit, as listed under the "more" button
    bool propertiesOpen = false;
    bool facsimileOpen = false;
    bool findOpen = false, replaceOpen = false;
    std::wstring findText, replaceText;
    bool findCase = false;

    friend struct EditorUi;

    int language() const { return lang_; }
    void setLanguage(int l);
    void setCustomProfile(const doc::Profile& p);

    // templates (ADR-0011)
    void newFromTemplate(const std::string& id);
    void editTemplate(const std::string& id);
    bool saveTemplateDoc(OpenDoc& d);
    void loadSourceInfo(OpenDoc& d);

    // pictures and facsimiles (ADR-0012)
    void insertImageFromFile();
    std::wstring pickImage();
    void drawFacsimilePanel(const Rect& r, OpenDoc& d);
    void placeFacsimile(const FacsimileInfo& f);
    void reloadFacsimiles() { facsimilesDirty_ = true; }
    std::vector<FacsimileInfo> facsimiles_;
    bool facsimilesDirty_ = true;
    std::map<std::string, ComPtrBitmap> faxThumbs_;
    void normalizeMedia(doc::Document& d);
    void openPdf(const std::wstring& path, const Bytes& data);   // PDF mode (ADR-0024)
    bool setupPdfMode(OpenDoc& d, const Bytes& data, bool buildPages);
    bool savePdf(OpenDoc& d, const std::wstring& path, const doc::Meta& meta, bool fileDates);
    // spreadsheets (ADR-0026)
    void newSheet();
    void openSheet(const std::wstring& path, const Bytes& data, fmt::Format f);
    bool restoreSheet(OpenDoc& d);
    bool saveSheet(OpenDoc& d, bool saveAs, bool confirmed);
    std::wstring pickSheetSave(const std::wstring& defName, fmt::Format& f);
    void drawSheet(const Rect& area, OpenDoc& d);
    bool sheetCommand(OpenDoc& d, int cmd);
    void sheetCommandRun(OpenDoc& d, int cmd);
    void sheetToSession(OpenDoc& d);
    bool recentDirtyFlag() const { return recentDirty_; }

    // spelling context menu state (ADR-0015)
    Text spellWord_;
    std::vector<Text> spellSuggest_;
    int spellBlock_ = -1, spellA_ = 0, spellE_ = 0;
    uint64_t spellRev_ = 0;

private:
    void drawTitleBar(const Rect& r);
    void drawStart(const Rect& r);
    void drawEditor(const Rect& r);
    void drawToast();
    void drawDialog();
    void handleShortcuts();
    void handleMenus();
    std::vector<ui::MenuItem> menuItems(int menu);
    ui::MenuItem tableBordersMenu(bool enabled);   // Format menu and the table's context menu
    std::vector<std::wstring> pickOpen();
    void reloadRecent();
    void reloadUnclosed();
    void openOne(const std::wstring& path);
    void wireDoc(OpenDoc& d);
    void tickSession(bool force);
    SessionDoc infoOf(const OpenDoc& d) const;

    std::vector<std::unique_ptr<OpenDoc>> docs_;
    int activeIdx_ = -1;
    Toast toast_;
    std::function<void()> deferred_;
    int uiScale_ = 100;
    int lang_ = 0;
    std::vector<RecentFile> recent_;
    bool recentDirty_ = true;
    int recentMenuPath_ = -1;
    doc::Profile custom_;
    double lastTick_ = 0;
};

std::unique_ptr<Dialog> makeAboutDialog();
std::unique_ptr<Dialog> makeKeysDialog();
std::unique_ptr<Dialog> makeExportDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeSaveTemplateDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeTemplatesDialog(App& a);
std::unique_ptr<Dialog> makeSettingsDialog(App& a);
std::unique_ptr<Dialog> makeTableDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeParagraphDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeRuleDialog(App& a, OpenDoc& d);
// Toolbar pictures drawn by hand, for the document and the spreadsheet toolbars alike. Every one lives in the same
// box in the middle of its 30 by 30 button: 13 wide and 11 high, drawn with a 1.5 line, the size the icons of the
// set have at 16. Letters (bold, underline, strike, colour, marks) are one font at one height, a pixel above the
// middle so that a bar fits under them.
inline constexpr float kGlyphLine = 1.5f;
// kind: 0 left, 1 centre, 2 right, 3 justified
inline void glyphAlign(ui::Gfx& g, const ui::Rect& r, int kind, ui::Color c) {
    const float w = 13, x0 = r.cx() - w / 2;
    float ws[4] = {w, w * 0.62f, w, w * 0.62f};
    for (int i = 0; i < 4; ++i) {
        float y = r.cy() - 5.5f + i * 11.0f / 3;
        float lw = kind == 3 ? w : ws[i];
        float lx = kind == 1 ? x0 + (w - lw) / 2 : kind == 2 ? x0 + w - lw : x0;
        g.line(lx, y, lx + lw, y, c, kGlyphLine);
    }
}
inline void glyphLetter(ui::Gfx& g, const ui::Rect& r, const wchar_t* s, ui::Color c) {
    g.text(s, {r.x, r.y - 1, r.w, r.h}, ui::Font::BodyStrong, c, ui::Align::Center);
}
// a slanted I with serifs, as high as the capital letters beside it
inline void glyphItalic(ui::Gfx& g, const ui::Rect& r, ui::Color c) {
    float t = r.cy() - 6, b = r.cy() + 4;
    g.line(r.cx() + 1.5f, t, r.cx() - 1.5f, b, c, kGlyphLine);
    g.line(r.cx() - 0.5f, t, r.cx() + 4, t, c, kGlyphLine);
    g.line(r.cx() - 4, b, r.cx() + 0.5f, b, c, kGlyphLine);
}
inline ui::Rect glyphBar(const ui::Rect& r) { return {r.cx() - 6.5f, r.b() - 8.5f, 13, 2.5f}; }

// The colours offered for text, lines and cell backgrounds (ADR-0028): calm business tones that go together.
// Text and lines: neutrals first, then muted colours, white last (for dark heading rows).
inline constexpr uint32_t kInkPalette[] = {0x000000, 0x2B2F36, 0x44546A, 0x6B7280, 0x9AA0A6, 0x1F3A5F, 0x2E5E8C, 0x2F6B5A,
                                           0x8A6A1F, 0xA04A3C, 0x8C3B4A, 0x5B4B8A, 0xFFFFFF};
// Backgrounds, six rows of ten. Every column is one hue: grey-blue, blue, cyan, teal, green, yellow, orange, red,
// pink, violet. The rows go from greys through faint tints, pastels and soft colours to the clean bright and deep
// colours of flat design, which suit a heading row (text of automatic colour turns white on them).
inline constexpr int kFillCols = 10;
inline constexpr uint32_t kFillPalette[] = {
    0xFFFFFF, 0xF5F5F5, 0xEEEEEE, 0xE0E0E0, 0xCFCFCF, 0xBDBDBD, 0x9E9E9E, 0x757575, 0x424242, 0x212121,
    0xECEFF1, 0xE3F2FD, 0xE0F7FA, 0xE0F2F1, 0xE8F5E9, 0xFFF8E1, 0xFFF3E0, 0xFFEBEE, 0xFCE4EC, 0xF3E5F5,
    0xCFD8DC, 0xBBDEFB, 0xB2EBF2, 0xB2DFDB, 0xC8E6C9, 0xFFECB3, 0xFFE0B2, 0xFFCDD2, 0xF8BBD0, 0xE1BEE7,
    0xB0BEC5, 0x90CAF9, 0x80DEEA, 0x80CBC4, 0xA5D6A7, 0xFFE082, 0xFFCC80, 0xEF9A9A, 0xF48FB1, 0xCE93D8,
    0x607D8B, 0x3498DB, 0x00ACC1, 0x1ABC9C, 0x2ECC71, 0xF1C40F, 0xE67E22, 0xE74C3C, 0xEC407A, 0x9B59B6,
    0x34495E, 0x2980B9, 0x00838F, 0x16A085, 0x27AE60, 0xF39C12, 0xD35400, 0xC0392B, 0xC2185B, 0x8E44AD};
std::unique_ptr<Dialog> makeCellsDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makePageSetupDialog(App& a, OpenDoc& d, int sectBlock);
// Line spacings offered in the toolbar and the Format menu, in percent of a single line.
inline constexpr int kLineSpacings[] = {100, 115, 150, 200, 250, 300};
std::wstring lineSpacingLabel(int percent);   // "1,15" in Russian, "1.15" in English
std::unique_ptr<Dialog> makeHeaderFooterDialog(App& a, OpenDoc& d, int sectBlock, bool focusFooter);
std::unique_ptr<Dialog> makePageListDialog(App& a, OpenDoc& d);
void drawFloatBar(App& a, OpenDoc& d, const Rect& content);
std::vector<ui::MenuItem> floatMenu(OpenDoc& d);
std::unique_ptr<Dialog> makeFloatSizeDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeFacsimileDialog(App& a, const std::wstring& path, const std::string& editId);
std::unique_ptr<Dialog> makeCleanupDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeCloseDialog(App& a, int idx);
std::unique_ptr<Dialog> makeLossyDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makePdfConvertDialog(App& a, OpenDoc& d);
std::unique_ptr<Dialog> makeSheetLostDialog(App& a, OpenDoc& d, const std::wstring& list);
std::unique_ptr<Dialog> makeSheetCsvDialog(App& a, OpenDoc& d, const std::wstring& path);
std::wstring trf(S s, const std::wstring& arg);   // replaces %s / %d
std::wstring fileNameOf(const std::wstring& p);
const wchar_t* filterName(fmt::Format f);
const wchar_t* extOf(fmt::Format f);

}  // namespace sc
