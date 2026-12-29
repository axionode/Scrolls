// Spreadsheet mode (ADR-0026): a grid like the everyday part of Excel or Google Sheets. Cells, formulas, widths and
// heights, merged cells, simple formatting, rows and columns, several sheets, clipboard as tab-separated text.
#include <windows.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"
#include "editor/fonts.h"
#include "editor/images.h"

namespace sc {

using namespace ui;
using namespace ui::theme;
using sheet::Cell;
using sheet::Sheet;
using sheet::Style;
using sheet::VType;
using sheet::Workbook;

struct SheetState {
    int r = 0, c = 0, ar = 0, ac = 0;       // active cell and the anchor of the selection
    float sx = 0, sy = 0;                   // scroll, pixels at the current zoom
    float zoom = 1;
    bool editing = false;
    int editR = 0, editC = 0, editSheet = 0;
    bool editInCell = true;
    std::wstring edit;                      // the text being typed (also what the formula bar shows)
    std::vector<std::shared_ptr<Workbook>> undo, redo;
    int drag = 0;                           // 1 cells, 2 column border, 3 row border
    int dragIndex = 0;
    float dragStart = 0, dragOrig = 0;
    // internal clipboard: formulas move with the paste, values go to other programs as text
    std::wstring clipText;
    std::vector<std::vector<Cell>> clip;
    int clipR = 0, clipC = 0;
    int renaming = -1;
    std::wstring renameText;
    sheet::Range fillSrc;                   // dragging the fill handle: the cells being repeated
    int fillR = -1, fillC = -1;
    int lastSheet = -1;
};

namespace {

constexpr float kRowHdrW = 48, kColHdrH = 22;
const Color kPaper = rgb(0xFFFFFF), kGrid = rgb(0xE2E3E3), kHdr = rgb(0xF3F4F6), kHdrText = rgb(0x5F6368), kInk = rgb(0x202124);
const Color kSel = rgb(0x1A73E8);
const uint32_t kFills[] = {0xFFF2CC, 0xFCE4D6, 0xE2EFDA, 0xDDEBF7, 0xEDE2F6, 0xF2F2F2, 0xFFFF00, 0xC6EFCE, 0xFFC7CE, 0xBDD7EE};

char decimalChar() {
    wchar_t b[8] = {0};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, b, 8) > 0 && b[0] == L',') return ',';
    return '.';
}

// ---- cell text through DirectWrite: fonts and sizes from the file
struct CellText {
    std::map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats;
    std::map<uint32_t, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes;
    int gen = -1;
    IDWriteTextFormat* format(const std::wstring& family, float size, bool bold, bool italic) {
        wchar_t k[32];
        swprintf(k, 32, L"|%.2f|%d%d", size, bold ? 1 : 0, italic ? 1 : 0);
        std::wstring key = family + k;
        auto it = formats.find(key);
        if (it != formats.end()) return it->second.Get();
        Microsoft::WRL::ComPtr<IDWriteTextFormat> f;
        IDWriteFactory5* fac = editor::fonts().factory();
        if (!fac || FAILED(fac->CreateTextFormat(family.c_str(), nullptr, bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                                 italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                                 L"", &f)))
            return nullptr;
        if (formats.size() > 200) formats.clear();
        formats[key] = f;
        return f.Get();
    }
    ID2D1SolidColorBrush* brush(Gfx& g, uint32_t rgbv) {
        if (gen != g.generation()) { brushes.clear(); gen = g.generation(); }
        auto it = brushes.find(rgbv);
        if (it != brushes.end()) return it->second.Get();
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> b;
        if (!g.dc() || FAILED(g.dc()->CreateSolidColorBrush(D2D1::ColorF(rgbv), &b))) return nullptr;
        brushes[rgbv] = b;
        return b.Get();
    }
};
CellText& cellText() {
    static CellText t;
    return t;
}

float fontPx(const Style& s, float zoom) { return (s.size > 0 ? s.size : 11.0f) * 96.0f / 72.0f * zoom; }
std::wstring fontOf(const Style& s) { return s.font.empty() ? L"Calibri" : fromUtf8(s.font); }

// ---- geometry: positions from the start of the sheet, in pixels at zoom 1
float colPx(const Sheet& sh, int c) {
    float w = sh.colWidth(c);
    return w <= 0 ? 0 : std::round(w * 7.0f + 5.0f);
}
float rowPx(const Sheet& sh, int r) {
    float h = sh.rowHeight(r);
    return h <= 0 ? 0 : std::round(h * 4.0f / 3.0f);
}
float colX(const Sheet& sh, int c) {
    float x = 0;
    // default columns are uniform; only the custom ones need a walk
    float dw = sh.defColW <= 0 ? 0 : std::round(sh.defColW * 7.0f + 5.0f);
    x = dw * c;
    for (auto it = sh.colW.begin(); it != sh.colW.end() && it->first < c; ++it) x += colPx(sh, it->first) - dw;
    return x;
}
float rowY(const Sheet& sh, int r) {
    float dh = sh.defRowH <= 0 ? 0 : std::round(sh.defRowH * 4.0f / 3.0f);
    float y = dh * r;
    for (auto it = sh.rowH.begin(); it != sh.rowH.end() && it->first < r; ++it) y += rowPx(sh, it->first) - dh;
    return y;
}
int colAt(const Sheet& sh, float x) {
    int lo = 0, hi = sheet::kMaxCols - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (colX(sh, mid) <= x) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}
int rowAt(const Sheet& sh, float y) {
    int lo = 0, hi = sheet::kMaxRows - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (rowY(sh, mid) <= y) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

sheet::Range selRange(const SheetState& s) {
    return {std::min(s.r, s.ar), std::min(s.c, s.ac), std::max(s.r, s.ar), std::max(s.c, s.ac)};
}

std::wstring w(const std::string& s) { return fromUtf8(s); }

// Text for every program and, when given, the same cells as an HTML table: borders, fills and type go with them
// into a document or another spreadsheet (ADR-0028).
void clipboardSetText(HWND hwnd, const std::wstring& s, const std::string& html = std::string()) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (h) {
        void* p = GlobalLock(h);
        memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        SetClipboardData(CF_UNICODETEXT, h);
    }
    if (!html.empty()) {
        // CF_HTML: a header with byte offsets of the whole HTML and of the fragment
        std::string pre = "<html><body>\r\n<!--StartFragment-->", post = "<!--EndFragment-->\r\n</body></html>";
        char head[200];
        const char* f = "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
        size_t hl = (size_t)snprintf(head, sizeof(head), f, (size_t)0, (size_t)0, (size_t)0, (size_t)0);
        size_t sf = hl + pre.size(), ef = sf + html.size(), eh = ef + post.size();
        snprintf(head, sizeof(head), f, hl, eh, sf, ef);
        std::string all = std::string(head) + pre + html + post;
        UINT cf = RegisterClipboardFormatW(L"HTML Format");
        HGLOBAL hh = cf ? GlobalAlloc(GMEM_MOVEABLE, all.size() + 1) : nullptr;
        if (hh) {
            memcpy(GlobalLock(hh), all.c_str(), all.size() + 1);
            GlobalUnlock(hh);
            SetClipboardData(cf, hh);
        }
    }
    CloseClipboard();
}

// The cells of a range as an HTML table with their look: borders, fills, type, alignment, merged cells.
std::string rangeHtml(const Workbook& wb, const Sheet& sh, const sheet::Range& rg, char dec) {
    if ((long long)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1) > 20000) return {};
    auto hex = [](int64_t c) { char b[10]; snprintf(b, sizeof(b), "#%06X", (unsigned)(c & 0xFFFFFF)); return std::string(b); };
    auto side = [&](const sheet::Side& s) {
        if (!s.on()) return std::string("none");
        int pat = sheet::borderPattern(s.kind), px = sheet::borderPx(s.kind);
        const char* wd = pat == 1 ? "2.25pt" : px == 3 ? "2.25pt" : px == 2 ? "1.5pt" : ".75pt";
        static const char* kinds[] = {"solid", "double", "dashed", "dotted"};
        return std::string(wd) + " " + kinds[pat] + " " + hex(s.color >= 0 ? s.color : 0);
    };
    auto esc = [](const std::string& t) {
        std::string o;
        for (char ch : t) {
            if (ch == '&') o += "&amp;"; else if (ch == '<') o += "&lt;"; else if (ch == '>') o += "&gt;"; else if (ch == '\n') o += "<br>"; else o += ch;
        }
        return o;
    };
    std::string o = "<table style=\"border-collapse:collapse\">\n";
    for (int r = rg.r0; r <= rg.r1; ++r) {
        o += "<tr>";
        for (int c = rg.c0; c <= rg.c1; ++c) {
            const sheet::Range* m = sh.mergeAt(r, c);
            if (m && (m->r0 != r || m->c0 != c) && m->r0 >= rg.r0 && m->c0 >= rg.c0) continue;   // covered by its first cell
            const Cell* cell = sh.at(r, c);
            const Style& st = wb.styles[cell ? cell->style : 0];
            // of a merged block the right and bottom lines come from its last cells
            sheet::Side bR = st.bR, bB = st.bB;
            int cs = 1, rs = 1;
            if (m && m->r0 == r && m->c0 == c) {
                cs = std::min(m->c1, rg.c1) - c + 1;
                rs = std::min(m->r1, rg.r1) - r + 1;
                if (const Cell* q = sh.at(m->r0, m->c1)) bR = wb.styles[q->style].bR;
                if (const Cell* q = sh.at(m->r1, m->c0)) bB = wb.styles[q->style].bB;
            }
            o += "<td style=\"border-top:" + side(st.bT) + ";border-left:" + side(st.bL) + ";border-bottom:" + side(bB) + ";border-right:" + side(bR) + ";padding:1pt 3pt";
            if (st.fill >= 0) o += ";background:" + hex(st.fill);
            int align = st.align;
            if (align == 0 && cell) align = cell->type == VType::Num ? 3 : cell->type == VType::Bool || cell->type == VType::Err ? 2 : 1;
            if (align == 2) o += ";text-align:center"; else if (align == 3) o += ";text-align:right";
            if (st.bold) o += ";font-weight:bold";
            if (st.italic) o += ";font-style:italic";
            if (st.underline) o += ";text-decoration:underline";
            if (st.color >= 0) o += ";color:" + hex(st.color);
            if (st.size > 0) { char b[24]; snprintf(b, sizeof(b), ";font-size:%.4gpt", st.size); o += b; }
            o += "\"";
            if (cs > 1) o += " colspan=\"" + std::to_string(cs) + "\"";
            if (rs > 1) o += " rowspan=\"" + std::to_string(rs) + "\"";
            o += ">" + (cell ? esc(sheet::display(wb, *cell, dec)) : std::string()) + "</td>";
        }
        o += "</tr>\n";
    }
    return o + "</table>";
}
std::wstring clipboardText(HWND hwnd) {
    std::wstring out;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(hwnd)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        auto* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) out = p;
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

// tab-separated text, quoted the way Excel does it
std::vector<std::vector<std::wstring>> parseTsv(const std::wstring& s) {
    std::vector<std::vector<std::wstring>> rows(1);
    std::wstring f;
    bool inQ = false;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t ch = s[i];
        if (inQ) {
            if (ch == L'"') {
                if (i + 1 < s.size() && s[i + 1] == L'"') { f += L'"'; ++i; }
                else inQ = false;
            } else f += ch;
            continue;
        }
        if (ch == L'"' && f.empty()) { inQ = true; continue; }
        if (ch == L'\t') { rows.back().push_back(f); f.clear(); continue; }
        if (ch == L'\r') continue;
        if (ch == L'\n') { rows.back().push_back(f); f.clear(); rows.emplace_back(); continue; }
        f += ch;
    }
    if (!f.empty() || !rows.back().empty()) rows.back().push_back(f);
    if (rows.back().empty()) rows.pop_back();
    return rows;
}

}  // namespace

// ---------------------------------------------------------------- documents

static void sheetChanged(App& a, OpenDoc& d) {
    d.dirtyFile = true;
    d.snapshotPending = true;
    d.lastChange = GetTickCount64() / 1000.0;
    (void)a;
}

// every change goes through here: a copy of the book before it becomes the undo step
static void mutate(App& a, OpenDoc& d, const std::function<void(Workbook&)>& fn) {
    SheetState& s = *d.sheetUi;
    s.undo.push_back(std::make_shared<Workbook>(*d.book));
    s.redo.clear();
    // keep the copies within reason: about four million cells in all
    size_t cells = 0;
    for (auto& sh : d.book->sheets) cells += sh.cells.size();
    size_t keep = std::clamp<size_t>(cells ? 4000000 / std::max<size_t>(cells, 1) : 100, 2, 100);
    while (s.undo.size() > keep) s.undo.erase(s.undo.begin());
    fn(*d.book);
    d.book->recalc();
    sheetChanged(a, d);
}

static Workbook blankBook() {
    Workbook wb;
    Sheet sh;
    sh.name = toUtf8(tr(S::SheetName)) + "1";
    wb.sheets.push_back(sh);
    return wb;
}

static OpenDoc* addSheetDoc(App& a, std::shared_ptr<Workbook> book, const std::wstring& title) {
    OpenDoc* d = a.newDocument(doc::Document{}, title);
    d->book = std::move(book);
    d->sheetUi = std::make_shared<SheetState>();
    d->view.readOnly = true;
    return d;
}

void App::newSheet() {
    OpenDoc* d = addSheetDoc(*this, std::make_shared<Workbook>(blankBook()), tr(S::SheetUntitled));
    d->format = fmt::Format::Xlsx;
    d->dirtyFile = false;
}

static bool loadBook(App& a, const Bytes& data, fmt::Format f, const std::wstring& path, Workbook& wb) {
    sheet::LoadResult r = f == fmt::Format::Csv ? sheet::readCsv(data, wb, toUtf8(lower(path.substr(path.rfind(L'.') + 1)))) : sheet::readXlsx(data, wb);
    if (r.ok) return true;
    if (r.error == "encrypted") a.showToast(tr(S::OpenEncrypted), true);
    else if (r.error == "oldxls") a.showToast(tr(S::SheetOldXls), true);
    else if (r.error == "toolarge") a.showToast(tr(S::SheetTooLarge), true);
    else a.showToast(tr(S::OpenFailed), true);
    return false;
}

void App::openSheet(const std::wstring& path, const Bytes& data, fmt::Format f) {
    auto book = std::make_shared<Workbook>();
    if (!loadBook(*this, data, f, path, *book)) return;
    if (f == fmt::Format::Csv && book->sheets.size() == 1) {
        std::wstring n = fileNameOf(path);
        size_t dot = n.rfind(L'.');
        book->sheets[0].name = toUtf8(dot == std::wstring::npos ? n : n.substr(0, dot)).substr(0, 31);
    }
    lib.addRecent(path);
    recentDirty_ = true;
    OpenDoc* d = addSheetDoc(*this, book, fileNameOf(path));
    d->path = path;
    d->format = f;
    d->encoding = book->csvEncoding;
    d->dirtyFile = false;
    d->sheetUi->lastSheet = book->active;
    if (!book->lost.empty()) {
        std::wstring list;
        for (auto& k : book->lost) {
            S s = k == "charts" ? S::SheetLostCharts : k == "macros" ? S::SheetLostMacros : k == "pivots" ? S::SheetLostPivots : k == "pictures" ? S::SheetLostPictures
                : k == "condformats" ? S::SheetLostCond : k == "validation" ? S::SheetLostValid : S::SheetLostComments;
            if (!list.empty()) list += L", ";
            list += tr(s);
        }
        showToast(trf(S::SheetLostText, list));
    }
}

// the book is kept in the session as an XLSX blob, so unsaved work survives a crash or a restart (ADR-0017)
static const char* kBlobMime = "application/x-scrolls-sheet";

void App::sheetToSession(OpenDoc& d) {
    if (!d.book) return;
    doc::Media m;
    m.mime = kBlobMime;
    m.data = sheet::writeXlsx(*d.book);
    d.doc.media.clear();
    d.doc.media[1] = m;
    session.replaceMedia(d.id, 1, m);
}

bool App::restoreSheet(OpenDoc& d) {
    auto book = std::make_shared<Workbook>();
    auto it = d.doc.media.find(1);
    bool fromBlob = d.dirtyFile && it != d.doc.media.end() && it->second.mime == kBlobMime;
    Bytes file;
    bool haveFile = !d.path.empty() && editor::readFileBytes(d.path, file);
    if (fromBlob) {
        if (!sheet::readXlsx(it->second.data, *book).ok) fromBlob = false;
        else if (d.format == fmt::Format::Csv && haveFile) {
            // separator and encoding come from the file
            Workbook probe;
            if (sheet::readCsv(file, probe, "csv").ok) { book->csvDelimiter = probe.csvDelimiter; book->csvDecimalComma = probe.csvDecimalComma; book->csvEncoding = probe.csvEncoding; }
        }
    }
    if (!fromBlob) {
        if (!haveFile) return false;
        if (!loadBook(*this, file, d.format, d.path, *book)) return false;
        d.dirtyFile = false;
    }
    d.book = book;
    d.sheetUi = std::make_shared<SheetState>();
    d.view.readOnly = true;
    return true;
}

static bool writeBook(App& a, OpenDoc& d, fmt::Format f, const std::wstring& path) {
    Bytes data = f == fmt::Format::Csv ? sheet::writeCsv(*d.book, d.book->active) : sheet::writeXlsx(*d.book);
    if (data.empty() && f != fmt::Format::Csv) return false;
    if (!a.writeFile(path, data)) return false;
    d.path = path;
    d.format = f;
    d.title = fileNameOf(path);
    d.dirtyFile = false;
    d.snapshotPending = true;
    a.lib.addRecent(path);
    return true;
}

bool App::saveSheet(OpenDoc& d, bool saveAs, bool confirmed) {
    fmt::Format f = d.format == fmt::Format::Csv ? fmt::Format::Csv : fmt::Format::Xlsx;
    std::wstring path = d.path;
    if (saveAs || path.empty()) {
        path = pickSheetSave(d.path.empty() ? d.title : fileNameOf(d.path), f);
        if (path.empty()) return false;
        confirmed = confirmed || lstrcmpiW(path.c_str(), d.path.c_str()) != 0;
    }
    OpenDoc* p = &d;
    if (!confirmed && f == fmt::Format::Xlsx && !d.book->lost.empty() && lstrcmpiW(path.c_str(), d.path.c_str()) == 0) {
        std::wstring list;
        for (auto& k : d.book->lost) {
            S s = k == "charts" ? S::SheetLostCharts : k == "macros" ? S::SheetLostMacros : k == "pivots" ? S::SheetLostPivots : k == "pictures" ? S::SheetLostPictures
                : k == "condformats" ? S::SheetLostCond : k == "validation" ? S::SheetLostValid : S::SheetLostComments;
            if (!list.empty()) list += L", ";
            list += tr(s);
        }
        showDialog(makeSheetLostDialog(*this, d, list));
        return false;
    }
    bool plain = d.book->sheets.size() == 1 && d.book->sheets[0].merges.empty();
    if (plain) for (auto& [k, c] : d.book->sheets[0].cells) if (c.style || !c.formula.empty()) { plain = false; break; }
    if (!confirmed && f == fmt::Format::Csv && !plain) {
        showDialog(makeSheetCsvDialog(*this, d, path));
        return false;
    }
    if (!writeBook(*this, d, f, path)) { showToast(tr(S::SaveFailed), true); return false; }
    recentDirty_ = true;
    if (f == fmt::Format::Xlsx) p->book->lost.clear();   // what was lost is gone from this file now
    showToast(trf(S::Saved, fileNameOf(path)));
    return true;
}

std::wstring App::pickSheetSave(const std::wstring& defName, fmt::Format& f) {
    std::vector<fmt::Format> fmts = {fmt::Format::Xlsx, fmt::Format::Csv};
    std::vector<std::wstring> names = {tr(S::FilterXlsx), tr(S::FilterCsv)}, pats = {L"*.xlsx", L"*.csv"};
    COMDLG_FILTERSPEC spec[2] = {{names[0].c_str(), pats[0].c_str()}, {names[1].c_str(), pats[1].c_str()}};
    IFileSaveDialog* dlg = nullptr;
    std::wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return out;
    dlg->SetFileTypes(2, spec);
    UINT idx = f == fmt::Format::Csv ? 2 : 1;
    dlg->SetFileTypeIndex(idx);
    dlg->SetDefaultExtension(idx == 2 ? L"csv" : L"xlsx");
    std::wstring base = defName;
    size_t dot = base.rfind(L'.');
    if (dot != std::wstring::npos && base.size() - dot <= 6) base.resize(dot);
    dlg->SetFileName(base.c_str());
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(dlg->Show(hwnd))) {
        UINT chosen = 1;
        dlg->GetFileTypeIndex(&chosen);
        f = chosen == 2 ? fmt::Format::Csv : fmt::Format::Xlsx;
        IShellItem* it = nullptr;
        if (SUCCEEDED(dlg->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); }
            it->Release();
        }
    }
    dlg->Release();
    return out;
}

// ---------------------------------------------------------------- dialogs

namespace {

struct SheetChoice : Dialog {
    std::wstring title, text;
    std::vector<std::pair<std::wstring, std::function<void()>>> buttons;
    float width() const override { return 540; }
    float height(App& a) const override { return 120 + a.gfx.wrappedHeight(text, Font::Body, 484) + 60; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        a.gfx.text(title, {r.x + 28, r.y + 22, r.w - 56, 28}, Font::Subtitle, snow1);
        float h = a.gfx.wrappedHeight(text, Font::Body, r.w - 56);
        a.gfx.textWrapped(text, {r.x + 28, r.y + 62, r.w - 56, h + 4}, Font::Body, snow2);
        float x = r.r() - 28, by = r.b() - 24 - theme::buttonH;
        for (size_t i = buttons.size(); i-- > 0;) {
            float bw = buttonWidth(c, buttons[i].first);
            x -= bw;
            if (button(c, makeId("sheet-choice", (Id)i + 1), {x, by, bw, theme::buttonH}, buttons[i].first, i + 1 == buttons.size() ? Btn::Primary : Btn::Secondary)) {
                done = true;
                if (buttons[i].second) buttons[i].second();
                return;
            }
            x -= 10;
        }
    }
};

}  // namespace

std::unique_ptr<Dialog> makeSheetLostDialog(App& a, OpenDoc& d, const std::wstring& list) {
    auto dlg = std::make_unique<SheetChoice>();
    dlg->title = tr(S::SheetLostTitle);
    dlg->text = trf(S::SheetLostText, list);
    OpenDoc* p = &d;
    dlg->buttons.push_back({tr(S::Cancel), nullptr});
    dlg->buttons.push_back({tr(S::SheetOverwrite), [&a, p] { a.later([&a, p] { a.saveSheet(*p, false, true); }); }});
    dlg->buttons.push_back({tr(S::SheetSaveCopy), [&a, p] { a.later([&a, p] { a.saveSheet(*p, true, false); }); }});
    return dlg;
}

std::unique_ptr<Dialog> makeSheetCsvDialog(App& a, OpenDoc& d, const std::wstring& path) {
    auto dlg = std::make_unique<SheetChoice>();
    dlg->title = tr(S::SheetCsvTitle);
    dlg->text = tr(S::SheetCsvText);
    OpenDoc* p = &d;
    dlg->buttons.push_back({tr(S::Cancel), nullptr});
    dlg->buttons.push_back({tr(S::SheetSaveCsv), [&a, p, path] {
        a.later([&a, p, path] {
            if (writeBook(a, *p, fmt::Format::Csv, path)) a.showToast(trf(S::Saved, fileNameOf(path)));
            else a.showToast(tr(S::SaveFailed), true);
        });
    }});
    dlg->buttons.push_back({tr(S::SheetSaveXlsx), [&a, p] {
        a.later([&a, p] {
            p->format = fmt::Format::Xlsx;
            a.saveSheet(*p, true, false);
        });
    }});
    return dlg;
}

// ---------------------------------------------------------------- editing helpers

namespace {

enum SheetCmd {
    SCNone = 0, SCInsRowAbove = 1, SCInsRowBelow, SCInsColLeft, SCInsColRight, SCDelRows, SCDelCols, SCClear, SCMerge, SCUnmerge, SCWrap,
    SCFreeze, SCUnfreeze, SCAutoFit, SCCut, SCCopy, SCPaste, SCAddSheet, SCRenameSheet, SCDeleteSheet,
};

Sheet& cur(OpenDoc& d) {
    Workbook& wb = *d.book;
    wb.active = std::clamp(wb.active, 0, (int)wb.sheets.size() - 1);
    return wb.sheets[(size_t)wb.active];
}

void setStyle(App& a, OpenDoc& d, const std::function<void(Style&)>& fn) {
    SheetState& s = *d.sheetUi;
    sheet::Range rg = selRange(s);
    long long n = (long long)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1);
    if (n > 2000000) return;
    mutate(a, d, [&](Workbook& wb) {
        Sheet& sh = wb.sheets[(size_t)wb.active];
        std::map<uint16_t, uint16_t> mapped;
        for (int r = rg.r0; r <= rg.r1; ++r)
            for (int c = rg.c0; c <= rg.c1; ++c) {
                Cell& cell = sh.ref(r, c);
                auto it = mapped.find(cell.style);
                if (it == mapped.end()) {
                    Style st = wb.styles[cell.style];
                    fn(st);
                    it = mapped.emplace(cell.style, wb.styleId(st)).first;
                }
                cell.style = it->second;
            }
    });
}

// Borders of the selected cells (ADR-0028): 0 all thin, 1 outside thin, 2 a bold frame outside, 3 a bold line
// below, 4 a double line below, 5 none (the neighbours give up the sides they share with the selection).
void setBorders(App& a, OpenDoc& d, int mode) {
    SheetState& s = *d.sheetUi;
    sheet::Range rg = selRange(s);
    {
        // a whole row or column: as far as the sheet is used, and a little more
        const Sheet& sh0 = cur(d);
        rg.r1 = std::min(rg.r1, std::max(rg.r0, std::max(sh0.usedRows(), 200) - 1));
        rg.c1 = std::min(rg.c1, std::max(rg.c0, std::max(sh0.usedCols(), 26) - 1));
    }
    if ((long long)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1) > 500000) return;
    const sheet::Side thin{1, -1}, medium{2, -1}, dbl{4, -1}, none{};
    mutate(a, d, [&](Workbook& wb) {
        Sheet& sh = wb.sheets[(size_t)wb.active];
        std::map<std::pair<uint16_t, int>, uint16_t> mapped;   // (style, position in the range) -> new style
        auto restyle = [&](Cell& cell, int pos, const std::function<void(Style&)>& fn) {
            auto key = std::make_pair(cell.style, pos);
            auto it = mapped.find(key);
            if (it == mapped.end()) {
                Style st = wb.styles[cell.style];
                fn(st);
                it = mapped.emplace(key, wb.styleId(st)).first;
            }
            cell.style = it->second;
        };
        for (int r = rg.r0; r <= rg.r1; ++r)
            for (int c = rg.c0; c <= rg.c1; ++c) {
                bool top = r == rg.r0, bottom = r == rg.r1, left = c == rg.c0, right = c == rg.c1;
                if (mode >= 1 && mode <= 4 && !top && !bottom && !left && !right) continue;
                if ((mode == 3 || mode == 4) && !bottom) continue;
                if (mode == 5 && !sh.at(r, c)) continue;
                int pos = (top ? 1 : 0) | (bottom ? 2 : 0) | (left ? 4 : 0) | (right ? 8 : 0);
                restyle(sh.ref(r, c), pos, [&](Style& st) {
                    switch (mode) {
                        case 0: st.bL = st.bR = st.bT = st.bB = thin; break;
                        case 1: case 2: {
                            sheet::Side l = mode == 1 ? thin : medium;
                            if (top) st.bT = l;
                            if (bottom) st.bB = l;
                            if (left) st.bL = l;
                            if (right) st.bR = l;
                            break;
                        }
                        case 3: st.bB = medium; break;
                        case 4: st.bB = dbl; break;
                        default: st.bL = st.bR = st.bT = st.bB = none; break;
                    }
                });
            }
        if (mode == 5) {
            auto clear = [&](int r, int c, int which) {
                if (r < 0 || c < 0 || r >= sheet::kMaxRows || c >= sheet::kMaxCols) return;
                auto it = sh.cells.find(sheet::key(r, c));
                if (it == sh.cells.end() || !wb.styles[it->second.style].anyBorder()) return;
                restyle(it->second, 16 + which, [&](Style& st) { (which == 0 ? st.bB : which == 1 ? st.bT : which == 2 ? st.bR : st.bL) = none; });
            };
            for (int c = rg.c0; c <= rg.c1; ++c) { clear(rg.r0 - 1, c, 0); clear(rg.r1 + 1, c, 1); }
            for (int r = rg.r0; r <= rg.r1; ++r) { clear(r, rg.c0 - 1, 2); clear(r, rg.c1 + 1, 3); }
        }
    });
}

const Style& activeStyle(OpenDoc& d) {
    const Cell* c = cur(d).at(d.sheetUi->r, d.sheetUi->c);
    return d.book->styles[c ? c->style : 0];
}

void commitEdit(App& a, OpenDoc& d) {
    SheetState& s = *d.sheetUi;
    if (!s.editing) return;
    s.editing = false;
    if (s.editSheet != d.book->active || s.editSheet >= (int)d.book->sheets.size()) return;
    std::string in = toUtf8(s.edit);
    const Cell* old = cur(d).at(s.editR, s.editC);
    std::string before = old ? sheet::editText(*d.book, *old, decimalChar()) : "";
    if (in == before) return;
    int r = s.editR, c = s.editC;
    mutate(a, d, [&](Workbook& wb) {
        Sheet& sh = wb.sheets[(size_t)wb.active];
        if (in.empty()) {
            auto it = sh.cells.find(sheet::key(r, c));
            if (it != sh.cells.end()) {
                if (it->second.style) { uint16_t st = it->second.style; it->second = Cell{}; it->second.style = st; }
                else sh.cells.erase(it);
            }
            return;
        }
        Cell& cell = sh.ref(r, c);
        int f = sheet::parseInput(in, cell, decimalChar() == ',');
        if (f > 0) {
            Style st = wb.styles[cell.style];
            if (st.numFmt == 0 && st.fmtCode.empty()) { st.numFmt = f; cell.style = wb.styleId(st); }
        }
        // a typed formula with a function we do not know shows #NAME?, never a stale value
        cell.keepCached = false;
    });
}

void startEdit(OpenDoc& d, Ctx& ctx, const std::wstring& initial, bool replace, bool inCell) {
    SheetState& s = *d.sheetUi;
    s.editing = true;
    s.editR = s.r;
    s.editC = s.c;
    s.editSheet = d.book->active;
    s.editInCell = inCell;
    if (replace) s.edit = initial;
    else {
        const Cell* c = cur(d).at(s.r, s.c);
        s.edit = c ? w(sheet::editText(*d.book, *c, decimalChar())) : L"";
    }
    ctx.requestFocus(makeId(inCell ? "sheet-cell-edit" : "sheet-bar"));
}

void clearRange(App& a, OpenDoc& d, const sheet::Range& rg) {
    mutate(a, d, [&](Workbook& wb) {
        Sheet& sh = wb.sheets[(size_t)wb.active];
        for (int r = rg.r0; r <= std::min(rg.r1, sh.usedRows() - 1); ++r) {
            auto it = sh.cells.lower_bound(sheet::key(r, rg.c0));
            while (it != sh.cells.end() && it->first <= sheet::key(r, rg.c1)) {
                if (it->second.style) { uint16_t st = it->second.style; it->second = Cell{}; it->second.style = st; ++it; }
                else it = sh.cells.erase(it);
            }
        }
    });
}

void copySel(App& a, OpenDoc& d, bool cut) {
    SheetState& s = *d.sheetUi;
    sheet::Range rg = selRange(s);
    Sheet& sh = cur(d);
    rg.r1 = std::min(rg.r1, std::max(rg.r0, sh.usedRows() - 1));
    rg.c1 = std::min(rg.c1, std::max(rg.c0, sh.usedCols() - 1));
    if ((long long)(rg.r1 - rg.r0 + 1) * (rg.c1 - rg.c0 + 1) > 1000000) { a.showToast(tr(S::SheetPasteTooBig), true); return; }
    s.clip.clear();
    std::wstring text;
    char dec = decimalChar();
    for (int r = rg.r0; r <= rg.r1; ++r) {
        std::vector<Cell> row;
        for (int c = rg.c0; c <= rg.c1; ++c) {
            const Cell* cell = sh.at(r, c);
            row.push_back(cell ? *cell : Cell{});
            if (c > rg.c0) text += L'\t';
            if (cell) {
                std::wstring v = w(sheet::display(*d.book, *cell, dec));
                if (v.find_first_of(L"\t\n\"") != std::wstring::npos) {
                    std::wstring q = L"\"";
                    for (wchar_t ch : v) { if (ch == L'"') q += L'"'; q += ch; }
                    v = q + L"\"";
                }
                text += v;
            }
        }
        s.clip.push_back(std::move(row));
        text += L"\r\n";
    }
    s.clipR = rg.r0;
    s.clipC = rg.c0;
    s.clipText = text;
    clipboardSetText(a.hwnd, text, rangeHtml(*d.book, sh, rg, dec));
    if (cut) clearRange(a, d, rg);
}

void paste(App& a, OpenDoc& d) {
    SheetState& s = *d.sheetUi;
    std::wstring text = clipboardText(a.hwnd);
    if (text.empty()) return;
    int r0 = std::min(s.r, s.ar), c0 = std::min(s.c, s.ac);
    if (text == s.clipText && !s.clip.empty()) {
        // our own copy: formulas move with the cells, styles come along
        int dr = r0 - s.clipR, dc = c0 - s.clipC;
        mutate(a, d, [&](Workbook& wb) {
            Sheet& sh = wb.sheets[(size_t)wb.active];
            for (size_t i = 0; i < s.clip.size(); ++i)
                for (size_t j = 0; j < s.clip[i].size(); ++j) {
                    int r = r0 + (int)i, c = c0 + (int)j;
                    if (r >= sheet::kMaxRows || c >= sheet::kMaxCols) continue;
                    Cell cell = s.clip[i][j];
                    if (!cell.formula.empty()) { cell.formula = sheet::shiftFormula(cell.formula, dr, dc); cell.keepCached = false; }
                    if (cell.type == VType::Empty && cell.style == 0 && cell.formula.empty()) sh.cells.erase(sheet::key(r, c));
                    else sh.cells[sheet::key(r, c)] = cell;
                }
        });
        s.ar = r0;
        s.ac = c0;
        s.r = std::min(sheet::kMaxRows - 1, r0 + (int)s.clip.size() - 1);
        s.c = std::min(sheet::kMaxCols - 1, c0 + (int)s.clip[0].size() - 1);
        return;
    }
    auto rows = parseTsv(text);
    size_t total = 0;
    for (auto& rw : rows) total += rw.size();
    if (total > 1000000) { a.showToast(tr(S::SheetPasteTooBig), true); return; }
    bool dc = decimalChar() == ',';
    mutate(a, d, [&](Workbook& wb) {
        Sheet& sh = wb.sheets[(size_t)wb.active];
        for (size_t i = 0; i < rows.size(); ++i)
            for (size_t j = 0; j < rows[i].size(); ++j) {
                int r = r0 + (int)i, c = c0 + (int)j;
                if (r >= sheet::kMaxRows || c >= sheet::kMaxCols) continue;
                if (rows[i][j].empty()) {
                    auto it = sh.cells.find(sheet::key(r, c));
                    if (it != sh.cells.end()) { uint16_t st = it->second.style; it->second = Cell{}; it->second.style = st; }
                    continue;
                }
                Cell& cell = sh.ref(r, c);
                int f = sheet::parseInput(toUtf8(rows[i][j]), cell, dc);
                if (f > 0) { Style st = wb.styles[cell.style]; st.numFmt = f; cell.style = wb.styleId(st); }
            }
    });
    s.ar = r0;
    s.ac = c0;
    s.r = std::min(sheet::kMaxRows - 1, r0 + (int)rows.size() - 1);
    s.c = std::min(sheet::kMaxCols - 1, c0 + (int)(rows.empty() ? 1 : rows[0].size()) - 1);
}

void autoFit(App& a, OpenDoc& d, int col) {
    Sheet& sh = cur(d);
    float best = 0;
    char dec = decimalChar();
    for (auto& [k, cell] : sh.cells) {
        if (sheet::keyCol(k) != col || sh.mergeAt(sheet::keyRow(k), col)) continue;
        std::wstring t = w(sheet::display(*d.book, cell, dec));
        if (t.empty()) continue;
        const Style& st = d.book->styles[cell.style];
        IDWriteTextFormat* f = cellText().format(fontOf(st), fontPx(st, 1), st.bold, st.italic);
        if (!f) continue;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
        if (FAILED(editor::fonts().factory()->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, 4000, 100, &l))) continue;
        DWRITE_TEXT_METRICS m{};
        l->GetMetrics(&m);
        best = std::max(best, m.widthIncludingTrailingWhitespace);
    }
    float chars = best <= 0 ? sh.defColW : std::min(120.0f, (best + 10) / 7.0f);
    mutate(a, d, [&](Workbook& wb) { wb.sheets[(size_t)wb.active].colW[col] = chars; });
}

std::vector<MenuItem> gridMenu(OpenDoc& d) {
    auto it = [](S s, int cmd, Icon icon = Icon::None, const wchar_t* hint = nullptr) {
        MenuItem m;
        m.text = tr(s);
        m.cmd = cmd;
        m.icon = icon;
        if (hint) m.hint = hint;
        return m;
    };
    std::vector<MenuItem> v;
    v.push_back(it(S::CmdCut, SCCut, Icon::None, L"Ctrl+X"));
    v.push_back(it(S::CmdCopy, SCCopy, Icon::Copy, L"Ctrl+C"));
    v.push_back(it(S::CmdPaste, SCPaste, Icon::None, L"Ctrl+V"));
    v.push_back(MenuItem::sep());
    v.push_back(it(S::SheetInsRowAbove, SCInsRowAbove, Icon::ArrowUp));
    v.push_back(it(S::SheetInsRowBelow, SCInsRowBelow, Icon::ArrowDown));
    v.push_back(it(S::SheetInsColLeft, SCInsColLeft, Icon::ArrowLeft));
    v.push_back(it(S::SheetInsColRight, SCInsColRight, Icon::ArrowRight));
    v.push_back(it(S::SheetDelRows, SCDelRows, Icon::Trash));
    v.push_back(it(S::SheetDelCols, SCDelCols, Icon::Trash));
    v.push_back(it(S::SheetClear, SCClear, Icon::Close, L"Delete"));
    v.push_back(MenuItem::sep());
    sheet::Range rg = selRange(*d.sheetUi);
    bool merged = false;
    for (auto& m : cur(d).merges) if (m.r0 <= rg.r1 && m.r1 >= rg.r0 && m.c0 <= rg.c1 && m.c1 >= rg.c0) merged = true;
    v.push_back(merged ? it(S::SheetUnmerge, SCUnmerge, Icon::Columns) : it(S::SheetMerge, SCMerge, Icon::Columns));
    v.push_back(it(S::SheetAutoFit, SCAutoFit, Icon::Resize));
    Sheet& sh = cur(d);
    v.push_back(sh.freezeRows || sh.freezeCols ? it(S::SheetUnfreeze, SCUnfreeze, Icon::Unlock) : it(S::SheetFreeze, SCFreeze, Icon::Lock));
    return v;
}

void scrollIntoView(OpenDoc& d, float viewW, float viewH) {
    SheetState& s = *d.sheetUi;
    Sheet& sh = cur(d);
    float z = s.zoom;
    float fw = colX(sh, sh.freezeCols) * z, fh = rowY(sh, sh.freezeRows) * z;
    if (s.r >= sh.freezeRows) {
        float y0 = (rowY(sh, s.r) - rowY(sh, sh.freezeRows)) * z, y1 = y0 + rowPx(sh, s.r) * z;
        float vis = viewH - fh;
        if (y0 < s.sy) s.sy = y0;
        else if (y1 > s.sy + vis) s.sy = y1 - vis;
    }
    if (s.c >= sh.freezeCols) {
        float x0 = (colX(sh, s.c) - colX(sh, sh.freezeCols)) * z, x1 = x0 + colPx(sh, s.c) * z;
        float vis = viewW - fw;
        if (x0 < s.sx) s.sx = x0;
        else if (x1 > s.sx + vis) s.sx = x1 - vis;
    }
    s.sx = std::max(0.0f, s.sx);
    s.sy = std::max(0.0f, s.sy);
}

}  // namespace

void App::sheetCommandRun(OpenDoc& d, int cmd) {
    SheetState& s = *d.sheetUi;
    sheet::Range rg = selRange(s);
    int nRows = rg.r1 - rg.r0 + 1, nCols = rg.c1 - rg.c0 + 1;
    bool wholeRows = rg.c0 == 0 && rg.c1 >= sheet::kMaxCols - 1, wholeCols = rg.r0 == 0 && rg.r1 >= sheet::kMaxRows - 1;
    switch (cmd) {
        case SCInsRowAbove: mutate(*this, d, [&](Workbook& wb) { sheet::insertRows(wb, wb.active, rg.r0, wholeRows ? nRows : 1); }); break;
        case SCInsRowBelow: mutate(*this, d, [&](Workbook& wb) { sheet::insertRows(wb, wb.active, rg.r1 + 1, wholeRows ? nRows : 1); }); break;
        case SCInsColLeft: mutate(*this, d, [&](Workbook& wb) { sheet::insertCols(wb, wb.active, rg.c0, wholeCols ? nCols : 1); }); break;
        case SCInsColRight: mutate(*this, d, [&](Workbook& wb) { sheet::insertCols(wb, wb.active, rg.c1 + 1, wholeCols ? nCols : 1); }); break;
        case SCDelRows: mutate(*this, d, [&](Workbook& wb) { sheet::deleteRows(wb, wb.active, rg.r0, std::min(nRows, sheet::kMaxRows - rg.r0)); }); break;
        case SCDelCols: mutate(*this, d, [&](Workbook& wb) { sheet::deleteCols(wb, wb.active, rg.c0, std::min(nCols, sheet::kMaxCols - rg.c0)); }); break;
        case SCClear: clearRange(*this, d, rg); break;
        case SCMerge:
            if (nRows * (long long)nCols > 1 && !wholeRows && !wholeCols)
                mutate(*this, d, [&](Workbook& wb) {
                    Sheet& sh = wb.sheets[(size_t)wb.active];
                    auto& ms = sh.merges;
                    ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const sheet::Range& m) { return m.r0 <= rg.r1 && m.r1 >= rg.r0 && m.c0 <= rg.c1 && m.c1 >= rg.c0; }), ms.end());
                    ms.push_back(rg);
                });
            break;
        case SCUnmerge:
            mutate(*this, d, [&](Workbook& wb) {
                auto& ms = wb.sheets[(size_t)wb.active].merges;
                ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const sheet::Range& m) { return m.r0 <= rg.r1 && m.r1 >= rg.r0 && m.c0 <= rg.c1 && m.c1 >= rg.c0; }), ms.end());
            });
            break;
        case SCWrap: { bool on = !activeStyle(d).wrap; setStyle(*this, d, [on](Style& st) { st.wrap = on; }); break; }
        case SCFreeze: mutate(*this, d, [&](Workbook& wb) { Sheet& sh = wb.sheets[(size_t)wb.active]; sh.freezeRows = std::min(s.r, 200); sh.freezeCols = std::min(s.c, 50); }); s.sx = s.sy = 0; break;
        case SCUnfreeze: mutate(*this, d, [&](Workbook& wb) { Sheet& sh = wb.sheets[(size_t)wb.active]; sh.freezeRows = sh.freezeCols = 0; }); break;
        case SCAutoFit: for (int c = rg.c0; c <= std::min(rg.c1, rg.c0 + 50); ++c) autoFit(*this, d, c); break;
        case SCCut: copySel(*this, d, true); break;
        case SCCopy: copySel(*this, d, false); break;
        case SCPaste: paste(*this, d); break;
        case SCAddSheet:
            mutate(*this, d, [&](Workbook& wb) {
                Sheet sh;
                int n = (int)wb.sheets.size() + 1;
                std::string base = toUtf8(tr(S::SheetName));
                while (wb.sheetIndex(base + std::to_string(n)) >= 0) ++n;
                sh.name = base + std::to_string(n);
                wb.sheets.push_back(sh);
                wb.active = (int)wb.sheets.size() - 1;
            });
            s.r = s.c = s.ar = s.ac = 0;
            s.sx = s.sy = 0;
            break;
        case SCDeleteSheet:
            if (d.book->sheets.size() > 1)
                mutate(*this, d, [&](Workbook& wb) {
                    int i = wb.active;
                    // formulas that pointed there now say #REF!, as in Excel
                    std::string gone = wb.sheets[(size_t)i].name;
                    wb.sheets.erase(wb.sheets.begin() + i);
                    for (auto& sh : wb.sheets)
                        for (auto& [k, c] : sh.cells)
                            if (!c.formula.empty()) c.formula = sheet::adjustFormula(c.formula, sh.name, gone, true, 0, -sheet::kMaxRows);
                    wb.active = std::max(0, i - 1);
                });
            break;
        case SCRenameSheet:
            s.renaming = d.book->active;
            s.renameText = w(cur(d).name);
            ctx.requestFocus(makeId("sheet-rename"));
            break;
    }
    ctx.repaint = true;
}

bool App::sheetCommand(OpenDoc& d, int cmd) {
    SheetState& s = *d.sheetUi;
    switch (cmd) {
        case CmdUndoEdit:
            if (s.editing) return true;
            if (!s.undo.empty()) { s.redo.push_back(std::make_shared<Workbook>(*d.book)); *d.book = *s.undo.back(); s.undo.pop_back(); sheetChanged(*this, d); }
            return true;
        case CmdRedoEdit:
            if (s.editing) return true;
            if (!s.redo.empty()) { s.undo.push_back(std::make_shared<Workbook>(*d.book)); *d.book = *s.redo.back(); s.redo.pop_back(); sheetChanged(*this, d); }
            return true;
        case CmdCutSel: if (!s.editing) sheetCommandRun(d, SCCut); return true;
        case CmdCopySel: if (!s.editing) sheetCommandRun(d, SCCopy); return true;
        case CmdPasteClip: case CmdPastePlainClip: if (!s.editing) sheetCommandRun(d, SCPaste); return true;
        case CmdSelectAllText: if (!s.editing) { s.ar = s.ac = 0; s.r = sheet::kMaxRows - 1; s.c = sheet::kMaxCols - 1; } return true;
        case CmdFmtBold: { bool on = !activeStyle(d).bold; setStyle(*this, d, [on](Style& st) { st.bold = on; }); return true; }
        case CmdFmtItalic: { bool on = !activeStyle(d).italic; setStyle(*this, d, [on](Style& st) { st.italic = on; }); return true; }
        case CmdFmtUnderline: { bool on = !activeStyle(d).underline; setStyle(*this, d, [on](Style& st) { st.underline = on; }); return true; }
        case CmdFmtStrike: { bool on = !activeStyle(d).strike; setStyle(*this, d, [on](Style& st) { st.strike = on; }); return true; }
        case CmdSaveDoc: later([this, p = &d] { saveSheet(*p, false, false); }); return true;
        case CmdSaveAsDoc: later([this, p = &d] { saveSheet(*p, true, false); }); return true;
        case CmdPrintDlg: case CmdExportDlg: showToast(tr(S::SheetNoPrint)); return true;
        // everything else that edits text documents has no meaning here
        case CmdFindDlg: case CmdReplaceDlg: case CmdPasteCleanClip: case CmdInsertTable: case CmdInsertImage: case CmdInsertFacsimile:
        case CmdInsertSeparator: case CmdInsertPageBreak: case CmdInsertHeaderFooter: case CmdFmtParagraph: case CmdFmtPageSetup:
        case CmdInsertSoftHyphen: case CmdInsertNbHyphen: case CmdInsertNbSpace: case CmdViewThemeClassic: case CmdViewThemeCustom:
        case CmdRuleDialog: case CmdCellsDialog:
        case CmdFmtOrientation: case CmdFmtProfiles: case CmdFmtLandscape: case CmdFmtPortrait: case CmdToolCleanText: case CmdToolCleanKeep:
        case CmdToolCleanDlg: case CmdToolListsToDash: case CmdToolProperties: case CmdSaveTemplateDlg: case CmdViewInvisibles:
        case CmdViewFitWidth: case CmdPdfToDoc:
            return true;
        case CmdView100: s.zoom = 1; return true;
        default: return cmd >= CmdStyleBase && cmd < CmdStyleBase + 100;
    }
}

// ---------------------------------------------------------------- drawing

void App::drawSheet(const Rect& area, OpenDoc& d) {
    Gfx& g = gfx;
    SheetState& s = *d.sheetUi;
    Workbook& wb = *d.book;
    if (wb.sheets.empty()) wb = blankBook();
    if (s.lastSheet != wb.active) {
        if (s.lastSheet >= 0) { s.r = s.c = s.ar = s.ac = 0; s.sx = s.sy = 0; }
        s.lastSheet = wb.active;
        if (s.editing) s.editing = false;
    }
    Sheet& sh = cur(d);
    char dec = decimalChar();
    const float tbH = 44, fbH = 36, tabsH = 32;
    Id gridId = makeId("sheet-grid");
    Id cellEditId = makeId("sheet-cell-edit"), barId = makeId("sheet-bar");

    // ---------------- keyboard first, before the fields see the keys
    bool gridFocus = !dialog && !ctx.popupOpen() && (ctx.focus == 0 || ctx.focus == gridId) && s.renaming < 0;
    bool editFocus = s.editing && (ctx.focus == cellEditId || ctx.focus == barId);
    auto moveSel = [&](int dr, int dc, bool extend) {
        // a merged block is one cell
        if (const sheet::Range* m = sh.mergeAt(s.r, s.c)) {
            if (dr > 0) s.r = m->r1;
            if (dc > 0) s.c = m->c1;
        }
        s.r = std::clamp(s.r + dr, 0, sheet::kMaxRows - 1);
        s.c = std::clamp(s.c + dc, 0, sheet::kMaxCols - 1);
        if (const sheet::Range* m = sh.mergeAt(s.r, s.c)) { s.r = m->r0; s.c = m->c0; }
        if (!extend) { s.ar = s.r; s.ac = s.c; }
    };
    auto jump = [&](int dr, int dc) {
        // Ctrl+arrow: to the edge of the data
        int r = s.r, c = s.c;
        auto filled = [&](int rr, int cc) { const Cell* x = sh.at(rr, cc); return x && x->type != VType::Empty; };
        bool startFilled = filled(r, c);
        int nr = r + dr, nc = c + dc;
        bool nextFilled = nr >= 0 && nc >= 0 && filled(nr, nc);
        int limitR = dr > 0 ? std::max(sh.usedRows(), s.r + 1) : 0, limitC = dc > 0 ? std::max(sh.usedCols(), s.c + 1) : 0;
        while (true) {
            nr = r + dr;
            nc = c + dc;
            if (nr < 0 || nc < 0 || nr >= sheet::kMaxRows || nc >= sheet::kMaxCols) break;
            if (dr > 0 && nr > limitR) break;
            if (dc > 0 && nc > limitC) break;
            bool f = filled(nr, nc);
            if (startFilled && nextFilled) { if (!f) break; }
            else if (f) { r = nr; c = nc; break; }
            r = nr;
            c = nc;
        }
        return std::make_pair(r, c);
    };
    float gridW = area.w - kRowHdrW, gridH = area.h - tbH - fbH - tabsH - kColHdrH;
    if (editFocus) {
        bool shift = ctx.in.shift;
        if (ctx.consumeKey(VK_ESCAPE)) { s.editing = false; ctx.focus = gridId; }
        else if (ctx.consumeKey(VK_RETURN)) { commitEdit(*this, d); ctx.focus = gridId; moveSel(shift ? -1 : 1, 0, false); scrollIntoView(d, gridW, gridH); }
        else if (ctx.consumeKey(VK_TAB)) { commitEdit(*this, d); ctx.focus = gridId; moveSel(0, shift ? -1 : 1, false); scrollIntoView(d, gridW, gridH); }
    } else if (gridFocus && !s.editing) {
        std::vector<unsigned> rest;
        bool ctrl = ctx.in.ctrl, shift = ctx.in.shift;
        for (unsigned k : ctx.in.keys) {
            bool used = true;
            switch (k) {
                case VK_UP: if (ctrl) { auto p = jump(-1, 0); s.r = p.first; if (!shift) s.ar = s.r, s.ac = s.c; } else moveSel(-1, 0, shift); break;
                case VK_DOWN: if (ctrl) { auto p = jump(1, 0); s.r = p.first; if (!shift) s.ar = s.r, s.ac = s.c; } else moveSel(1, 0, shift); break;
                case VK_LEFT: if (ctrl) { auto p = jump(0, -1); s.c = p.second; if (!shift) s.ar = s.r, s.ac = s.c; } else moveSel(0, -1, shift); break;
                case VK_RIGHT: if (ctrl) { auto p = jump(0, 1); s.c = p.second; if (!shift) s.ar = s.r, s.ac = s.c; } else moveSel(0, 1, shift); break;
                case VK_RETURN: moveSel(shift ? -1 : 1, 0, false); break;
                case VK_TAB: moveSel(0, shift ? -1 : 1, false); break;
                case VK_HOME: s.c = 0; if (ctrl) s.r = 0; if (!shift) { s.ar = s.r; s.ac = s.c; } break;
                case VK_END: if (ctrl) { s.r = std::max(0, sh.usedRows() - 1); s.c = std::max(0, sh.usedCols() - 1); if (!shift) { s.ar = s.r; s.ac = s.c; } } else used = false; break;
                case VK_NEXT: moveSel(std::max(1, (int)(gridH / (rowPx(sh, 0) * s.zoom + 0.01f)) - 1), 0, shift); break;
                case VK_PRIOR: moveSel(-std::max(1, (int)(gridH / (rowPx(sh, 0) * s.zoom + 0.01f)) - 1), 0, shift); break;
                case VK_DELETE: clearRange(*this, d, selRange(s)); break;
                case VK_BACK: clearRange(*this, d, {s.r, s.c, s.r, s.c}); startEdit(d, ctx, L"", true, true); break;
                case VK_F2: startEdit(d, ctx, L"", false, true); break;
                case 'C': if (ctrl) sheetCommandRun(d, SCCopy); else used = false; break;
                case 'X': if (ctrl) sheetCommandRun(d, SCCut); else used = false; break;
                case 'V': if (ctrl) sheetCommandRun(d, SCPaste); else used = false; break;
                case 'Z': if (ctrl) sheetCommand(d, CmdUndoEdit); else used = false; break;
                case 'Y': if (ctrl) sheetCommand(d, CmdRedoEdit); else used = false; break;
                case 'A': if (ctrl) sheetCommand(d, CmdSelectAllText); else used = false; break;
                case 'B': if (ctrl) sheetCommand(d, CmdFmtBold); else used = false; break;
                case 'I': if (ctrl) sheetCommand(d, CmdFmtItalic); else used = false; break;
                case 'U': if (ctrl) sheetCommand(d, CmdFmtUnderline); else used = false; break;
                case '0': if (ctrl) s.zoom = 1; else used = false; break;
                default: used = false; break;
            }
            if (used && k != VK_DELETE && k != 'C' && k != 'X' && k != 'B' && k != 'I' && k != 'U') scrollIntoView(d, gridW, gridH);
            if (!used) rest.push_back(k);
        }
        ctx.in.keys = rest;
        // typing starts an edit that replaces the cell
        if (!ctrl || ctx.in.alt) {
            std::wstring typed;
            for (wchar_t ch : ctx.in.chars) if (ch >= 32 && ch != 127) typed += ch;
            if (!typed.empty() && !s.editing) {
                startEdit(d, ctx, typed, true, true);
                ctx.in.chars.clear();
                ctx.focus = cellEditId;
                ctx.pendingFocus = 0;
                ctx.edit(cellEditId).caret = ctx.edit(cellEditId).anchor = (int)s.edit.size();
            }
        }
    }

    // ---------------- toolbar
    Rect tb{area.x, area.y, area.w, tbH};
    g.fill(tb, night1);
    g.line(tb.x, tb.b() - 0.5f, tb.r(), tb.b() - 0.5f, hairline);
    float x = tb.x + 10, cy = tb.cy();
    auto ib = [&](const char* key, Icon icon, bool selected, const std::wstring& tipText) -> bool {
        Rect r{x, cy - 15, 30, 30};
        bool clicked = iconButton(ctx, makeId(key), r, icon, selected ? look.accent : snow2, selected, 16);
        ctx.tooltip(r, tipText);
        x += 32;
        return clicked;
    };
    auto drawn = [&](const char* key, bool selected, const std::wstring& tipText, const std::function<void(const Rect&, Color)>& paint) -> bool {
        Rect r{x, cy - 15, 30, 30};
        bool clicked = hoverArea(ctx, makeId(key), r, radiusS, night3, selected, night3);
        paint(r, selected ? look.accent : snow2);
        ctx.tooltip(r, tipText);
        x += 32;
        return clicked;
    };
    auto divider = [&]() { g.line(x + 3, cy - 12, x + 3, cy + 12, hairlineStrong); x += 10; };
    const Style& ast = activeStyle(d);
    if (ib("stb-save", Icon::Download, false, tr(S::CmdSave) + std::wstring(L"   Ctrl+S"))) runCommand(CmdSaveDoc);
    if (ib("stb-undo", Icon::Return, false, tr(S::Undo) + std::wstring(L"   Ctrl+Z"))) sheetCommand(d, CmdUndoEdit);
    if (ib("stb-redo", Icon::Repeat, false, tr(S::CmdRedo) + std::wstring(L"   Ctrl+Y"))) sheetCommand(d, CmdRedoEdit);
    divider();
    if (drawn("stb-b", ast.bold, tr(S::CmdBold) + std::wstring(L"   Ctrl+B"), [&](const Rect& r, Color c) { g.text(L"B", r, Font::Subtitle, c, Align::Center); }))
        sheetCommand(d, CmdFmtBold);
    if (drawn("stb-i", ast.italic, tr(S::CmdItalic) + std::wstring(L"   Ctrl+I"), [&](const Rect& r, Color c) {
            g.line(r.cx() + 2.5f, r.y + 8, r.cx() - 2.5f, r.b() - 8, c, 1.8f);
            g.line(r.cx() - 0.5f, r.y + 8, r.cx() + 5.5f, r.y + 8, c, 1.5f);
            g.line(r.cx() - 5.5f, r.b() - 8, r.cx() + 0.5f, r.b() - 8, c, 1.5f);
        }))
        sheetCommand(d, CmdFmtItalic);
    if (drawn("stb-u", ast.underline, tr(S::CmdUnderline) + std::wstring(L"   Ctrl+U"), [&](const Rect& r, Color c) {
            g.text(L"U", {r.x, r.y - 2, r.w, r.h}, Font::BodyStrong, c, Align::Center);
            g.line(r.cx() - 5, r.b() - 8, r.cx() + 5, r.b() - 8, c, 1.4f);
        }))
        sheetCommand(d, CmdFmtUnderline);
    divider();
    auto alignGlyph = [&](const Rect& r, int kind, Color c) {
        float x0 = r.x + 8, ww = r.w - 16;
        float ws[4] = {ww, ww * 0.62f, ww, ww * 0.62f};
        for (int i = 0; i < 4; ++i) {
            float y = r.y + 9 + i * (r.h - 18) / 3;
            float lx = kind == 2 ? x0 + (ww - ws[i]) / 2 : kind == 3 ? x0 + ww - ws[i] : x0;
            g.line(lx, y, lx + ws[i], y, c, 1.5f);
        }
    };
    for (int k = 1; k <= 3; ++k) {
        S tipS = k == 1 ? S::SheetAlignLeft : k == 2 ? S::SheetAlignCenter : S::SheetAlignRight;
        if (drawn(k == 1 ? "stb-al" : k == 2 ? "stb-ac" : "stb-ar", ast.align == k, tr(tipS), [&](const Rect& r, Color c) { alignGlyph(r, k, c); })) {
            int8_t v = ast.align == k ? 0 : (int8_t)k;
            setStyle(*this, d, [v](Style& st) { st.align = v; });
        }
    }
    if (drawn("stb-wrap", ast.wrap, tr(S::TipSheetWrap), [&](const Rect& r, Color c) {
            g.line(r.x + 8, r.y + 10, r.r() - 8, r.y + 10, c, 1.5f);
            g.line(r.x + 8, r.cy(), r.r() - 10, r.cy(), c, 1.5f);
            g.line(r.r() - 10, r.cy(), r.r() - 10, r.b() - 10, c, 1.5f);
            g.line(r.r() - 10, r.b() - 10, r.x + 14, r.b() - 10, c, 1.5f);
            g.line(r.x + 14, r.b() - 10, r.x + 17, r.b() - 13, c, 1.5f);
            g.line(r.x + 14, r.b() - 10, r.x + 17, r.b() - 7, c, 1.5f);
        }))
        sheetCommandRun(d, SCWrap);
    if (ib("stb-merge", Icon::Columns, false, tr(S::TipSheetMerge))) {
        sheet::Range rg = selRange(s);
        bool merged = false;
        for (auto& m : sh.merges) if (m.r0 <= rg.r1 && m.r1 >= rg.r0 && m.c0 <= rg.c1 && m.c1 >= rg.c0) merged = true;
        sheetCommandRun(d, merged ? SCUnmerge : SCMerge);
    }
    // fill colour
    {
        Rect r{x, cy - 15, 30, 30};
        Id id = makeId("stb-fill");
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            items.push_back({tr(S::SheetNoFill)});
            for (uint32_t c : kFills) {
                char b[8];
                snprintf(b, 8, "%06X", c);
                DropItem it{L"#" + fromUtf8(b)};
                it.color = rgb(c);
                items.push_back(it);
            }
            ctx.openList(id, r, items, -1, 170);
        }
        int res;
        if (ctx.takeListResult(id, res)) {
            int64_t col = res <= 0 ? -1 : (int64_t)kFills[res - 1];
            setStyle(*this, d, [col](Style& st) { st.fill = col; });
        }
        g.fillRound({r.x + 8, r.y + 8, 14, 11}, 2, ast.fill >= 0 ? rgb((uint32_t)ast.fill) : snow3.withAlpha(0.4f));
        g.strokeRound({r.x + 8, r.y + 8, 14, 11}, 2, snow2, 1.2f);
        ctx.tooltip(r, tr(S::TipSheetFill));
        x += 32;
    }
    // borders
    {
        Rect r{x, cy - 15, 30, 30};
        Id id = makeId("stb-borders");
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            for (S nm : {S::BordersAll, S::BordersOuter, S::BordersOuterThick, S::BordersBelowThick, S::BordersBelowDouble, S::BordersNone}) items.push_back({tr(nm)});
            ctx.openList(id, r, items, -1, 230);
        }
        int res;
        if (ctx.takeListResult(id, res) && res >= 0 && res < 6) setBorders(*this, d, res);
        // a small window: a frame with a cross
        Rect q{r.x + 8, r.y + 8, 14, 14};
        g.strokeRound(q, 0, snow2, 1.4f);
        g.line(q.cx(), q.y + 2, q.cx(), q.b() - 2, snow3, 1.0f);
        g.line(q.x + 2, q.cy(), q.r() - 2, q.cy(), snow3, 1.0f);
        ctx.tooltip(r, tr(S::TipSheetBorders));
        x += 32;
    }
    divider();
    // number format
    {
        struct F { S name; int id; const char* code; };
        static const F fmts[] = {{S::SheetFmtGeneral, 0, ""}, {S::SheetFmtNumber, 4, ""}, {S::SheetFmtInt, 3, ""},
                                 {S::SheetFmtPercent, 10, ""}, {S::SheetFmtDate, 14, ""}, {S::SheetFmtText, 49, ""}};
        std::vector<DropItem> items;
        int sel = -1;
        for (int i = 0; i < 6; ++i) {
            items.push_back({tr(fmts[i].name)});
            if (ast.fmtCode.empty() && ast.numFmt == fmts[i].id) sel = i;
        }
        Rect r{x, cy - 15, 150, 30};
        int before = sel;
        if (dropdown(ctx, makeId("stb-fmt"), r, items, sel, tr(S::SheetFmt)) && sel != before && sel >= 0) {
            int id = fmts[sel].id;
            setStyle(*this, d, [id](Style& st) { st.numFmt = id; st.fmtCode.clear(); });
        }
        ctx.tooltip(r, tr(S::TipSheetFmt));
        x += 156;
    }
    // rows and columns
    {
        std::wstring lbl = tr(S::SheetRowsCols);
        float bw = buttonWidth(ctx, lbl, Icon::ChevDown);
        Rect r{x, cy - 15, bw, 30};
        Id id = makeId("stb-rowscols");
        if (button(ctx, id, r, lbl, Btn::Subtle, Icon::ChevDown)) ctx.openMenu(id, r.x, r.b() + 4, gridMenu(d));
        int cmd = 0;
        if (ctx.takeMenuResult(id, cmd)) sheetCommandRun(d, cmd);
        ctx.tooltip(r, tr(S::TipSheetRowsCols));
        x += bw + 10;
    }
    {
        std::wstring badge = fmt::formatKey(d.format)[0] ? fromUtf8(fmt::formatKey(d.format)) : std::wstring(L"xlsx");
        for (auto& ch : badge) ch = (wchar_t)towupper(ch);
        Rect br{x, cy - 13, g.measure(badge, Font::Small) + 24, 26};
        g.fillRound(br, radiusS, green.withAlpha(0.18f));
        g.text(badge, br, Font::Small, snow1, Align::Center);
        x = br.r() + 10;
        if (!wb.lost.empty()) {
            std::wstring t = tr(S::SheetLostBadge);
            Rect lr{x, cy - 13, g.measure(t, Font::Small) + 24, 26};
            g.fillRound(lr, radiusS, yellow.withAlpha(0.18f));
            g.text(t, lr, Font::Small, yellow, Align::Center);
            std::wstring list;
            for (auto& k : wb.lost) { if (!list.empty()) list += L", "; list += fromUtf8(k); }
            ctx.tooltip(lr, tr(S::SheetLostTitle));
            x = lr.r() + 10;
        }
        g.text(tr(S::SheetHint), {x, cy - 13, std::max(0.0f, tb.r() - x - 10), 26}, Font::Caption, snow3);
    }

    // ---------------- formula bar
    Rect fb{area.x, tb.b(), area.w, fbH};
    g.fill(fb, night1);
    g.line(fb.x, fb.b() - 0.5f, fb.r(), fb.b() - 0.5f, hairline);
    {
        sheet::Range rg = selRange(s);
        std::wstring name = w(sheet::cellName(s.r, s.c));
        if (rg.r0 != rg.r1 || rg.c0 != rg.c1) {
            int rr = std::min(rg.r1 - rg.r0 + 1, 1048576), cc = rg.c1 - rg.c0 + 1;
            name = std::to_wstring(rr) + L"R × " + std::to_wstring(cc) + L"C";
        }
        Rect nb{fb.x + 10, fb.y + 4, 92, fbH - 8};
        g.fillRound(nb, radiusS, night2);
        g.text(name, nb, Font::Small, snow1, Align::Center);
        g.text(L"fx", {nb.r() + 8, fb.y, 22, fbH}, Font::BodyStrong, snow3, Align::Center);
        Rect fr{nb.r() + 36, fb.y + 4, fb.r() - nb.r() - 46, fbH - 8};
        if (!s.editing) {
            const Cell* c = sh.at(s.r, s.c);
            s.edit = c ? w(sheet::editText(wb, *c, dec)) : L"";
        }
        FieldOpts fo;
        fo.maxLen = 32000;
        FieldResult fres = textField(ctx, barId, fr, s.edit, L"", fo);
        ctx.tooltip(fr, tr(S::TipSheetFormula));
        if (fres.focused && !s.editing) {
            s.editing = true;
            s.editR = s.r;
            s.editC = s.c;
            s.editSheet = wb.active;
            s.editInCell = false;
        }
        if (fres.blurred && s.editing && !s.editInCell) commitEdit(*this, d);
    }

    // ---------------- grid
    Rect gr{area.x, fb.b(), area.w, area.h - tbH - fbH - tabsH};
    Rect cells{gr.x + kRowHdrW, gr.y + kColHdrH, gr.w - kRowHdrW, gr.h - kColHdrH};
    float z = s.zoom;
    int fr = sh.freezeRows, fc = sh.freezeCols;
    float fh = rowY(sh, fr) * z, fw = colX(sh, fc) * z;
    if (fh > cells.h * 0.7f) { fr = 0; fh = 0; }
    if (fw > cells.w * 0.7f) { fc = 0; fw = 0; }
    // scrolling
    if (ctx.mouseOver(gr) && ctx.in.wheel != 0 && ctx.interactive()) {
        if (ctx.in.ctrl) s.zoom = std::clamp(s.zoom * (ctx.in.wheel > 0 ? 1.1f : 1 / 1.1f), 0.5f, 3.0f);
        else if (ctx.in.shift) s.sx = std::max(0.0f, s.sx - ctx.in.wheel * 120);
        else s.sy = std::max(0.0f, s.sy - ctx.in.wheel * 60);
        ctx.in.wheel = 0;
    }
    z = s.zoom;
    // screen position of a row / column (frozen ones do not scroll)
    auto ySc = [&](int r) { return r < fr ? cells.y + rowY(sh, r) * z : cells.y + fh + (rowY(sh, r) - rowY(sh, fr)) * z - s.sy; };
    auto xSc = [&](int c) { return c < fc ? cells.x + colX(sh, c) * z : cells.x + fw + (colX(sh, c) - colX(sh, fc)) * z - s.sx; };
    auto rowFromY = [&](float y) {
        float ly = y - cells.y;
        if (ly < fh) return rowAt(sh, ly / z);
        return rowAt(sh, (ly - fh + s.sy) / z + rowY(sh, fr));
    };
    auto colFromX = [&](float xx) {
        float lx = xx - cells.x;
        if (lx < fw) return colAt(sh, lx / z);
        return colAt(sh, (lx - fw + s.sx) / z + colX(sh, fc));
    };
    int firstR = rowFromY(cells.y + fh), lastR = std::min(sheet::kMaxRows - 1, rowFromY(cells.b()) + 1);
    int firstC = colFromX(cells.x + fw), lastC = std::min(sheet::kMaxCols - 1, colFromX(cells.r()) + 1);

    g.fill(gr, kPaper);
    sheet::Range sel = selRange(s);
    auto cellRect = [&](int r, int c) {
        if (const sheet::Range* m = sh.mergeAt(r, c)) {
            float x0 = xSc(m->c0), y0 = ySc(m->r0);
            return Rect{x0, y0, xSc(m->c1) + colPx(sh, m->c1) * z - x0, ySc(m->r1) + rowPx(sh, m->r1) * z - y0};
        }
        return Rect{xSc(c), ySc(r), colPx(sh, c) * z, rowPx(sh, r) * z};
    };

    // draw one pane: rows [r0, r1], columns [c0, c1], clipped to clip
    auto pane = [&](int r0, int r1, int c0, int c1, const Rect& clip) {
        if (r1 < r0 || c1 < c0 || clip.w <= 0 || clip.h <= 0) return;
        g.pushClip(clip);
        // fills
        for (int r = r0; r <= r1; ++r) {
            if (r >= sh.usedRows()) break;
            auto it = sh.cells.lower_bound(sheet::key(r, c0));
            for (; it != sh.cells.end() && it->first <= sheet::key(r, c1); ++it) {
                const Style& st = wb.styles[it->second.style];
                if (st.fill < 0 || sh.mergeAt(r, sheet::keyCol(it->first))) continue;
                g.fill(cellRect(r, sheet::keyCol(it->first)), rgb((uint32_t)st.fill));
            }
        }
        // grid lines
        // on whole pixels at any screen scale (ADR-0028): the same weight everywhere
        for (int r = r0; r <= r1 + 1; ++r) {
            float y = std::round(ySc(r)) + 0.5f;
            g.rule(clip.x, y, clip.r(), y, kGrid);
        }
        for (int c = c0; c <= c1 + 1; ++c) {
            float xx = std::round(xSc(c)) + 0.5f;
            g.rule(xx, clip.y, xx, clip.b(), kGrid);
        }
        // merged blocks cover the lines inside them
        for (auto& m : sh.merges) {
            if (m.r1 < r0 || m.r0 > r1 || m.c1 < c0 || m.c0 > c1) continue;
            Rect mr = cellRect(m.r0, m.c0);
            const Cell* mc = sh.at(m.r0, m.c0);
            const Style& st = wb.styles[mc ? mc->style : 0];
            g.fill({mr.x + 1, mr.y + 1, mr.w - 1, mr.h - 1}, st.fill >= 0 ? rgb((uint32_t)st.fill) : kPaper);
        }
        // Cell borders (ADR-0028): each side on the grid line it replaces, the lighter lines first so that the
        // heavier of two neighbours wins. Inside a merged block only its outer sides count.
        {
            struct BL { float x0, y0, x1, y1; int kind; int64_t color; };
            std::vector<BL> bl;
            for (int r = std::max(0, r0 - 1); r <= r1 + 1; ++r) {
                if (r >= sh.usedRows()) break;
                if (rowPx(sh, r) <= 0) continue;
                auto it = sh.cells.lower_bound(sheet::key(r, std::max(0, c0 - 1)));
                for (; it != sh.cells.end() && it->first <= sheet::key(r, c1 + 1); ++it) {
                    const Style& st = wb.styles[it->second.style];
                    if (!st.anyBorder()) continue;
                    int c = sheet::keyCol(it->first);
                    if (colPx(sh, c) <= 0) continue;
                    const sheet::Range* m = sh.mergeAt(r, c);
                    float x0 = std::round(xSc(c)) + 0.5f, x1 = std::round(xSc(c) + colPx(sh, c) * z) + 0.5f;
                    float y0 = std::round(ySc(r)) + 0.5f, y1 = std::round(ySc(r) + rowPx(sh, r) * z) + 0.5f;
                    if (st.bT.on() && (!m || r == m->r0)) bl.push_back({x0, y0, x1, y0, st.bT.kind, st.bT.color});
                    if (st.bB.on() && (!m || r == m->r1)) bl.push_back({x0, y1, x1, y1, st.bB.kind, st.bB.color});
                    if (st.bL.on() && (!m || c == m->c0)) bl.push_back({x0, y0, x0, y1, st.bL.kind, st.bL.color});
                    if (st.bR.on() && (!m || c == m->c1)) bl.push_back({x1, y0, x1, y1, st.bR.kind, st.bR.color});
                }
            }
            auto weight = [](const BL& b) { return sheet::borderPx(b.kind) * 4 + (sheet::borderPattern(b.kind) == 0 ? 1 : 0); };
            std::stable_sort(bl.begin(), bl.end(), [&](const BL& a, const BL& b) { return weight(a) < weight(b); });
            float px = 1.0f / g.scale();   // border weights are screen pixels, whatever the zoom
            for (auto& b : bl) {
                int pat = sheet::borderPattern(b.kind);
                // a double line clears its gap first: a lighter neighbour's line would fill it
                if (pat == 1) g.rule(b.x0, b.y0, b.x1, b.y1, kPaper, 3 * px * std::max(1.0f, std::round(g.scale())), 0);
                g.rule(b.x0, b.y0, b.x1, b.y1, b.color >= 0 ? rgb((uint32_t)b.color) : rgb(0x000000), (pat == 1 ? 1 : sheet::borderPx(b.kind)) * px * std::max(1.0f, std::round(g.scale())), pat);
            }
        }
        // text
        ID2D1DeviceContext* dc = g.dc();
        for (int r = r0; r <= r1; ++r) {
            if (r >= sh.usedRows()) break;
            if (rowPx(sh, r) <= 0) continue;
            auto it = sh.cells.lower_bound(sheet::key(r, 0));
            auto end = sh.cells.upper_bound(sheet::key(r, sheet::kMaxCols - 1));
            for (; it != end; ++it) {
                int c = sheet::keyCol(it->first);
                const Cell& cell = it->second;
                if (cell.type == VType::Empty) continue;
                if (s.editing && s.editInCell && r == s.editR && c == s.editC) continue;
                const sheet::Range* m = sh.mergeAt(r, c);
                if (m && (m->r0 != r || m->c0 != c)) continue;
                if (!m && (c < c0 - 30 || c > c1)) continue;   // text may overflow in from the left
                if (m && (m->c1 < c0 || m->c0 > c1)) continue;
                const Style& st = wb.styles[cell.style];
                std::wstring t = w(sheet::display(wb, cell, dec));
                if (t.empty()) continue;
                Rect cr = cellRect(r, c);
                if (cr.w <= 0) continue;
                int align = st.align;
                if (align == 0) align = cell.type == VType::Num ? 3 : cell.type == VType::Bool || cell.type == VType::Err ? 2 : 1;
                IDWriteTextFormat* f = cellText().format(fontOf(st), fontPx(st, z), st.bold, st.italic);
                if (!f || !dc) continue;
                Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
                float pad = 3 * z;
                float layoutW = st.wrap ? std::max(1.0f, cr.w - 2 * pad) : 100000.0f;
                if (FAILED(editor::fonts().factory()->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, layoutW, cr.h, &l))) continue;
                l->SetWordWrapping(st.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TEXT_RANGE all{0, (UINT32)t.size()};
                if (st.underline) l->SetUnderline(TRUE, all);
                if (st.strike) l->SetStrikethrough(TRUE, all);
                DWRITE_TEXT_METRICS tm{};
                l->GetMetrics(&tm);
                float tw = tm.widthIncludingTrailingWhitespace;
                // numbers that do not fit show ####, as in Excel
                if (cell.type == VType::Num && !st.wrap && tw > cr.w - 2 * pad && !m) {
                    t = std::wstring((size_t)std::max(1.0f, (cr.w - 2 * pad) / (6 * z)), L'#');
                    l.Reset();
                    if (FAILED(editor::fonts().factory()->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, 100000.0f, cr.h, &l))) continue;
                    l->GetMetrics(&tm);
                    tw = tm.widthIncludingTrailingWhitespace;
                }
                // left-aligned text runs over empty neighbours on the right
                Rect clipR = cr;
                if (!st.wrap && !m && align == 1 && tw > cr.w - 2 * pad) {
                    int cc = c + 1;
                    float right = cr.r();
                    while (cc < sheet::kMaxCols && right < cr.x + tw + 2 * pad && cc <= c + 40) {
                        const Cell* nb = sh.at(r, cc);
                        if ((nb && nb->type != VType::Empty) || sh.mergeAt(r, cc)) break;
                        right += colPx(sh, cc) * z;
                        ++cc;
                    }
                    clipR.w = right - cr.x;
                }
                if (!m && c < c0 && clipR.r() < clip.x) continue;
                float tx = align == 3 ? cr.r() - pad - tw : align == 2 ? cr.x + (cr.w - tw) / 2 : cr.x + pad;
                if (st.wrap) tx = cr.x + pad;
                if (st.wrap && align == 2) l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                if (st.wrap && align == 3) l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                float th = tm.height;
                float ty = st.valign == 2 ? cr.y + 1 : st.valign == 1 ? cr.y + (cr.h - th) / 2 : cr.b() - th - 2 * z;
                if (th > cr.h) ty = cr.y;
                uint32_t col = st.color >= 0 ? (uint32_t)st.color : 0x202124;
                if (cell.type == VType::Err) col = 0xC5221F;
                ID2D1SolidColorBrush* b = cellText().brush(g, col);
                if (!b) continue;
                g.pushClip({std::max(clipR.x, clip.x), std::max(clipR.y, clip.y), std::min(clipR.r(), clip.r()) - std::max(clipR.x, clip.x),
                            std::min(clipR.b(), clip.b()) - std::max(clipR.y, clip.y)});
                dc->DrawTextLayout({tx, ty}, l.Get(), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                g.popClip();
            }
        }
        // selection
        if (sel.r1 >= r0 && sel.r0 <= r1 && sel.c1 >= c0 && sel.c0 <= c1) {
            int sr1 = std::min(sel.r1, r1 + 1), sc1 = std::min(sel.c1, c1 + 1);
            int sr0 = std::max(sel.r0, r0 - 1), sc0 = std::max(sel.c0, c0 - 1);
            float x0 = xSc(sc0), y0 = ySc(sr0);
            float x1 = xSc(sc1) + colPx(sh, sc1) * z, y1 = ySc(sr1) + rowPx(sh, sr1) * z;
            Rect sr{x0, y0, x1 - x0, y1 - y0};
            if (sel.r0 != sel.r1 || sel.c0 != sel.c1) g.fill(sr, kSel.withAlpha(0.10f));
            Rect full{xSc(sel.c0), ySc(sel.r0), xSc(sel.c1) + colPx(sh, sel.c1) * z - xSc(sel.c0), ySc(sel.r1) + rowPx(sh, sel.r1) * z - ySc(sel.r0)};
            if (sel.r0 == sel.r1 && sel.c0 == sel.c1) full = cellRect(sel.r0, sel.c0);
            if (sel.r1 >= sheet::kMaxRows - 1) full.h = 1e6f;
            if (sel.c1 >= sheet::kMaxCols - 1) full.w = 1e6f;
            g.strokeRound(full, 0, kSel, 2.0f);
            g.fill({full.r() - 3, full.b() - 3, 6, 6}, kSel);
        }
        g.popClip();
    };
    Rect paneBR{cells.x + fw, cells.y + fh, cells.w - fw, cells.h - fh};
    pane(firstR, lastR, firstC, lastC, paneBR);
    if (fr > 0) pane(0, fr - 1, firstC, lastC, {cells.x + fw, cells.y, cells.w - fw, fh});
    if (fc > 0) pane(firstR, lastR, 0, fc - 1, {cells.x, cells.y + fh, fw, cells.h - fh});
    if (fr > 0 && fc > 0) pane(0, fr - 1, 0, fc - 1, {cells.x, cells.y, fw, fh});
    if (fr > 0) g.line(cells.x, cells.y + fh, cells.r(), cells.y + fh, rgb(0xBDC1C6), 2);
    if (fc > 0) g.line(cells.x + fw, cells.y, cells.x + fw, cells.b(), rgb(0xBDC1C6), 2);

    // headers
    Rect colHdr{cells.x, gr.y, cells.w, kColHdrH}, rowHdr{gr.x, cells.y, kRowHdrW, cells.h};
    g.fill(colHdr, kHdr);
    g.fill(rowHdr, kHdr);
    g.fill({gr.x, gr.y, kRowHdrW, kColHdrH}, kHdr);
    auto drawColHdr = [&](int c0, int c1, const Rect& clip) {
        g.pushClip(clip);
        for (int c = c0; c <= c1; ++c) {
            float x0 = xSc(c), wd = colPx(sh, c) * z;
            if (wd <= 0) continue;
            bool on = c >= sel.c0 && c <= sel.c1;
            if (on) g.fill({x0, gr.y, wd, kColHdrH}, kSel.withAlpha(0.14f));
            g.text(w(sheet::colName(c)), {x0, gr.y, wd, kColHdrH}, Font::Caption, on ? kSel : kHdrText, Align::Center);
            g.line(std::round(x0 + wd) + 0.5f, gr.y, std::round(x0 + wd) + 0.5f, gr.y + kColHdrH, rgb(0xC4C7C5));
        }
        g.popClip();
    };
    auto drawRowHdr = [&](int r0, int r1, const Rect& clip) {
        g.pushClip(clip);
        for (int r = r0; r <= r1; ++r) {
            float y0 = ySc(r), ht = rowPx(sh, r) * z;
            if (ht <= 0) continue;
            bool on = r >= sel.r0 && r <= sel.r1;
            if (on) g.fill({gr.x, y0, kRowHdrW, ht}, kSel.withAlpha(0.14f));
            g.text(std::to_wstring(r + 1), {gr.x, y0, kRowHdrW - 6, ht}, Font::Caption, on ? kSel : kHdrText, Align::Right);
            g.line(gr.x, std::round(y0 + ht) + 0.5f, gr.x + kRowHdrW, std::round(y0 + ht) + 0.5f, rgb(0xC4C7C5));
        }
        g.popClip();
    };
    drawColHdr(firstC, lastC, {cells.x + fw, gr.y, cells.w - fw, kColHdrH});
    if (fc > 0) drawColHdr(0, fc - 1, {cells.x, gr.y, fw, kColHdrH});
    drawRowHdr(firstR, lastR, {gr.x, cells.y + fh, kRowHdrW, cells.h - fh});
    if (fr > 0) drawRowHdr(0, fr - 1, {gr.x, cells.y, kRowHdrW, fh});
    g.line(gr.x, cells.y - 0.5f, gr.r(), cells.y - 0.5f, rgb(0xC4C7C5));
    g.line(cells.x - 0.5f, gr.y, cells.x - 0.5f, gr.b(), rgb(0xC4C7C5));

    // ---------------- mouse on the grid and headers
    if (ctx.interactive() && !dialog) {
        float mx = ctx.in.mx, my = ctx.in.my;
        // borders for resizing
        int borderCol = -1, borderRow = -1;
        if (colHdr.contains(mx, my)) {
            int c = colFromX(mx);
            float right = xSc(c) + colPx(sh, c) * z, left = xSc(c);
            if (std::fabs(mx - right) <= 4) borderCol = c;
            else if (std::fabs(mx - left) <= 4 && c > 0) borderCol = c - 1;
            ctx.cursor = borderCol >= 0 ? Cursor::SizeWE : Cursor::Arrow;
        }
        if (rowHdr.contains(mx, my)) {
            int r = rowFromY(my);
            float bottom = ySc(r) + rowPx(sh, r) * z, top = ySc(r);
            if (std::fabs(my - bottom) <= 3) borderRow = r;
            else if (std::fabs(my - top) <= 3 && r > 0) borderRow = r - 1;
            ctx.cursor = borderRow >= 0 ? Cursor::SizeNS : Cursor::Arrow;
        }
        if (ctx.in.pressed && gr.contains(mx, my)) {
            if (s.editing) commitEdit(*this, d);
            ctx.focus = gridId;
            bool onHandle = false;
            if (sel.r1 < sheet::kMaxRows - 1 && sel.c1 < sheet::kMaxCols - 1) {
                Rect last = cellRect(sel.r1, sel.c1);
                if (sel.r0 == sel.r1 && sel.c0 == sel.c1) last = cellRect(sel.r0, sel.c0);
                onHandle = std::fabs(mx - last.r()) <= 5 && std::fabs(my - last.b()) <= 5 && cells.contains(mx - 2, my - 2);
            }
            if (onHandle) {
                s.drag = 6;
                s.fillSrc = sel;
                if (const sheet::Range* m = sh.mergeAt(sel.r0, sel.c0); m && sel.r0 == sel.r1 && sel.c0 == sel.c1) s.fillSrc = *m;
                s.fillR = s.fillC = -1;
            } else if (borderCol >= 0) {
                if (ctx.in.dbl) autoFit(*this, d, borderCol);
                else { s.drag = 2; s.dragIndex = borderCol; s.dragStart = mx; s.dragOrig = colPx(sh, borderCol); }
            } else if (borderRow >= 0) {
                s.drag = 3; s.dragIndex = borderRow; s.dragStart = my; s.dragOrig = rowPx(sh, borderRow);
            } else if (colHdr.contains(mx, my)) {
                int c = colFromX(mx);
                if (!ctx.in.shift) s.ac = c;
                s.c = c;
                s.ar = 0;
                s.r = sheet::kMaxRows - 1;
                s.drag = 4;
            } else if (rowHdr.contains(mx, my)) {
                int r = rowFromY(my);
                if (!ctx.in.shift) s.ar = r;
                s.r = r;
                s.ac = 0;
                s.c = sheet::kMaxCols - 1;
                s.drag = 5;
            } else if (cells.contains(mx, my)) {
                int r = rowFromY(my), c = colFromX(mx);
                if (const sheet::Range* m = sh.mergeAt(r, c)) { r = m->r0; c = m->c0; }
                s.r = r;
                s.c = c;
                if (!ctx.in.shift) { s.ar = r; s.ac = c; }
                s.drag = 1;
                if (ctx.in.dbl) startEdit(d, ctx, L"", false, true);
            } else {
                // the corner: everything
                s.ar = s.ac = 0;
                s.r = sheet::kMaxRows - 1;
                s.c = sheet::kMaxCols - 1;
            }
            ctx.consumeMouse();
        }
        if (ctx.in.rpressed && cells.contains(mx, my)) {
            int r = rowFromY(my), c = colFromX(mx);
            if (!sel.contains(r, c)) { s.r = s.ar = r; s.c = s.ac = c; }
            if (s.editing) commitEdit(*this, d);
            ctx.openMenu(makeId("sheet-ctx"), mx, my, gridMenu(d));
        }
        if (ctx.in.rpressed && (colHdr.contains(mx, my) || rowHdr.contains(mx, my))) {
            if (colHdr.contains(mx, my)) { int c = colFromX(mx); if (!(c >= sel.c0 && c <= sel.c1 && sel.r0 == 0)) { s.ac = s.c = c; s.ar = 0; s.r = sheet::kMaxRows - 1; } }
            else { int r = rowFromY(my); if (!(r >= sel.r0 && r <= sel.r1 && sel.c0 == 0)) { s.ar = s.r = r; s.ac = 0; s.c = sheet::kMaxCols - 1; } }
            ctx.openMenu(makeId("sheet-ctx"), mx, my, gridMenu(d));
        }
        if (s.drag && ctx.in.down) {
            if (s.drag == 1 && cells.contains(mx, std::clamp(my, cells.y, cells.b() - 1))) {
                int r = rowFromY(std::clamp(my, cells.y, cells.b() - 1)), c = colFromX(std::clamp(mx, cells.x, cells.r() - 1));
                s.r = r;
                s.c = c;
            } else if (s.drag == 1) {
                // past the edge: scroll
                if (my > cells.b()) s.sy += 12;
                if (my < cells.y + fh && s.sy > 0) s.sy = std::max(0.0f, s.sy - 12);
                if (mx > cells.r()) s.sx += 16;
                if (mx < cells.x + fw && s.sx > 0) s.sx = std::max(0.0f, s.sx - 16);
                ctx.repaint = true;
            } else if (s.drag == 2) {
                float px = std::max(0.0f, s.dragOrig + (mx - s.dragStart) / z);
                ctx.cursor = Cursor::SizeWE;
                g.line(xSc(s.dragIndex) + px * z, gr.y, xSc(s.dragIndex) + px * z, gr.b(), kSel, 1);
            } else if (s.drag == 3) {
                float px = std::max(0.0f, s.dragOrig + (my - s.dragStart) / z);
                ctx.cursor = Cursor::SizeNS;
                g.line(gr.x, ySc(s.dragIndex) + px * z, gr.r(), ySc(s.dragIndex) + px * z, kSel, 1);
            } else if (s.drag == 4 && colHdr.contains(std::clamp(mx, cells.x, cells.r() - 1), colHdr.cy())) {
                s.c = colFromX(std::clamp(mx, cells.x, cells.r() - 1));
            } else if (s.drag == 5) {
                s.r = rowFromY(std::clamp(my, cells.y, cells.b() - 1));
            } else if (s.drag == 6) {
                int r = rowFromY(std::clamp(my, cells.y, cells.b() - 1)), c = colFromX(std::clamp(mx, cells.x, cells.r() - 1));
                const sheet::Range& f = s.fillSrc;
                int downBy = r - f.r1, rightBy = c - f.c1;
                s.fillR = s.fillC = -1;
                if (downBy > 0 && downBy >= rightBy) s.fillR = r;
                else if (rightBy > 0) s.fillC = c;
                if (s.fillR >= 0 || s.fillC >= 0) {
                    int r1 = s.fillR >= 0 ? s.fillR : f.r1, c1 = s.fillC >= 0 ? s.fillC : f.c1;
                    Rect a = cellRect(f.r0, f.c0), b = cellRect(r1, c1);
                    g.dashedRound({a.x, a.y, b.r() - a.x, b.b() - a.y}, 0, kSel, 1.5f);
                }
                ctx.cursor = Cursor::SizeAll;
                if (my > cells.b()) s.sy += 12;
                if (mx > cells.r()) s.sx += 16;
                ctx.repaint = true;
            }
        }
        if (s.drag && !ctx.in.down) {
            if (s.drag == 2) {
                float px = std::max(0.0f, s.dragOrig + (mx - s.dragStart) / z);
                float chars = px <= 0 ? 0 : std::max(0.5f, (px - 5) / 7.0f);
                int col = s.dragIndex;
                if (std::fabs(px - s.dragOrig) >= 1) {
                    sheet::Range rg = selRange(s);
                    bool many = rg.r0 == 0 && rg.r1 >= sheet::kMaxRows - 1 && col >= rg.c0 && col <= rg.c1;
                    mutate(*this, d, [&](Workbook& b) {
                        Sheet& t = b.sheets[(size_t)b.active];
                        if (many) for (int c = rg.c0; c <= std::min(rg.c1, rg.c0 + 500); ++c) t.colW[c] = chars;
                        else t.colW[col] = chars;
                    });
                }
            } else if (s.drag == 6 && (s.fillR >= 0 || s.fillC >= 0)) {
                // repeat the cells over the new range; formulas move as when copied (ADR-0026)
                sheet::Range f = s.fillSrc;
                int fr2 = s.fillR, fc2 = s.fillC;
                int h = f.r1 - f.r0 + 1, wd = f.c1 - f.c0 + 1;
                long long n = fr2 >= 0 ? (long long)(fr2 - f.r1) * wd : (long long)(fc2 - f.c1) * h;
                if (n <= 1000000) {
                    mutate(*this, d, [&](Workbook& b) {
                        Sheet& t = b.sheets[(size_t)b.active];
                        int rEnd = fr2 >= 0 ? fr2 : f.r1, cEnd = fc2 >= 0 ? fc2 : f.c1;
                        int rStart = fr2 >= 0 ? f.r1 + 1 : f.r0, cStart = fc2 >= 0 ? f.c1 + 1 : f.c0;
                        // a single number with a step: 1, 2 -> 3, 4, 5 (a series), otherwise copies
                        bool series = false;
                        double first = 0, step = 0;
                        if (fr2 >= 0 && wd == 1 && h >= 2) {
                            const Cell* a = t.at(f.r0, f.c0);
                            const Cell* bb = t.at(f.r0 + 1, f.c0);
                            if (a && bb && a->formula.empty() && bb->formula.empty() && a->type == VType::Num && bb->type == VType::Num) {
                                series = true;
                                first = a->num;
                                step = bb->num - a->num;
                                for (int k = 2; k < h && series; ++k) {
                                    const Cell* x = t.at(f.r0 + k, f.c0);
                                    series = x && x->formula.empty() && x->type == VType::Num && std::fabs(x->num - (first + step * k)) < 1e-9;
                                }
                            }
                        }
                        for (int r = rStart; r <= rEnd; ++r)
                            for (int c = cStart; c <= cEnd; ++c) {
                                int sr = f.r0 + (r - f.r0) % h, sc = f.c0 + (c - f.c0) % wd;
                                const Cell* src = t.at(sr, sc);
                                Cell cell = src ? *src : Cell{};
                                if (series) { cell.type = VType::Num; cell.num = first + step * (r - f.r0); }
                                if (!cell.formula.empty()) { cell.formula = sheet::shiftFormula(cell.formula, r - sr, c - sc); cell.keepCached = false; }
                                if (cell.type == VType::Empty && cell.style == 0 && cell.formula.empty()) t.cells.erase(sheet::key(r, c));
                                else t.cells[sheet::key(r, c)] = cell;
                            }
                    });
                    s.ar = f.r0;
                    s.ac = f.c0;
                    s.r = fr2 >= 0 ? fr2 : f.r1;
                    s.c = fc2 >= 0 ? fc2 : f.c1;
                } else {
                    showToast(tr(S::SheetPasteTooBig), true);
                }
            } else if (s.drag == 3) {
                float px = std::max(0.0f, s.dragOrig + (my - s.dragStart) / z);
                float pts = px * 0.75f;
                int row = s.dragIndex;
                if (std::fabs(px - s.dragOrig) >= 1) {
                    sheet::Range rg = selRange(s);
                    bool many = rg.c0 == 0 && rg.c1 >= sheet::kMaxCols - 1 && row >= rg.r0 && row <= rg.r1;
                    mutate(*this, d, [&](Workbook& b) {
                        Sheet& t = b.sheets[(size_t)b.active];
                        if (many) for (int r = rg.r0; r <= std::min(rg.r1, rg.r0 + 5000); ++r) { t.rowH[r] = pts; t.autoRows.erase(r); }
                        else { t.rowH[row] = pts; t.autoRows.erase(row); }
                    });
                }
            }
            s.drag = 0;
        }
    }
    {
        int cmd = 0;
        if (ctx.takeMenuResult(makeId("sheet-ctx"), cmd)) sheetCommandRun(d, cmd);
    }

    // ---------------- the in-cell editor
    if (s.editing && s.editInCell && s.editSheet == wb.active) {
        Rect er = cellRect(s.editR, s.editC);
        float need = g.measure(s.edit, Font::Body) + 28;
        er.w = std::clamp(need, std::max(er.w, 60.0f), std::max(er.w, cells.r() - er.x));
        er.h = std::max(er.h, 28.0f);
        g.fill(er, night2);
        g.strokeRound(er, 0, kSel, 2);
        FieldOpts fo;
        fo.flat = true;
        fo.maxLen = 32000;
        FieldResult res = textField(ctx, cellEditId, {er.x - 8, er.y, er.w + 8, er.h}, s.edit, L"", fo);
        if (res.blurred && s.editing) commitEdit(*this, d);
    }

    // ---------------- sheet tabs and the status line
    Rect tabs{area.x, area.b() - tabsH, area.w, tabsH};
    g.fill(tabs, night1);
    g.line(tabs.x, tabs.y + 0.5f, tabs.r(), tabs.y + 0.5f, hairline);
    float tx = tabs.x + 8;
    if (iconButton(ctx, makeId("sheet-add"), {tx, tabs.y + 3, 26, 26}, Icon::Plus, snow2, false, 14)) sheetCommandRun(d, SCAddSheet);
    ctx.tooltip({tx, tabs.y + 3, 26, 26}, tr(S::SheetAdd));
    tx += 34;
    for (size_t i = 0; i < wb.sheets.size(); ++i) {
        std::wstring nm = w(wb.sheets[i].name);
        bool on = (int)i == wb.active;
        if (s.renaming == (int)i) {
            Rect rr{tx, tabs.y + 3, 160, 26};
            FieldOpts fo;
            fo.maxLen = 31;
            FieldResult res = textField(ctx, makeId("sheet-rename"), rr, s.renameText, L"", fo);
            bool cancel = res.focused && ctx.consumeKey(VK_ESCAPE);
            if (res.submitted || ctx.consumeKey(VK_RETURN) || res.blurred || cancel) {
                std::string nn = toUtf8(trim(s.renameText));
                for (char bad : std::string("[]:*?/\\")) nn.erase(std::remove(nn.begin(), nn.end(), bad), nn.end());
                int idx = s.renaming;
                s.renaming = -1;
                ctx.focus = gridId;
                if (!cancel && !nn.empty() && nn != wb.sheets[(size_t)idx].name && (wb.sheetIndex(nn) < 0 || wb.sheetIndex(nn) == idx))
                    mutate(*this, d, [&](Workbook& b) { sheet::renameSheet(b, idx, nn); });
            }
            tx = rr.r() + 4;
            continue;
        }
        if (wb.sheets[i].hidden && !on) continue;
        float tw = std::min(220.0f, g.measure(nm, Font::Small) + 26);
        Rect tr2{tx, tabs.y + 3, tw, 26};
        Id tid = makeId("sheet-tab", (Id)i + 1);
        if (hoverArea(ctx, tid, tr2, radiusS, night3, on, night3)) {
            if (s.editing) commitEdit(*this, d);
            wb.active = (int)i;
            if (ctx.in.dbl) sheetCommandRun(d, SCRenameSheet);
        }
        if (on) g.fill({tr2.x + 8, tr2.b() - 2, tr2.w - 16, 2}, look.accent);
        g.text(nm, tr2, Font::Small, on ? snow1 : snow2, Align::Center);
        if (ctx.rightClicked(tr2)) {
            wb.active = (int)i;
            std::vector<MenuItem> m;
            MenuItem a1; a1.text = tr(S::SheetRename); a1.cmd = SCRenameSheet; a1.icon = Icon::Pencil; m.push_back(a1);
            MenuItem a2; a2.text = tr(S::SheetAdd); a2.cmd = SCAddSheet; a2.icon = Icon::Plus; m.push_back(a2);
            MenuItem a3; a3.text = tr(S::SheetDelete); a3.cmd = SCDeleteSheet; a3.icon = Icon::Trash; a3.disabled = wb.sheets.size() < 2; m.push_back(a3);
            ctx.openMenu(makeId("sheet-tab-menu"), ctx.in.mx, ctx.in.my, m);
        }
        tx += tw + 4;
        if (tx > tabs.r() - 360) break;
    }
    {
        int cmd = 0;
        if (ctx.takeMenuResult(makeId("sheet-tab-menu"), cmd)) sheetCommandRun(d, cmd);
    }
    // sum, average and count of the selection
    {
        sheet::Range rg = selRange(s);
        if (rg.r0 != rg.r1 || rg.c0 != rg.c1) {
            double sum = 0;
            long long nums = 0, filled = 0;
            int lastRow = std::min(rg.r1, sh.usedRows() - 1);
            for (int r = rg.r0; r <= lastRow && filled < 2000000; ++r) {
                auto it = sh.cells.lower_bound(sheet::key(r, rg.c0));
                for (; it != sh.cells.end() && it->first <= sheet::key(r, rg.c1); ++it) {
                    if (it->second.type == VType::Empty) continue;
                    ++filled;
                    if (it->second.type == VType::Num) { sum += it->second.num; ++nums; }
                }
            }
            std::wstring st;
            auto nice = [&](double v) {
                bool whole = std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15;
                return w(sheet::formatWith(v, whole ? "#,##0" : "#,##0.00", dec));
            };
            if (nums) st = tr(S::SheetSum) + std::wstring(L": ") + nice(sum) + L"    " + tr(S::SheetAvg) + L": " + nice(sum / (double)nums) + L"    ";
            st += tr(S::SheetCount) + std::wstring(L": ") + std::to_wstring(filled);
            g.text(st, {tabs.r() - 520, tabs.y, 500, tabsH}, Font::Caption, snow2, Align::Right);
        }
    }
    if (s.drag == 1 || s.drag == 4 || s.drag == 5 || s.drag == 6 || s.editing) ctx.repaint = true;
}

}  // namespace sc
