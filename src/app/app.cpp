#include "app/app.h"
#include "editor/spell.h"
#include "services/integration.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "core/text.h"
#include "doc/serialize.h"
#include "editor/fonts.h"
#include "editor/pdf.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

Lang systemLang() {
    WORD primary = PRIMARYLANGID(GetUserDefaultUILanguage());
    if (primary == LANG_RUSSIAN || primary == LANG_UKRAINIAN || primary == LANG_BELARUSIAN) return Lang::Ru;
    return Lang::En;
}

std::wstring folderOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s);
}

const S kMenuTitles[] = {S::MenuFile, S::MenuEdit, S::MenuInsert, S::MenuFormat, S::MenuTools, S::MenuView, S::MenuHelp};
constexpr int kMenuCount = 7;

MenuItem item(S text, int cmd, Icon icon, const wchar_t* keys, bool enabled = true) {
    MenuItem m;
    m.text = tr(text);
    m.cmd = cmd;
    m.icon = icon;
    m.hint = keys ? keys : L"";
    m.disabled = !enabled;
    return m;
}

double now() { return GetTickCount64() / 1000.0; }

double frameClock(double ctxTime) {
    // before the first frame ctx.time is still 0; use the same clock the frames use
    if (ctxTime > 0) return ctxTime;
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

}  // namespace

std::wstring fileNameOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

std::wstring trf(S s, const std::wstring& arg) {
    std::wstring t = tr(s);
    size_t k = t.find(L"%s");
    if (k == std::wstring::npos) k = t.find(L"%d");
    if (k != std::wstring::npos) t.replace(k, 2, arg);
    return t;
}

// ---------------------------------------------------------------- lifecycle

bool App::init(HWND h) {
    hwnd = h;
    ctx.hwnd = h;
    if (!gfx.init(h)) return false;
    UINT dpi = GetDpiForWindow(h);
    if (!lib.open()) return false;
    uiScale_ = std::clamp(lib.kvInt("look.scale", 100), 80, 150);
    gfx.setDpi((float)(dpi ? dpi : 96) * uiScale());
    std::string lang = lib.kv("lang");
    lang_ = lang.empty() ? (systemLang() == Lang::Ru ? 1 : 0) : (lang == "ru" ? 1 : 0);
    setLang(lang_ == 1 ? Lang::Ru : Lang::En);
    look.animations = lib.kvInt("look.animations", 1) != 0;
    {
        // spelling (ADR-0015): RU, EN and CS on by default, the personal dictionary lives in scrolls.db
        auto& sp = editor::speller();
        sp.enabled = lib.kvInt("spell.on", 1) != 0;
        std::string langs = lib.kv("spell.langs", "ru,en,cs");
        sp.langOn[editor::Speller::Ru] = langs.find("ru") != std::string::npos;
        sp.langOn[editor::Speller::En] = langs.find("en") != std::string::npos;
        sp.langOn[editor::Speller::Cs] = langs.find("cs") != std::string::npos;
        sp.start(lib.dataDir(), lib.kv("spell.user"));
    }
    if (integ::movedSinceRegistration()) {
        // ADR-0018: registrations still point to the old place of a portable copy
        showToastAction(tr(S::IntegMoved), tr(S::IntegUpdate), [this] {
            integ::State st = integ::query();
            if (st.startMenu) integ::setStartMenu(true);
            if (st.desktop) integ::setDesktop(true);
            if (st.contextMenu) integ::setContextMenu(true, {}, tr(S::SetOpenInScrolls));
            integ::setAssociations(st.associated);
            showToast(tr(S::SetDone));
        });
        toast_.until = frameClock(ctx.time) + 30;
    }
    custom_ = doc::nordicProfile();
    std::string pj = lib.kv("profile.custom");
    if (!pj.empty()) {
        json::Value v;
        if (json::parse(pj, v)) doc::profileFromJson(v, custom_);
    }
    if (session.open(lib.dataDir())) {
        session.purgeClosed(7);
        bool crashed = !session.lastShutdownClean();
        reloadUnclosed();
        if (crashed && !unclosed.empty()) showToast(trf(S::Recovered, std::to_wstring(unclosed.size())));
    }
    return true;
}

void App::shutdown() {
    for (auto& d : docs_) {
        if (d->book && d->dirtyFile) sheetToSession(*d);
        session.snapshot(d->id, d->doc, infoOf(*d));
    }
    session.markCleanShutdown();
    session.stop();
    lib.close();
    gfx.shutdown();
}

bool App::onTimer() {
    tickSession(false);
    // repaint once when the dictionaries finish loading or the personal dictionary changes
    uint64_t sr = editor::speller().rev();
    if (sr != spellRev_) { spellRev_ = sr; return true; }
    return false;
}

SessionDoc App::infoOf(const OpenDoc& d) const {
    SessionDoc s;
    s.id = d.id;
    s.title = d.title;
    s.path = d.path;
    s.format = fmt::formatKey(d.format);
    s.encoding = d.encoding;
    s.dirtyFile = d.dirtyFile;
    s.isTemplate = !d.templateId.empty();
    s.templateId = d.templateId;
    s.view = "{\"b\":" + std::to_string(d.view.sel.focus.block) + ",\"o\":" + std::to_string(d.view.sel.focus.off) + "}";
    return s;
}

void App::tickSession(bool force) {
    double t = now();
    for (auto& d : docs_) {
        if (!d->snapshotPending) continue;
        if (d->book) {
            // a spreadsheet is written as a whole, so only after a pause in the typing
            if (force || t - d->lastChange > 1.5) {
                if (d->dirtyFile) sheetToSession(*d);
                session.snapshot(d->id, d->doc, infoOf(*d));
                d->snapshotPending = false;
                d->lastSnapshot = t;
            }
            continue;
        }
        // ADR-0017: after a pause of 0.3 s, and at least once a second while typing
        if (force || t - d->lastChange > 0.3 || t - d->lastSnapshot > 1.0) {
            session.snapshot(d->id, d->doc, infoOf(*d));
            d->snapshotPending = false;
            d->lastSnapshot = t;
        }
    }
}

void App::setLanguage(int l) {
    lang_ = l;
    setLang(l == 1 ? Lang::Ru : Lang::En);
    lib.setKv("lang", l == 1 ? "ru" : "en");
    ctx.repaint = true;
}

void App::reloadRecent() {
    recent_ = lib.recent(12);
    recentDirty_ = false;
}

void App::reloadUnclosed() {
    unclosed.clear();
    for (auto& s : session.list(true)) {
        bool isOpen = false;
        for (auto& d : docs_) if (d->id == s.id) isOpen = true;
        if (!isOpen) unclosed.push_back(s);
    }
}

// ---------------------------------------------------------------- documents

doc::Profile App::profileFor(const doc::Document& d) const {
    if (d.profile == doc::ProfileMode::Custom) return doc::themeColors(custom_);   // colours only, also for a theme saved by an older build
    return doc::classicProfile();
}

void App::applyProfile(OpenDoc& d) { d.view.setProfile(profileFor(d.doc)); }

void App::wireDoc(OpenDoc& d) {
    OpenDoc* p = &d;
    d.view.attach(&d.doc, &d.hist);
    d.view.onMedia = [this, p](const doc::Media&) { session.saveMedia(p->id, p->doc); };
    d.view.onChange = [this, p](const doc::Change& c) {
        session.saveMedia(p->id, p->doc);
        session.journal(p->id, c.ops);
        p->dirtyFile = true;
        p->snapshotPending = true;
        p->lastChange = now();
        for (auto& op : c.ops)
            if (op.kind == doc::Op::SetProfile) applyProfile(*p);
    };
    d.view.clipboardToDoc = [this](const wchar_t* format, const std::string& raw) {
        fmt::ImportResult h;
        if (wcscmp(format, L"HTML Format") == 0) h = fmt::importHtml(fmt::htmlFromClipboard(raw));
        else h = fmt::importRtf(Bytes(raw.begin(), raw.end()));
        if (!h.ok) return doc::Document{};
        normalizeMedia(h.doc);
        return std::move(h.doc);
    };
    d.view.clipboardFormats = [this, p](const std::vector<doc::Block>& blocks, const std::map<uint64_t, doc::Media>& media, std::string& html,
                                        std::string& rtf) {
        // Word and mail keep the formatting when Scrolls offers HTML and RTF as well (ADR-0009)
        doc::Document tmp;
        tmp.blocks = blocks;
        tmp.media = media;
        tmp.profile = p->doc.profile;
        fmt::ExportStyle st;
        st.hasProfile = true;
        st.profile = profileFor(p->doc);
        rtf = fmt::exportRtf(tmp, st, true);
        html = fmt::exportHtml(tmp, st);
        size_t b = html.find("<body"), e = html.rfind("</body>");
        if (b != std::string::npos && e != std::string::npos) {
            b = html.find('>', b);
            html = html.substr(b + 1, e - b - 1);
        }
    };
    applyProfile(d);
}

OpenDoc* App::newDocument(doc::Document dd, const std::wstring& title) {
    auto od = std::make_unique<OpenDoc>();
    od->id = newUuid();
    od->doc = std::move(dd);
    od->doc.ensureNotEmpty();
    od->title = title;
    OpenDoc* p = od.get();
    docs_.push_back(std::move(od));
    wireDoc(*p);
    activate((int)docs_.size() - 1);
    session.snapshot(p->id, p->doc, infoOf(*p));
    p->lastSnapshot = now();
    return p;
}

void App::restoreSessionDoc(const std::string& id) {
    for (size_t i = 0; i < docs_.size(); ++i)
        if (docs_[i]->id == id) { activate((int)i); return; }
    auto od = std::make_unique<OpenDoc>();
    SessionDoc info;
    int replayed = 0;
    if (!session.load(id, od->doc, info, &replayed)) { showToast(tr(S::OpenFailed), true); return; }
    od->id = id;
    od->title = info.title;
    od->path = info.path;
    od->format = fmt::formatFromKey(info.format);
    od->encoding = info.encoding;
    od->dirtyFile = info.dirtyFile;
    od->templateId = info.templateId;
    loadSourceInfo(*od);
    if ((od->format == fmt::Format::Xlsx || od->format == fmt::Format::Csv) && !restoreSheet(*od)) {
        showToast(std::wstring(tr(S::FileMissing)) + L": " + fileNameOf(od->path), true);
        return;
    }
    if (od->format == fmt::Format::Pdf && !od->pdfMode) { showToast(std::wstring(tr(S::FileMissing)) + L": " + fileNameOf(od->path), true); return; }
    OpenDoc* p = od.get();
    docs_.push_back(std::move(od));
    wireDoc(*p);
    if (p->pdfMode) p->view.readOnly = true;
    json::Value v;
    if (json::parse(info.view, v)) p->view.setSelection(doc::Sel(doc::Pos{(int)v.getNum("b"), (int)v.getNum("o")}));
    session.setOpenFlag(id, true);
    if (replayed) session.snapshot(p->id, p->doc, infoOf(*p));   // the recovered state becomes the new baseline
    activate((int)docs_.size() - 1);
    reloadUnclosed();
}

void App::activate(int idx) {
    activeIdx_ = idx;
    if (OpenDoc* d = active()) d->view.ensureCaretVisible();
    ctx.focus = 0;
    ctx.repaint = true;
}

void App::closeTab(int idx, bool force) {
    if (idx < 0 || idx >= (int)docs_.size()) return;
    OpenDoc& d = *docs_[(size_t)idx];
    bool empty = !d.book && d.doc.blocks.size() == 1 && d.doc.blocks[0].text.empty();
    if (d.dirtyFile && !force && !empty) { showDialog(makeCloseDialog(*this, idx)); return; }
    if (d.dirtyFile && !empty) {
        session.snapshot(d.id, d.doc, infoOf(d));
        session.setOpenFlag(d.id, false);   // kept 7 days, Ctrl+Shift+T brings it back
    } else {
        session.forget(d.id);
    }
    docs_.erase(docs_.begin() + idx);
    if (activeIdx_ >= (int)docs_.size()) activeIdx_ = (int)docs_.size() - 1;
    else if (activeIdx_ > idx) activeIdx_--;
    reloadUnclosed();
    ctx.repaint = true;
}

// ---------------------------------------------------------------- cleanup and lists

void App::runCleanup(bool modeA, const doc::CleanupOptions* custom) {
    OpenDoc* d = active();
    if (!d || d->pdfMode) return;
    doc::CleanupOptions o = custom ? *custom : doc::cleanupDefaults(modeA);
    if (!custom) {
        std::string saved = lib.kv(modeA ? "cleanup.a" : "cleanup.b");
        json::Value v;
        if (!saved.empty() && json::parse(saved, v))
            for (int i = 0; i < (int)doc::Rule::Count; ++i)
                if (const json::Value* x = v.get(doc::ruleInfo((doc::Rule)i).key)) o.on[i] = x->b;
    }
    doc::Sel sel = d->view.sel;
    int first = 0, last = (int)d->doc.blocks.size() - 1;
    if (!sel.empty()) { first = sel.start().block; last = sel.end().block; }
    std::vector<doc::Block> range(d->doc.blocks.begin() + first, d->doc.blocks.begin() + last + 1);
    uint32_t lid = 1;
    for (auto& b : d->doc.blocks) lid = std::max(lid, b.list.id + 1);
    doc::CleanupResult r = doc::runCleanup(range, o, [](void* c) { return static_cast<doc::Document*>(c)->newId(); }, &d->doc, lid);
    int total = r.report.total();
    if (total == 0 && !(r.applyClassic && d->doc.profile != doc::ProfileMode::Classic)) { showToast(tr(S::CleanNothing)); return; }
    int n = (int)r.blocks.size();
    doc::Sel after = sel.empty() ? doc::Sel(doc::Pos{std::min(sel.focus.block, first + n - 1), 0})
                                 : doc::Sel(doc::Pos{first, 0}, doc::Pos{first + n - 1, 1 << 29});
    doc::Change c = doc::editReplaceRange(d->doc, first, last, std::move(r.blocks), after);
    if (r.applyClassic && d->doc.profile != doc::ProfileMode::Classic) {
        doc::Change pc = doc::editProfile(d->doc, doc::ProfileMode::Classic, d->doc.customProfile);
        for (auto& op : pc.ops) c.ops.push_back(std::move(op));
    }
    if (!c.empty()) {
        d->view.apply(std::move(c));
        applyProfile(*d);
    }
    showToastAction(trf(S::CleanedReport, std::to_wstring(total)), tr(S::Undo), [this] { if (OpenDoc* x = active()) x->view.undo(); });
}

void App::runListsToDash() {
    OpenDoc* d = active();
    if (!d || d->pdfMode) return;
    doc::Sel sel = d->view.sel;
    int first = 0, last = (int)d->doc.blocks.size() - 1;
    if (!sel.empty()) { first = sel.start().block; last = sel.end().block; }
    std::vector<doc::Block> range(d->doc.blocks.begin() + first, d->doc.blocks.begin() + last + 1);
    doc::ListOptions lo;
    lo.indentStep = profileFor(d->doc).listIndent;
    doc::ListResult r = doc::listsToDashes(range, lo);
    if (!r.converted) { showToast(tr(S::ListsNothing)); return; }
    doc::Sel after = sel.empty() ? sel : doc::Sel(doc::Pos{first, 0}, doc::Pos{last, 1 << 29});
    d->view.apply(doc::editReplaceRange(d->doc, first, last, std::move(range), after));
    showToastAction(trf(S::ListsReport, std::to_wstring(r.converted)), tr(S::Undo), [this] { if (OpenDoc* x = active()) x->view.undo(); });
}

// ---------------------------------------------------------------- commands

MenuItem App::tableBordersMenu(bool enabled) {
    MenuItem tb;
    tb.text = tr(S::CmdTblBorders);
    tb.icon = Icon::Grid;
    tb.disabled = !enabled;
    static const S names[] = {S::BordersAll, S::BordersNone, S::BordersOuter, S::BordersOuterThick, S::BordersBelowThick};
    for (int i = 0; i < 5; ++i) {
        MenuItem m;
        m.text = tr(names[i]);
        m.cmd = CmdTblBorderBase + i;
        tb.sub.push_back(m);
    }
    tb.sub.push_back(MenuItem::sep());
    MenuItem dlg;
    dlg.text = tr(S::CmdCellsDlg);
    dlg.cmd = CmdCellsDialog;
    tb.sub.push_back(dlg);
    return tb;
}

void App::runCommand(int cmd) {
    OpenDoc* d = active();
    if (cmd >= CmdRecentBase) {
        int i = cmd - CmdRecentBase;
        if (i >= 0 && i < (int)recent_.size()) openFiles({recent_[(size_t)i].path});
        return;
    }
    if (d && d->book && d->sheetUi && sheetCommand(*d, cmd)) return;   // spreadsheet mode (ADR-0026)
    if (cmd >= CmdRuleBase && cmd < CmdRuleBase + 6) {
        if (d) d->view.setParaRule(cmd - CmdRuleBase);
        return;
    }
    if (cmd >= CmdTblBorderBase && cmd < CmdTblBorderBase + 5) {
        if (d) d->view.tableBorders((editor::DocView::BorderSet)(cmd - CmdTblBorderBase));
        return;
    }
    if (cmd >= CmdLineSpacingBase && cmd < CmdLineSpacingBase + (int)std::size(kLineSpacings)) {
        if (d) d->view.setLineSpacing(kLineSpacings[cmd - CmdLineSpacingBase]);
        return;
    }
    if (cmd >= CmdStyleBase && cmd < CmdStyleBase + (int)doc::StyleId::Count) {
        if (d) d->view.setStyle((doc::StyleId)(cmd - CmdStyleBase));
        return;
    }
    switch (cmd) {
        case CmdNewDoc: newDocument(doc::Document{}, tr(S::Untitled)); break;
        case CmdNewSheet: newSheet(); break;
        case CmdOpenFile: later([this] { openFiles(pickOpen()); }); break;
        case CmdSaveDoc: if (d) later([this, d] { saveDoc(*d, false); }); break;
        case CmdSaveAsDoc: if (d) later([this, d] { saveDoc(*d, true); }); break;
        case CmdExportDlg: if (d) showDialog(makeExportDialog(*this, *d)); break;
        case CmdFromTemplateDlg:
        case CmdToolTemplates: showDialog(makeTemplatesDialog(*this)); break;
        case CmdSaveTemplateDlg: if (d) showDialog(makeSaveTemplateDialog(*this, *d)); break;
        case CmdToolSettings: showDialog(makeSettingsDialog(*this)); break;
        case CmdInsertTable: if (d) showDialog(makeTableDialog(*this, *d)); break;
        case CmdInsertHeaderFooter: if (d) showDialog(makeHeaderFooterDialog(*this, *d, d->view.sectionAtCaret(), false)); break;
        case CmdTableRowAbove: if (d) d->view.tableOp(editor::DocView::RowAbove); break;
        case CmdTableRowBelow: if (d) d->view.tableOp(editor::DocView::RowBelow); break;
        case CmdTableColLeft: if (d) d->view.tableOp(editor::DocView::ColLeft); break;
        case CmdTableColRight: if (d) d->view.tableOp(editor::DocView::ColRight); break;
        case CmdTableDelRow: if (d) d->view.tableOp(editor::DocView::DelRow); break;
        case CmdTableDelCol: if (d) d->view.tableOp(editor::DocView::DelCol); break;
        case CmdTableDelete: if (d) d->view.tableOp(editor::DocView::DelTable); break;
        case CmdCloseTab: if (activeIdx_ >= 0) closeTab(activeIdx_); break;
        case CmdClearRecentList: lib.clearRecent(); recentDirty_ = true; break;
        case CmdExitApp: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case CmdUndoEdit: if (d) d->view.undo(); break;
        case CmdRedoEdit: if (d) d->view.redo(); break;
        case CmdCutSel: if (d) d->view.cut(); break;
        case CmdCopySel: if (d) d->view.copy(); break;
        case CmdPasteClip: if (d) d->view.paste(false); break;
        case CmdPastePlainClip: if (d) d->view.paste(true); break;
        case CmdPasteCleanClip:
            if (d) {
                doc::Sel before = d->view.sel;
                d->view.paste(false);
                doc::Sel after = d->view.sel;
                d->view.setSelection(doc::Sel(before.start(), after.focus), false);
                runCleanup(false);
            }
            break;
        case CmdSelectAllText: if (d) d->view.selectAll(); break;
        case CmdFindDlg: findOpen = true; replaceOpen = false; ctx.requestFocus(makeId("find-field")); break;
        case CmdReplaceDlg: findOpen = true; replaceOpen = true; ctx.requestFocus(makeId("find-field")); break;
        case CmdInsertSeparator: if (d) d->view.insertBlock(doc::BlockKind::Separator); break;
        case CmdInsertPageBreak: if (d) d->view.insertBlock(doc::BlockKind::PageBreak); break;
        case CmdInsertSoftHyphen: if (d) d->view.typeText(u"\u00AD"); break;
        case CmdInsertNbHyphen: if (d) d->view.typeText(u"\u2011"); break;
        case CmdInsertNbSpace: if (d) d->view.typeText(u"\u00A0"); break;
        case CmdFmtBold: if (d) d->view.toggleChar(&doc::CharFmt::bold); break;
        case CmdFmtItalic: if (d) d->view.toggleChar(&doc::CharFmt::italic); break;
        case CmdFmtUnderline: if (d) d->view.toggleChar(&doc::CharFmt::underline); break;
        case CmdFmtStrike: if (d) d->view.toggleChar(&doc::CharFmt::strike); break;
        case CmdFmtParagraph: if (d) showDialog(makeParagraphDialog(*this, *d)); break;
        case CmdFmtHyphenation: if (d) d->view.apply(doc::editHyphenation(d->doc, !d->doc.autoHyphen)); break;
        case CmdRuleDialog: if (d) showDialog(makeRuleDialog(*this, *d)); break;
        case CmdCellsDialog: if (d && d->view.inTable()) showDialog(makeCellsDialog(*this, *d)); break;
        case CmdFmtPageSetup: if (d) showDialog(makePageSetupDialog(*this, *d, d->view.sectionAtCaret())); break;
        case CmdFmtLandscape:
        case CmdFmtPortrait:
            if (d) {
                doc::SectionProps sp = d->doc.firstSection;
                sp.landscape = cmd == CmdFmtLandscape;
                d->view.apply(doc::editSection(d->doc, sp));
            }
            break;
        case CmdToolCleanText: runCleanup(true); break;
        case CmdToolCleanKeep: runCleanup(false); break;
        case CmdToolCleanDlg: if (d) showDialog(makeCleanupDialog(*this, *d)); break;
        case CmdToolListsToDash: runListsToDash(); break;
        case CmdToolProperties: propertiesOpen = !propertiesOpen; if (propertiesOpen) facsimileOpen = false; break;
        case CmdInsertImage: insertImageFromFile(); break;
        case CmdPdfToDoc:
            if (active() && active()->pdfMode && active()->pdfDoc) showDialog(makePdfConvertDialog(*this, *active()));
            break;
        case CmdPrintDlg:
            if (d) {
                OpenDoc* od = d;
                later([this, od] {
                    doc::Document out = od->doc;
                    editor::PrintResult r = editor::printDocument(hwnd, out, profileFor(out), gfx, od->pdfMode ? od->view.visiblePage() + 1 : od->view.currentPage(),
                                                                  od->title, od->view.pageBackground);
                    if (r.cancelled) return;
                    if (r.ok) showToast(trf(S::Printed, std::to_wstring(r.pages)) + L" \u00B7 " + r.printer);
                    else showToast(tr(S::PrintFailed), true);
                });
            }
            break;
        case CmdInsertFacsimile: facsimileOpen = !facsimileOpen; if (facsimileOpen) propertiesOpen = false; break;
        case CmdFloatFront: if (d) d->view.setFloatBehind(false); break;
        case CmdFloatBehind: if (d) d->view.setFloatBehind(true); break;
        case CmdFloatCorner:
            if (d)
                if (const doc::Float* f = d->view.selectedFloat()) d->view.setFloatFromCorner(!f->fromRight);
            break;
        case CmdFloatResetSize: if (d) d->view.resetFloatSize(); break;
        case CmdFloatSize: if (d && d->view.selectedFloat()) showDialog(makeFloatSizeDialog(*this, *d)); break;
        case CmdFloatInline: if (d) d->view.floatToInline(); break;
        case CmdFloatDelete: if (d) d->view.deleteFloat(); break;
        case CmdImageToFloat: if (d) d->view.imageToFloat(); break;
        case CmdImageResetSize: if (d) d->view.resetImageSize(); break;
        case CmdToolSpelling: {
            auto& sp = editor::speller();
            sp.enabled = !sp.enabled;
            lib.setKvInt("spell.on", sp.enabled ? 1 : 0);
            showToast(tr(sp.enabled ? S::SpellOn : S::SpellOff));
            break;
        }
        case CmdSpellAdd:
            if (!spellWord_.empty()) {
                editor::speller().addWord(spellWord_);
                lib.setKv("spell.user", editor::speller().userWordsText());
            }
            break;
        case CmdSpellIgnore: if (!spellWord_.empty()) editor::speller().ignore(spellWord_); break;
        case CmdViewInvisibles: if (d) { d->view.invisibles = !d->view.invisibles; lib.setKvInt("view.invisibles", d->view.invisibles); } break;
        case CmdViewFitWidth: if (d) d->view.zoomToWidth(); break;
        case CmdView100: if (d) d->view.setZoom(1.0f); break;
        case CmdLangEn: setLanguage(0); break;
        case CmdLangRu: setLanguage(1); break;
        case CmdViewThemeClassic: case CmdViewThemeCustom:
            if (d && !d->book) {
                doc::ProfileMode m = cmd == CmdViewThemeCustom ? doc::ProfileMode::Custom : doc::ProfileMode::Classic;
                if (d->doc.profile != m) {
                    d->view.apply(doc::editProfile(d->doc, m, d->doc.customProfile));
                    applyProfile(*d);
                }
            }
            break;
        case CmdHelpKeys: showDialog(makeKeysDialog()); break;
        case CmdHelpAbout: showDialog(makeAboutDialog()); break;
        case CmdNone: break;
        default:
            if (cmd >= CmdFloatRuleBase && cmd <= CmdFloatRuleBase + (int)doc::FloatRule::Odd && d) {
                auto rule = (doc::FloatRule)(cmd - CmdFloatRuleBase);
                if (rule == doc::FloatRule::List) showDialog(makePageListDialog(*this, *d));
                else d->view.setFloatRule(rule);
                break;
            }
            if (cmd >= CmdSpellBase && cmd < CmdSpellBase + 10 && d) {
                size_t k = (size_t)(cmd - CmdSpellBase);
                if (k < spellSuggest_.size() && spellBlock_ >= 0 && spellBlock_ < (int)d->doc.blocks.size()) {
                    d->view.setSelection(doc::Sel({spellBlock_, spellA_}, {spellBlock_, spellE_}), false);
                    d->view.typeText(spellSuggest_[k]);
                }
                break;
            }
            showToast(tr(S::NotYet));
            break;

    }
}

std::vector<MenuItem> App::menuItems(int menu) {
    std::vector<MenuItem> v;
    bool hasDoc = active() != nullptr;
    bool isSheet = hasDoc && active()->book;
    bool canEdit = hasDoc && !active()->pdfMode && !isSheet;   // PDF mode: only facsimiles, properties, save and print
    switch (menu) {
        case 0: {
            v.push_back(item(S::CmdNew, CmdNewDoc, Icon::Plus, L"Ctrl+N"));
            v.push_back(item(S::SheetNew, CmdNewSheet, Icon::Grid, nullptr));
            v.push_back(item(S::CmdOpen, CmdOpenFile, Icon::Folder, L"Ctrl+O"));
            v.push_back(item(S::CmdFromTemplate, CmdFromTemplateDlg, Icon::Book, L"Ctrl+Alt+N"));
            MenuItem rec = item(S::CmdRecent, CmdNone, Icon::Clock, nullptr, !recent_.empty());
            for (size_t i = 0; i < recent_.size() && i < 10; ++i) {
                MenuItem r;
                r.text = fileNameOf(recent_[i].path);
                r.hint = folderOf(recent_[i].path);
                r.cmd = CmdRecentBase + (int)i;
                rec.sub.push_back(r);
            }
            if (!recent_.empty()) { rec.sub.push_back(MenuItem::sep()); rec.sub.push_back(item(S::ClearRecent, CmdClearRecentList, Icon::Trash, nullptr)); }
            v.push_back(rec);
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdSave, CmdSaveDoc, Icon::Download, L"Ctrl+S", hasDoc));
            v.push_back(item(S::CmdSaveAs, CmdSaveAsDoc, Icon::Download, L"Ctrl+Shift+S", hasDoc));
            v.push_back(item(S::CmdExport, CmdExportDlg, Icon::Upload, L"Ctrl+Shift+E", hasDoc && !isSheet));
            if (hasDoc && active()->pdfMode) v.push_back(item(S::PdfEditAsDoc, CmdPdfToDoc, Icon::Sparkle, nullptr, true));
            v.push_back(item(S::CmdSaveTemplate, CmdSaveTemplateDlg, Icon::Book, nullptr, canEdit));
            v.push_back(item(S::CmdPrint, CmdPrintDlg, Icon::FileMd, L"Ctrl+P", hasDoc && !isSheet));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::TabClose, CmdCloseTab, Icon::Close, L"Ctrl+W", hasDoc));
            v.push_back(item(S::CmdExit, CmdExitApp, Icon::Close, L"Alt+F4"));
            break;
        }
        case 1:
            v.push_back(item(S::Undo, CmdUndoEdit, Icon::Return, L"Ctrl+Z", hasDoc));
            v.push_back(item(S::CmdRedo, CmdRedoEdit, Icon::Repeat, L"Ctrl+Y", hasDoc));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdCut, CmdCutSel, Icon::None, L"Ctrl+X", canEdit || isSheet));
            v.push_back(item(S::CmdCopy, CmdCopySel, Icon::Copy, L"Ctrl+C", hasDoc));
            v.push_back(item(S::CmdPaste, CmdPasteClip, Icon::None, L"Ctrl+V", canEdit || isSheet));
            v.push_back(item(S::CmdPastePlain, CmdPastePlainClip, Icon::None, L"Ctrl+Shift+V", canEdit));
            v.push_back(item(S::CmdPasteClean, CmdPasteCleanClip, Icon::Sparkle, nullptr, canEdit));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdFind, CmdFindDlg, Icon::Search, L"Ctrl+F", hasDoc && !isSheet));
            v.push_back(item(S::CmdReplace, CmdReplaceDlg, Icon::Search, L"Ctrl+H", canEdit));
            v.push_back(item(S::CmdSelectAll, CmdSelectAllText, Icon::None, L"Ctrl+A", hasDoc));
            break;
        case 2:
            v.push_back(item(S::CmdSeparator, CmdInsertSeparator, Icon::Minus, nullptr, canEdit));
            {
                // a line under a heading or above a total (ADR-0028): ready-made ones and the window
                MenuItem rule = item(S::CmdRule, CmdNone, Icon::Minus, nullptr, canEdit);
                static const S rules[] = {S::RuleBelowThin, S::RuleBelowThick, S::RuleBelowDouble, S::RuleAboveThin, S::RuleAboveThick, S::RuleNone};
                for (int i = 0; i < 6; ++i) rule.sub.push_back(item(rules[i], CmdRuleBase + i, Icon::None, nullptr));
                rule.sub.push_back(MenuItem::sep());
                rule.sub.push_back(item(S::CmdRuleDlg, CmdRuleDialog, Icon::None, nullptr));
                v.push_back(rule);
            }
            v.push_back(item(S::CmdPageBreak, CmdInsertPageBreak, Icon::None, L"Ctrl+Enter", canEdit));
            {
                // what keeps words together or lets them break: there is no automatic hyphenation (ADR-0027)
                MenuItem sp = item(S::CmdSpecial, CmdNone, Icon::None, nullptr, canEdit);
                sp.sub = {item(S::CmdSoftHyphen, CmdInsertSoftHyphen, Icon::None, L"Ctrl+Alt+-", canEdit),
                          item(S::CmdNbHyphen, CmdInsertNbHyphen, Icon::None, L"Ctrl+Shift+-", canEdit),
                          item(S::CmdNbSpace, CmdInsertNbSpace, Icon::None, L"Ctrl+Shift+Space", canEdit)};
                v.push_back(sp);
            }
            v.push_back(item(S::CmdTable, CmdInsertTable, Icon::Grid, nullptr, canEdit));
            v.push_back(item(S::CmdHeaderFooter, CmdInsertHeaderFooter, Icon::HeaderFooter, nullptr, canEdit));
            v.push_back(item(S::CmdImage, CmdInsertImage, Icon::Image, nullptr, canEdit));
            v.push_back(item(S::CmdFacsimile, CmdInsertFacsimile, Icon::Stamp, nullptr, hasDoc));
            break;
        case 3: {
            v.push_back(item(S::CmdBold, CmdFmtBold, Icon::None, L"Ctrl+B", canEdit || isSheet));
            v.push_back(item(S::CmdItalic, CmdFmtItalic, Icon::None, L"Ctrl+I", canEdit || isSheet));
            v.push_back(item(S::CmdUnderline, CmdFmtUnderline, Icon::None, L"Ctrl+U", canEdit || isSheet));
            v.push_back(item(S::CmdStrike, CmdFmtStrike, Icon::None, L"Ctrl+Shift+5", canEdit || isSheet));
            v.push_back(MenuItem::sep());
            MenuItem st = item(S::TipStyle, CmdNone, Icon::None, nullptr, canEdit);
            st.text = tr(S::StyleNormal) + std::wstring(L"…");
            static const S names[] = {S::StyleNormal, S::StyleTitle, S::StyleH1, S::StyleH2, S::StyleH3, S::StyleH4, S::StyleH5,
                                      S::StyleH6, S::StyleQuote, S::StyleCode};
            for (int i = 0; i < (int)doc::StyleId::Count; ++i) st.sub.push_back(item(names[i], CmdStyleBase + i, Icon::None, nullptr));
            v.push_back(st);
            {
                // line spacing of the paragraph at the caret, then everything else about the paragraph
                MenuItem ls = item(S::CmdLineSpacing, CmdNone, Icon::None, nullptr, canEdit);
                int cur = 0;
                if (OpenDoc* od = active())
                    if (const doc::Block* cb = od->view.caretBlock()) cur = doc::resolvePara(od->view.profile(), *cb).lineSpacing;
                for (int i = 0; i < (int)std::size(kLineSpacings); ++i) {
                    MenuItem m = item(S::CmdLineSpacing, CmdLineSpacingBase + i, Icon::None, i == 0 ? L"Ctrl+1" : i == 2 ? L"Ctrl+5" : i == 3 ? L"Ctrl+2" : nullptr);
                    m.text = lineSpacingLabel(kLineSpacings[i]);
                    m.checked = cur == kLineSpacings[i];
                    ls.sub.push_back(m);
                }
                v.push_back(ls);
                v.push_back(item(S::CmdParagraph, CmdFmtParagraph, Icon::None, nullptr, canEdit));
                OpenDoc* od = active();
                {
                    // for the whole document, off in a new one, as in Word (ADR-0029)
                    MenuItem hy = item(S::CmdHyphenation, CmdFmtHyphenation, Icon::None, nullptr, canEdit);
                    hy.checked = od && od->doc.autoHyphen;
                    v.push_back(hy);
                }
                v.push_back(tableBordersMenu(canEdit && od && od->view.inTable()));
            }
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdPageSetup, CmdFmtPageSetup, Icon::None, nullptr, canEdit));
            MenuItem orient = item(S::CmdOrientation, CmdNone, Icon::None, nullptr, canEdit);
            orient.sub.push_back(item(S::CmdOrientation, CmdFmtPortrait, Icon::None, nullptr));
            orient.sub.back().text = lang() == Lang::Ru ? L"Книжная" : L"Portrait";
            orient.sub.push_back(item(S::CmdOrientation, CmdFmtLandscape, Icon::None, nullptr));
            orient.sub.back().text = lang() == Lang::Ru ? L"Альбомная" : L"Landscape";
            v.push_back(orient);
            break;
        }
        case 4:
            v.push_back(item(S::CmdCleanText, CmdToolCleanText, Icon::Sparkle, L"Ctrl+Alt+T", canEdit));
            v.push_back(item(S::CmdCleanKeep, CmdToolCleanKeep, Icon::Sparkle, L"Ctrl+Alt+K", canEdit));
            v.push_back(item(S::CmdCleanDialog, CmdToolCleanDlg, Icon::Sliders, nullptr, canEdit));
            v.push_back(item(S::CmdListsToDash, CmdToolListsToDash, Icon::List, L"Ctrl+Alt+D", canEdit));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdProperties, CmdToolProperties, Icon::Tag, nullptr, hasDoc));
            {
                MenuItem sp = item(S::CmdSpelling, CmdToolSpelling, Icon::Check, L"F7", true);
                sp.checked = editor::speller().enabled;
                v.push_back(sp);
            }
            v.push_back(item(S::CmdTemplates, CmdToolTemplates, Icon::Book, nullptr));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdSettings, CmdToolSettings, Icon::Sliders, L"Ctrl+,"));
            break;
        case 5: {
            MenuItem inv = item(S::CmdInvisibles, CmdViewInvisibles, Icon::Eye, L"Ctrl+Shift+8", hasDoc);
            inv.checked = active() && active()->view.invisibles;
            v.push_back(inv);
            MenuItem zoom = item(S::CmdZoom, CmdNone, Icon::Search, nullptr, hasDoc);
            zoom.sub.push_back(item(S::CmdZoom, CmdView100, Icon::None, L"Ctrl+0"));
            zoom.sub.back().text = L"100%";
            zoom.sub.push_back(item(S::CmdZoom, CmdViewFitWidth, Icon::None, nullptr));
            zoom.sub.back().text = lang() == Lang::Ru ? L"По ширине" : L"Fit width";
            v.push_back(zoom);
            {
                // the look of the sheet: white Classic or the dark theme (colours only)
                bool isDoc = hasDoc && !isSheet;
                bool dark = isDoc && active()->doc.profile == doc::ProfileMode::Custom;
                MenuItem th = item(S::CmdTheme, CmdNone, Icon::Layers, nullptr, isDoc);
                MenuItem cl = item(S::ProfileClassic, CmdViewThemeClassic, Icon::None, nullptr, isDoc);
                cl.checked = isDoc && !dark;
                MenuItem cu = item(S::ProfileNordic, CmdViewThemeCustom, Icon::None, nullptr, isDoc);
                if (!custom_.name.empty()) cu.text = fromUtf8(custom_.name);
                cu.checked = dark;
                th.sub = {cl, cu};
                v.push_back(th);
            }
            v.push_back(MenuItem::sep());
            MenuItem langM = item(S::CmdLanguage, CmdNone, Icon::Globe, nullptr);
            MenuItem en = item(S::LangEnglish, CmdLangEn, Icon::None, nullptr);
            en.checked = lang_ == 0;
            MenuItem ru = item(S::LangRussian, CmdLangRu, Icon::None, nullptr);
            ru.checked = lang_ == 1;
            langM.sub = {en, ru};
            v.push_back(langM);
            break;
        }
        case 6:
            v.push_back(item(S::CmdKeys, CmdHelpKeys, Icon::Key, L"F1"));
            v.push_back(MenuItem::sep());
            v.push_back(item(S::CmdAbout, CmdHelpAbout, Icon::Feather, nullptr));
            break;
    }
    return v;
}

void App::handleMenus() {
    for (int i = 0; i < kMenuCount; ++i) {
        int cmd = 0;
        if (ctx.takeMenuResult(makeId("menu", (Id)i + 1), cmd)) runCommand(cmd);
    }
    int cmd = 0;
    if (ctx.takeMenuResult(makeId("recent-menu"), cmd) && recentMenuPath_ >= 0 && recentMenuPath_ < (int)recent_.size()) {
        if (cmd == 1) openFiles({recent_[(size_t)recentMenuPath_].path});
        if (cmd == 2) { lib.removeRecent(recent_[(size_t)recentMenuPath_].path); recentDirty_ = true; }
    }
    if (ctx.takeMenuResult(makeId("doc-menu"), cmd)) runCommand(cmd);
}

void App::handleShortcuts() {
    if (dialog || ctx.popupOpen()) return;
    bool altGr = (GetKeyState(VK_RMENU) & 0x8000) != 0;
    std::vector<unsigned> rest;
    for (unsigned k : ctx.in.keys) {
        bool c = ctx.in.ctrl, a = ctx.in.alt && !altGr, s = ctx.in.shift;
        int cmd = 0;
        if (c && !a && !s && k == 'O') cmd = CmdOpenFile;
        else if (c && !a && !s && k == 'N') cmd = CmdNewDoc;
        else if (c && a && k == 'N') cmd = CmdFromTemplateDlg;
        else if (c && !a && !s && k == 'S') cmd = CmdSaveDoc;
        else if (c && !a && s && k == 'S') cmd = CmdSaveAsDoc;
        else if (c && !a && s && k == 'E') cmd = CmdExportDlg;
        else if (c && !a && !s && k == 'W') cmd = CmdCloseTab;
        else if (c && !a && !s && k == 'F') cmd = CmdFindDlg;
        else if (c && !a && !s && k == 'P') cmd = CmdPrintDlg;
        else if (c && !a && !s && k == 'H') cmd = CmdReplaceDlg;
        else if (c && a && k == 'T') cmd = CmdToolCleanText;
        else if (c && a && k == 'K') cmd = CmdToolCleanKeep;
        else if (c && a && k == 'D') cmd = CmdToolListsToDash;
        else if (c && s && !a && k == '8') cmd = CmdViewInvisibles;
        else if (c && s && !a && k == 'T') {
            auto closed = session.list(false);
            for (auto& sd : closed) if (!sd.open) { restoreSessionDoc(sd.id); break; }
            continue;
        } else if (c && k == VK_TAB && !docs_.empty()) {
            int n = (int)docs_.size();
            activate(((activeIdx_ < 0 ? 0 : activeIdx_) + (s ? n - 1 : 1)) % n);
            continue;
        } else if (k == VK_F1) cmd = CmdHelpKeys;
        else if (k == VK_F7 && !c && !a && !s) cmd = CmdToolSpelling;
        else if (c && !a && !s && k == VK_OEM_COMMA) cmd = CmdToolSettings;
        if (cmd) runCommand(cmd);
        else rest.push_back(k);
    }
    ctx.in.keys = rest;
}

// ---------------------------------------------------------------- dialogs and toasts

void App::showDialog(std::unique_ptr<Dialog> d) {
    ctx.closePopup();
    dialog = std::move(d);
    ctx.snap(makeId("dialog-anim", 0), 0);
    ctx.focus = 0;
}

void App::showToast(const std::wstring& text, bool error) {
    toast_ = {};
    toast_.text = text;
    toast_.error = error;
    toast_.until = frameClock(ctx.time) + (error ? 6.0 : 4.0);
    ctx.snap(makeId("toast-anim", 0), 0);
    ctx.repaint = true;
}

void App::showToastAction(const std::wstring& text, const std::wstring& label, std::function<void()> fn) {
    showToast(text);
    toast_.actionLabel = label;
    toast_.action = std::move(fn);
    toast_.until = frameClock(ctx.time) + 7;
}

void App::drawDialog() {
    if (!dialog) return;
    float W = gfx.widthDip(), H = gfx.heightDip();
    ctx.setLayer(20);
    float t = ctx.anim(makeId("dialog-anim", 0), 1.0f, 20);
    gfx.fill({0, 0, W, H}, scrim.withAlpha(scrim.a * t));
    float dw = std::min(dialog->width(), W - 32), dh = std::min(dialog->height(*this), H - 48);
    Rect r{std::round((W - dw) / 2), std::round((H - dh) / 2 + (1 - t) * 14), dw, dh};
    gfx.pushOpacity(t);
    gfx.shadow(r, radiusL, 34, 1.0f);
    gfx.fillRound(r, radiusL, night2);
    gfx.strokeRound(r, radiusL, hairlineStrong);
    dialog->draw(*this, ctx, r);
    gfx.popOpacity();
    if (dialog && ctx.consumeKey(VK_ESCAPE)) dialog->done = true;
    if (dialog && dialog->done) { dialog.reset(); ctx.focus = 0; ctx.closePopup(); }
}

void App::drawToast() {
    if (toast_.text.empty()) return;
    if (ctx.time > toast_.until) { toast_ = {}; return; }
    // a toast is not modal: it blocks only its own rectangle, the editor stays live underneath
    int keepLayer = ctx.layer;
    ctx.layer = 15;
    float t = ctx.anim(makeId("toast-anim", 0), 1.0f, 18);
    float W = gfx.widthDip(), H = gfx.heightDip();
    float tw = std::min(W - 260, gfx.measure(toast_.text, Font::Body));
    float uw = toast_.actionLabel.empty() ? 0 : gfx.measure(toast_.actionLabel, Font::BodyStrong) + 36;
    float w = tw + 56 + uw, h = 46;
    Rect r{std::round((W - w) / 2), H - 44 - h + (1 - t) * 16, w, h};
    gfx.pushOpacity(t);
    gfx.shadow(r, 12, 20, 0.9f);
    gfx.fillRound(r, 12, night4);
    gfx.strokeRound(r, 12, hairlineStrong);
    gfx.icon(toast_.error ? Icon::Info : Icon::Check, {r.x + 14, r.cy() - 9, 18, 18}, toast_.error ? red : green);
    gfx.text(toast_.text, {r.x + 40, r.y, tw + 4, h}, Font::Body, snow1);
    if (!toast_.actionLabel.empty()) {
        Rect ub{r.r() - uw - 6, r.y + 6, uw, h - 12};
        if (button(ctx, makeId("toast-btn"), ub, toast_.actionLabel, Btn::Ghost)) {
            // after the frame, like every other command that may open a window or change the document:
            // the action never runs in the middle of drawing this toast
            auto fn = toast_.action;
            toast_ = {};
            if (fn) later(std::move(fn));
        }
    }
    gfx.popOpacity();
    ctx.block(r);
    ctx.layer = keepLayer;
    ctx.repaint = true;
}

// ---------------------------------------------------------------- frame

void App::frame() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    ctx.beginFrame((double)c.QuadPart / (double)f.QuadPart);
    if (!gfx.begin(night0)) { ctx.endFrame(); return; }
    if (recentDirty_) reloadRecent();
    float W = gfx.widthDip(), H = gfx.heightDip();
    bool dialogBefore = (bool)dialog;
    handleMenus();
    handleShortcuts();
    Rect body{0, titleBarH, W, H - titleBarH};
    if (active()) drawEditor(body);
    else drawStart(body);
    drawToast();
    drawTitleBar({0, 0, W, titleBarH});
    drawDialog();
    ctx.drawPopups();
    ctx.drawTooltip();
    if ((bool)dialog != dialogBefore) ctx.repaint = true;
    ctx.endFrame();
    gfx.end();
    if (deferred_) {
        auto fn = std::move(deferred_);
        deferred_ = nullptr;
        fn();
        ctx.repaint = true;
    }
}

void App::drawTitleBar(const Rect& r) {
    float bw = 46;
    Rect closeR{r.r() - bw, r.y, bw, r.h}, maxR{closeR.x - bw, r.y, bw, r.h}, minR{maxR.x - bw, r.y, bw, r.h};
    auto winBtn = [&](const Rect& b, Icon ic, Id id, bool danger) -> bool {
        bool over = b.contains(ctx.in.mx, ctx.in.my) && !ctx.popupOpen();
        if (over && ctx.in.pressed) ctx.active = id;
        bool clicked = over && ctx.in.released && (ctx.active == id || b.contains(ctx.in.downX, ctx.in.downY));
        float h = ctx.anim(makeId(id, 1), over ? 1.0f : 0.0f, 24);
        if (h > 0.01f) gfx.fill(b, danger ? rgb(0xC42B1C, h) : night3.withAlpha(h));
        gfx.icon(ic, {b.cx() - 8, b.cy() - 8, 16, 16}, danger && h > 0.5f ? snow1 : snow2, 1.2f);
        ctx.captionExclusions.push_back(b);
        if (clicked) ctx.consumeMouse();
        return clicked;
    };
    if (winBtn(closeR, Icon::WinClose, makeId("win-close"), true)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    // Posted, not ShowWindow: ShowWindow sizes the window right away, inside this frame, and the frame went
    // on drawing the title bar on a render target that had just been resized (crash on Minimize).
    if (winBtn(maxR, maximized ? Icon::WinRestore : Icon::WinMax, makeId("win-max"), false))
        PostMessageW(hwnd, WM_SYSCOMMAND, maximized ? SC_RESTORE : SC_MAXIMIZE, 0);
    if (winBtn(minR, Icon::WinMin, makeId("win-min"), false)) PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);

    int keepLayer = ctx.layer;
    ctx.setLayer(dialog ? 20 : 0);
    float x = r.x + 10;
    // home: start screen
    Rect home{x, r.y + 7, 30, 30};
    if (iconButton(ctx, makeId("tb-home"), home, Icon::Feather, activeIdx_ < 0 ? look.accent : snow2, activeIdx_ < 0, 16)) activate(-1);
    ctx.tooltip(home, tr(S::AppName));
    ctx.captionExclusions.push_back(home);
    x += 36;
    int openIdx = -1;
    for (int i = 0; i < kMenuCount; ++i)
        if (ctx.popupOpenFor(makeId("menu", (Id)i + 1))) openIdx = i;
    for (int i = 0; i < kMenuCount; ++i) {
        std::wstring t = tr(kMenuTitles[i]);
        float w = gfx.measure(t, Font::Small) + 18;
        Rect b{x, r.y + 8, w, r.h - 16};
        Id id = makeId("menu", (Id)i + 1);
        bool over = ctx.in.mx >= b.x && ctx.in.mx < b.r() && ctx.in.my >= b.y && ctx.in.my < b.b();
        float h = ctx.anim(makeId(id, 7), (over || openIdx == i) ? 1.0f : 0.0f, 24);
        if (openIdx == i) gfx.fillRound(b, radiusS, night3);
        else if (h > 0.01f) gfx.fillRound(b, radiusS, night3.withAlpha(h));
        gfx.text(t, b, Font::Small, openIdx == i || over ? snow1 : snow2, Align::Center);
        ctx.captionExclusions.push_back(b);
        bool clicked = over && ctx.in.pressed && !dialog;
        bool hoverSwitch = over && openIdx >= 0 && openIdx != i;
        if ((clicked && openIdx != i) || hoverSwitch) {
            ctx.consumeMouse();
            ctx.openMenu(id, b.x, b.b() + 4, menuItems(i));
        } else if (clicked && openIdx == i) {
            ctx.consumeMouse();
            ctx.closePopup();
        }
        x += w + 1;
    }
    // document tabs
    x += 12;
    float tabsRight = minR.x - 40;
    int n = (int)docs_.size();
    // Tabs shrink to fit (down to a dot and a few letters); when even that is too many, the row starts
    // late enough to show the active one. Before, tabs past the edge of a narrow window were not drawn
    // at all, the active one included.
    float tabW = n ? std::clamp((tabsRight - x) / n, 48.0f, 220.0f) : 0;
    int fits = tabW > 0 ? std::max(1, (int)((tabsRight - x + 4) / tabW)) : 0;
    int firstTab = std::clamp(activeIdx_ - fits + 1, 0, std::max(0, n - fits));
    for (int i = firstTab; i < n; ++i) {
        OpenDoc& d = *docs_[(size_t)i];
        Rect tb{x, r.y + 6, tabW - 4, r.h - 6};
        if (tb.r() > tabsRight + 4) break;
        Id id = makeId("tab", (Id)(i + 1));
        bool sel = i == activeIdx_;
        bool over = ctx.mouseOver(tb);
        float h = ctx.anim(id, (over || sel) ? 1.0f : 0.0f, 22);
        Rect shape{tb.x, tb.y, tb.w, tb.h + 8};
        gfx.pushClip(tb);
        if (sel) gfx.fillRound(shape, radiusS, night2);
        else if (h > 0.01f) gfx.fillRound(shape, radiusS, night2.withAlpha(0.6f * h));
        gfx.popClip();
        float tx = tb.x + 10;
        if (d.dirtyFile) { gfx.circle(tx + 3, tb.cy(), 3, look.accent); tx += 12; }
        Rect cr{tb.r() - 26, tb.cy() - 10, 20, 20};
        bool closeBtn = tb.w >= 80;   // a narrow tab keeps its title; once active it closes with Ctrl+W
        if (!d.templateId.empty()) {
            std::wstring badge = tr(S::TplBadge);
            float bw2 = gfx.measure(badge, Font::Tiny) + 10;
            gfx.fillRound({tx, tb.cy() - 8, bw2, 16}, 4, purple.withAlpha(0.25f));
            gfx.text(badge, {tx, tb.cy() - 8, bw2, 16}, Font::Tiny, purple, Align::Center);
            tx += bw2 + 6;
        }
        gfx.text(d.title, {tx, tb.y, (closeBtn ? cr.x : tb.r() - 4) - tx - 2, tb.h}, Font::Small, sel ? snow1 : snow2);
        ctx.captionExclusions.push_back(tb);
        if (closeBtn && (over || sel) && iconButton(ctx, makeId(id, 2), cr, Icon::Close, snow3, false, 12)) { later([this, i] { closeTab(i); }); continue; }
        if (over && ctx.in.pressed) { activate(i); ctx.consumeMouse(); }
        ctx.tooltip(tb, d.path.empty() ? d.title : d.path);
        x += tabW;
    }
    Rect plus{std::min(x + 2, tabsRight), r.y + 9, 26, 26};
    if (iconButton(ctx, makeId("tab-new"), plus, Icon::Plus, snow3, false, 14)) runCommand(CmdNewDoc);
    ctx.tooltip(plus, std::wstring(tr(S::CmdNew)) + L"  Ctrl+N");
    ctx.captionExclusions.push_back(plus);
    ctx.setLayer(keepLayer);
}

// ---------------------------------------------------------------- About and keys dialogs

namespace {

struct AboutDialog : Dialog {
    float width() const override { return 560; }
    float height(App&) const override { return 340; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        iconBadge(c, {r.x + 28, r.y + 28, 48, 48}, Icon::Feather, frost);
        g.text(tr(S::AppName), {r.x + 92, r.y + 28, r.w - 120, 28}, Font::Title, snow1);
        g.text(std::wstring(tr(S::Version)) + L" 0.1.0", {r.x + 92, r.y + 58, r.w - 120, 20}, Font::Caption, snow3);
        float y = r.y + 100;
        float h1 = g.wrappedHeight(tr(S::AboutText), Font::Body, r.w - 56);
        g.textWrapped(tr(S::AboutText), {r.x + 28, y, r.w - 56, h1 + 4}, Font::Body, snow2);
        y += h1 + 18;
        sectionLabel(c, {r.x + 28, y, r.w - 56, 18}, tr(S::DataFolder));
        g.text(a.lib.dataDir(), {r.x + 28, y + 20, r.w - 56, 20}, Font::Caption, snow3);
        float bw = buttonWidth(c, tr(S::Close));
        if (button(c, makeId("about-close"), {r.r() - 28 - bw, r.b() - 28 - theme::buttonH, bw, theme::buttonH}, tr(S::Close), Btn::Primary))
            done = true;
    }
};

struct KeysDialog : Dialog {
    struct Row { S label; const wchar_t* keys; };
    std::vector<Row> rows() const {
        return {{S::CmdNew, L"Ctrl+N"}, {S::CmdOpen, L"Ctrl+O"}, {S::CmdSave, L"Ctrl+S"}, {S::CmdSaveAs, L"Ctrl+Shift+S"},
                {S::CmdExport, L"Ctrl+Shift+E"}, {S::TabClose, L"Ctrl+W"}, {S::CmdCleanText, L"Ctrl+Alt+T"},
                {S::CmdCleanKeep, L"Ctrl+Alt+K"}, {S::CmdListsToDash, L"Ctrl+Alt+D"}, {S::CmdPastePlain, L"Ctrl+Shift+V"},
                {S::CmdFind, L"Ctrl+F"}, {S::CmdReplace, L"Ctrl+H"}, {S::CmdInvisibles, L"Ctrl+Shift+8"},
                {S::CmdBold, L"Ctrl+B"}, {S::CmdItalic, L"Ctrl+I"}, {S::CmdUnderline, L"Ctrl+U"}, {S::StyleH1, L"Ctrl+Alt+1"},
                {S::StyleNormal, L"Ctrl+Shift+N"}, {S::CmdLineSpacing, L"Ctrl+1, Ctrl+5, Ctrl+2"}, {S::CmdPageBreak, L"Ctrl+Enter"},
                {S::CmdSoftHyphen, L"Ctrl+Alt+-"}, {S::CmdNbHyphen, L"Ctrl+Shift+-"}, {S::CmdNbSpace, L"Ctrl+Shift+Space"},
                {S::CmdZoom, L"Ctrl+0, Ctrl+wheel"}};
    }
    float width() const override { return 560; }
    float height(App&) const override { return 96 + rows().size() * 26.0f + 64; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::KeysTitle), {r.x + 28, r.y + 24, r.w - 56, 28}, Font::Subtitle, snow1);
        float y = r.y + 66;
        for (auto& row : rows()) {
            g.text(tr(row.label), {r.x + 28, y, r.w - 220, 24}, Font::Body, snow2);
            float kw = g.measure(row.keys, Font::Caption) + 16;
            Rect kb{r.r() - 28 - kw, y + 2, kw, 20};
            g.fillRound(kb, radiusS, night3);
            g.text(row.keys, kb, Font::Caption, snow1, Align::Center);
            y += 26;
        }
        float bw = buttonWidth(c, tr(S::Close));
        if (button(c, makeId("keys-close"), {r.r() - 28 - bw, r.b() - 24 - theme::buttonH, bw, theme::buttonH}, tr(S::Close), Btn::Primary))
            done = true;
    }
};

}  // namespace

std::unique_ptr<Dialog> makeAboutDialog() { return std::make_unique<AboutDialog>(); }
std::unique_ptr<Dialog> makeKeysDialog() { return std::make_unique<KeysDialog>(); }

}  // namespace sc
