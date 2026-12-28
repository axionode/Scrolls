// Opening, saving and exporting files (ADR-0009, ADR-0010, ADR-0017).
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>

#include "app/app.h"
#include "editor/fonts.h"
#include "editor/pdf.h"
#include "core/text.h"

namespace sc {

namespace {

bool readFile(const std::wstring& path, Bytes& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    if (sz.QuadPart > (1LL << 31)) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    bool ok = out.empty() || (ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size());
    CloseHandle(h);
    return ok;
}

std::string extLower(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    size_t sl = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (sl != std::wstring::npos && dot < sl)) return "";
    return toUtf8(lower(path.substr(dot + 1)));
}

std::wstring stripExt(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

// local "YYYY-MM-DD HH:MM:SS" <-> UTC ISO (ADR-0010: stored in UTC, shown in local time)
bool isoToFileTime(const std::string& iso, FILETIME& ft) {
    SYSTEMTIME st{};
    int Y, M, D, h = 0, m = 0, s = 0;
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &s) < 3) return false;
    st.wYear = (WORD)Y;
    st.wMonth = (WORD)M;
    st.wDay = (WORD)D;
    st.wHour = (WORD)h;
    st.wMinute = (WORD)m;
    st.wSecond = (WORD)s;
    return SystemTimeToFileTime(&st, &ft) != 0;
}

bool hasFormatting(const doc::Document& d) {
    for (auto& b : d.blocks) {
        if (b.kind != doc::BlockKind::Paragraph) return true;
        if (b.style != doc::StyleId::Normal || b.list.kind != doc::ListKind::None || !b.pf.empty()) return true;
        for (auto& r : b.runs) if (!r.fmt.empty()) return true;
    }
    return false;
}

}  // namespace

const wchar_t* filterName(fmt::Format f) {
    switch (f) {
        case fmt::Format::Scroll: return tr(S::FilterScroll);
        case fmt::Format::Docx: return tr(S::FilterDocx);
        case fmt::Format::Markdown: return tr(S::FilterMd);
        case fmt::Format::Txt: return tr(S::FilterTxt);
        case fmt::Format::Html: return tr(S::FilterHtml);
        case fmt::Format::Pdf: return tr(S::FilterPdf);
        case fmt::Format::Rtf: return tr(S::FilterRtf);
        case fmt::Format::Odt: return tr(S::FilterOdt);
        case fmt::Format::Xlsx: return tr(S::FilterXlsx);
        case fmt::Format::Csv: return tr(S::FilterCsv);
        default: return tr(S::OpenFilterAll);
    }
}

const wchar_t* extOf(fmt::Format f) {
    switch (f) {
        case fmt::Format::Scroll: return L"scroll";
        case fmt::Format::Docx: return L"docx";
        case fmt::Format::Markdown: return L"md";
        case fmt::Format::Txt: return L"txt";
        case fmt::Format::Html: return L"html";
        case fmt::Format::Pdf: return L"pdf";
        case fmt::Format::Odt: return L"odt";
        case fmt::Format::Rtf: return L"rtf";
        case fmt::Format::Xlsx: return L"xlsx";
        case fmt::Format::Csv: return L"csv";
        default: return L"";
    }
}

static bool writable(fmt::Format f) {
    return f == fmt::Format::Docx || f == fmt::Format::Scroll || f == fmt::Format::Markdown || f == fmt::Format::Txt || f == fmt::Format::Html ||
           f == fmt::Format::Rtf || f == fmt::Format::Odt;
}

void App::openFiles(const std::vector<std::wstring>& paths) {
    for (auto& p : paths) if (!p.empty()) openOne(p);
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// The session copy holds the text; properties, traces and origin are read again from the file on disk.
void App::loadSourceInfo(OpenDoc& d) {
    if (d.path.empty()) return;
    Bytes data;
    if (!readFile(d.path, data)) return;
    fmt::Format f = fmt::sniff(data, extLower(d.path));
    fmt::ImportResult r;
    if (f == fmt::Format::Pdf) {
        // PDF mode: the page renderer and the parsed file come back from the file on disk
        if (!d.pdfMode) setupPdfMode(d, data, false);
        return;
    }
    if (f == fmt::Format::Docx) r = fmt::importDocx(data);
    else if (f == fmt::Format::Rtf) r = fmt::importRtf(data);
    else if (f == fmt::Format::Odt) r = fmt::importOdt(data);
    else if (f == fmt::Format::Doc) r = fmt::importDoc(data);
    else if (f == fmt::Format::Html) r = fmt::importHtml(std::string(data.begin(), data.end()));
    else if (f == fmt::Format::Markdown) r = fmt::importMarkdown(data);
    else return;
    if (!r.ok) return;
    d.sourceProps = r.sourceProps;
    d.traces = r.traces;
    d.origin = r.origin;
}

void App::openOne(const std::wstring& path) {
    // already open in a tab
    for (size_t i = 0; i < docs_.size(); ++i)
        if (!docs_[i]->path.empty() && lstrcmpiW(docs_[i]->path.c_str(), path.c_str()) == 0) { activate((int)i); return; }
    // an unclosed session copy with unsaved changes wins over the file on disk
    for (auto& s : unclosed)
        if (!s.path.empty() && lstrcmpiW(s.path.c_str(), path.c_str()) == 0 && s.dirtyFile) {
            restoreSessionDoc(s.id);
            showToast(tr(S::OpenedSessionCopy));
            return;
        }
    Bytes data;
    if (!readFile(path, data)) { showToast(std::wstring(tr(S::FileMissing)) + L": " + fileNameOf(path), true); return; }
    // a clean session copy of the same file is replaced by the fresh read, never listed twice
    for (size_t i = unclosed.size(); i-- > 0;)
        if (!unclosed[i].path.empty() && lstrcmpiW(unclosed[i].path.c_str(), path.c_str()) == 0) {
            session.forget(unclosed[i].id);
            unclosed.erase(unclosed.begin() + (ptrdiff_t)i);
        }
    fmt::Format f = fmt::sniff(data, extLower(path));
    fmt::ImportResult r;
    switch (f) {
        case fmt::Format::Txt: r = fmt::importText(data); break;
        case fmt::Format::Markdown: r = fmt::importMarkdown(data); break;
        case fmt::Format::Html: r = fmt::importHtml(std::string(data.begin(), data.end())); break;
        case fmt::Format::Scroll: r = fmt::importScroll(data); break;
        case fmt::Format::Docx: r = fmt::importDocx(data); break;
        case fmt::Format::Rtf: r = fmt::importRtf(data); break;
        case fmt::Format::Odt: r = fmt::importOdt(data); break;
        case fmt::Format::Doc: r = fmt::importDoc(data); break;
        case fmt::Format::Pdf: openPdf(path, data); return;
        case fmt::Format::Xlsx:
        case fmt::Format::Csv: openSheet(path, data, f); return;
        default: showToast(tr(S::OpenUnsupported), true); return;
    }
    normalizeMedia(r.doc);
    if (!r.ok) { showToast(r.error == "encrypted" ? tr(S::OpenEncrypted) : tr(S::OpenFailed), true); return; }
    lib.addRecent(path);
    recentDirty_ = true;
    if (f != fmt::Format::Scroll && f != fmt::Format::Docx && f != fmt::Format::Odt && f != fmt::Format::Rtf && f != fmt::Format::Doc)
        r.doc.profile = doc::ProfileMode::Classic;
    OpenDoc* d = newDocument(std::move(r.doc), fileNameOf(path));
    d->path = path;
    d->format = f;
    d->encoding = r.encoding.empty() ? "utf-8" : r.encoding;
    d->report = r.report;
    d->sourceProps = r.sourceProps;
    d->traces = r.traces;
    d->origin = r.origin;
    d->dirtyFile = false;
    session.snapshot(d->id, d->doc, infoOf(*d));
}

std::vector<std::wstring> App::pickOpen() {
    std::vector<std::wstring> out;
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    std::wstring docs = tr(S::OpenFilterDocs), all = tr(S::OpenFilterAll);
    COMDLG_FILTERSPEC spec[] = {
        {docs.c_str(), L"*.docx;*.dotx;*.docm;*.doc;*.odt;*.ott;*.rtf;*.md;*.markdown;*.txt;*.text;*.log;*.html;*.htm;*.pdf;*.scroll;*.xlsx;*.xlsm;*.csv;*.tsv"},
        {all.c_str(), L"*.*"}};
    d->SetFileTypes(2, spec);
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(d->Show(hwnd))) {
        IShellItemArray* arr = nullptr;
        if (SUCCEEDED(d->GetResults(&arr))) {
            DWORD n = 0;
            arr->GetCount(&n);
            for (DWORD i = 0; i < n; ++i) {
                IShellItem* it = nullptr;
                if (SUCCEEDED(arr->GetItemAt(i, &it))) {
                    PWSTR p = nullptr;
                    if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out.emplace_back(p); CoTaskMemFree(p); }
                    it->Release();
                }
            }
            arr->Release();
        }
    }
    d->Release();
    return out;
}

std::wstring App::pickSave(const std::wstring& defName, fmt::Format& f, bool allowAll) {
    std::vector<fmt::Format> fmts = {fmt::Format::Docx, fmt::Format::Odt, fmt::Format::Rtf, fmt::Format::Scroll, fmt::Format::Markdown, fmt::Format::Txt,
                                     fmt::Format::Html};
    if (!allowAll) fmts = {f};
    std::vector<std::wstring> names, pats;
    for (auto x : fmts) { names.push_back(filterName(x)); pats.push_back(std::wstring(L"*.") + extOf(x)); }
    std::vector<COMDLG_FILTERSPEC> spec;
    for (size_t i = 0; i < fmts.size(); ++i) spec.push_back({names[i].c_str(), pats[i].c_str()});
    IFileSaveDialog* d = nullptr;
    std::wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    d->SetFileTypes((UINT)spec.size(), spec.data());
    UINT idx = 1;
    for (size_t i = 0; i < fmts.size(); ++i) if (fmts[i] == f) idx = (UINT)i + 1;
    d->SetFileTypeIndex(idx);
    d->SetDefaultExtension(extOf(fmts[idx - 1]));
    d->SetFileName(stripExt(defName).c_str());
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(d->Show(hwnd))) {
        UINT chosen = 1;
        d->GetFileTypeIndex(&chosen);
        if (chosen >= 1 && chosen <= fmts.size()) f = fmts[chosen - 1];
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); }
            it->Release();
        }
    }
    d->Release();
    return out;
}

bool App::writeFile(const std::wstring& path, const Bytes& data) {
    // ADR-0017: temp file in the same folder, flush, then replace; the original never stays half written
    std::wstring tmp = path + L".scrolls-tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size());
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) return true;
    }
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

bool App::exportTo(OpenDoc& d, fmt::Format f, const std::wstring& path, const fmt::ExportStyle& style, const doc::Meta& meta, bool fileDates) {
    if (d.pdfMode) {
        // PDF mode writes PDF only: the original pages plus the pictures (ADR-0024)
        if (f != fmt::Format::Pdf) { showToast(tr(S::PdfOnlyPdf), true); return false; }
        if (!savePdf(d, path, meta, fileDates)) return false;
        if (fileDates) {
            FILETIME created{}, modified{};
            bool hc = isoToFileTime(meta.get("created"), created), hm = isoToFileTime(meta.get("modified"), modified);
            HANDLE h = (hc || hm) ? CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr) : INVALID_HANDLE_VALUE;
            if (h != INVALID_HANDLE_VALUE) { SetFileTime(h, hc ? &created : nullptr, hm ? &modified : nullptr, hm ? &modified : nullptr); CloseHandle(h); }
        }
        return true;
    }
    doc::Document out = style.fields.empty() ? d.doc : fmt::fillFields(d.doc, style.fields);
    out.meta = meta;
    fmt::ExportStyle st = style;
    st.hasProfile = true;
    st.profile = profileFor(out);
    // floats by page number land on the same pages as in Scrolls (ADR-0012)
    for (auto& pl : d.view.pagePlacements()) st.placements.push_back({pl.floatId, pl.page, pl.block});
    st.pageCount = d.view.pageCount();
    st.fontData = [](const std::string& family, bool bold, bool italic) -> const Bytes* {
        // built-in families only (OFL, embedding allowed); system fonts are never copied into files
        std::wstring fam = fromUtf8(family);
        const editor::FontAsset* best = nullptr;
        for (auto& a : editor::fonts().assets()) {
            if (a.family != fam || a.italic != italic) continue;
            bool isBold = a.weight >= 600;
            if (isBold == bold) return &a.data;
            if (!best) best = &a;
        }
        return best ? &best->data : nullptr;
    };
    Bytes data;
    switch (f) {
        case fmt::Format::Scroll: data = fmt::exportScroll(out); break;
        case fmt::Format::Docx: data = fmt::exportDocx(out, st); break;
        case fmt::Format::Odt: data = fmt::exportOdt(out, st); break;
        case fmt::Format::Rtf: { std::string s = fmt::exportRtf(out, st); data.assign(s.begin(), s.end()); break; }
        case fmt::Format::Markdown: { std::string s = fmt::exportMarkdown(out, false); data.assign(s.begin(), s.end()); break; }
        case fmt::Format::Html: { std::string s = fmt::exportHtml(out, st); data.assign(s.begin(), s.end()); break; }
        case fmt::Format::Pdf:
            // ADR-0023: drawn by the editor itself, so the PDF matches the screen
            if (!editor::exportPdf(out, st.profile, !st.themeColors, gfx, data)) return false;
            break;
        case fmt::Format::Txt: {
            fmt::Encoding e = fmt::Encoding::Utf8;
            if (d.format == fmt::Format::Txt) {
                for (auto x : {fmt::Encoding::Utf8, fmt::Encoding::Utf8Bom, fmt::Encoding::Utf16Le, fmt::Encoding::Cp1251})
                    if (d.encoding == fmt::encodingKey(x)) e = x;
            }
            data = fmt::exportText(out, e, true);
            break;
        }
        default: return false;
    }
    if (data.empty() && f != fmt::Format::Txt) return false;
    if (!writeFile(path, data)) return false;
    if (fileDates) {
        // ADR-0010: after the atomic replace, set the file times from the document dates
        FILETIME created{}, modified{};
        bool hc = isoToFileTime(meta.get("created"), created), hm = isoToFileTime(meta.get("modified"), modified);
        if (hc || hm) {
            HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                SetFileTime(h, hc ? &created : nullptr, hm ? &modified : nullptr, hm ? &modified : nullptr);
                CloseHandle(h);
            }
        }
    }
    return true;
}

bool App::saveDoc(OpenDoc& d, bool saveAs) {
    // editing a template: Ctrl+S writes the template, never a file (ADR-0011)
    if (!d.templateId.empty() && !saveAs) return saveTemplateDoc(d);
    if (d.book) return saveSheet(d, saveAs, false);   // spreadsheet mode (ADR-0026)
    if (d.pdfMode) {
        // Ctrl+S writes the PDF back in place (atomic replace); Save As picks a new name
        std::wstring path = d.path;
        if (saveAs || path.empty()) {
            fmt::Format f = fmt::Format::Pdf;
            path = pickSave(d.title, f, false);
            if (path.empty()) return false;
        }
        if (!savePdf(d, path, d.doc.meta, false)) { showToast(tr(S::SaveFailed), true); return false; }
        d.path = path;
        d.title = fileNameOf(path);
        d.dirtyFile = false;
        d.snapshotPending = true;
        Bytes fresh;
        if (readFile(path, fresh)) setupPdfMode(d, fresh, false);   // the saved file is the new original
        showToast(d.pdfDoc && d.pdfDoc->isSigned() ? trf(S::PdfSavedSigned, fileNameOf(path)) : trf(S::Saved, fileNameOf(path)));
        return true;
    }
    fmt::Format f = d.format;
    std::wstring path = d.path;
    if (saveAs || path.empty() || !writable(f)) {
        if (!writable(f)) f = fmt::Format::Docx;
        path = pickSave(d.path.empty() ? d.title : fileNameOf(d.path), f, true);
        if (path.empty()) return false;
    } else if ((f == fmt::Format::Txt || f == fmt::Format::Markdown) && hasFormatting(d.doc) && f == fmt::Format::Txt) {
        // ADR-0009: plain text cannot keep formatting
        showDialog(makeLossyDialog(*this, d));
        return false;
    }
    fmt::ExportStyle st;
    if (!exportTo(d, f, path, st, d.doc.meta, false)) { showToast(tr(S::SaveFailed), true); return false; }
    d.path = path;
    d.format = f;
    d.title = fileNameOf(path);
    d.dirtyFile = false;
    d.snapshotPending = true;
    lib.addRecent(path);
    recentDirty_ = true;
    showToastAction(trf(S::Saved, fileNameOf(path)), tr(S::ShowInFolder), [this, path] { showInFolder(path); });
    return true;
}

namespace {
// Explorer is another process: asking it to open a folder can take a moment or, when Explorer is busy or
// restarting, many seconds. The call waits on its own thread with its own COM apartment, so the window of
// Scrolls keeps drawing and answering whatever Explorer does.
struct ShellJob { std::wstring path; bool select; };
DWORD WINAPI shellJobThread(LPVOID param) {
    ShellJob* job = static_cast<ShellJob*>(param);
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        bool done = false;
        if (job->select) {
            if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(job->path.c_str())) {
                done = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0));
                ILFree(pidl);
            }
            if (!done) {
                // the file is gone (moved, renamed): its folder at least
                size_t sl = job->path.find_last_of(L"\\/");
                if (sl != std::wstring::npos) job->path.resize(sl);
            }
        }
        if (!done) ShellExecuteW(nullptr, L"open", job->path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        CoUninitialize();
    }
    delete job;
    return 0;
}
void shellJob(const std::wstring& path, bool select) {
    if (path.empty()) return;
    ShellJob* job = new ShellJob{path, select};
    HANDLE t = CreateThread(nullptr, 0, shellJobThread, job, 0, nullptr);
    if (t) CloseHandle(t);
    else delete job;
}
}  // namespace

void App::showInFolder(const std::wstring& file) { shellJob(file, true); }
void App::openFolder(const std::wstring& folder) { shellJob(folder, false); }

}  // namespace sc
