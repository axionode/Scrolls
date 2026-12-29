// Dialogs: export with metadata (ADR-0010), cleanup (ADR-0007), close tab, lossy save (ADR-0009).
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

std::wstring isoToLocal(const std::string& iso) {
    SYSTEMTIME st{}, lt{};
    int Y, M, D, h = 0, m = 0, s = 0;
    if (iso.empty() || sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &s) < 3) return fromUtf8(iso);
    st.wYear = (WORD)Y; st.wMonth = (WORD)M; st.wDay = (WORD)D; st.wHour = (WORD)h; st.wMinute = (WORD)m; st.wSecond = (WORD)s;
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt)) lt = st;
    wchar_t buf[40];
    swprintf(buf, 40, L"%04u-%02u-%02u %02u:%02u:%02u", lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
    return buf;
}

bool localToIso(const std::wstring& local, std::string& iso) {
    if (local.empty()) { iso.clear(); return true; }
    int Y, M, D, h = 0, m = 0, s = 0;
    int n = swscanf(local.c_str(), L"%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &s);
    if (n < 3 || M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || m > 59 || s > 59) return false;
    SYSTEMTIME lt{}, st{};
    lt.wYear = (WORD)Y; lt.wMonth = (WORD)M; lt.wDay = (WORD)D; lt.wHour = (WORD)h; lt.wMinute = (WORD)m; lt.wSecond = (WORD)s;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &lt, &st)) return false;
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    iso = buf;
    return true;
}

std::wstring nowLocal() {
    SYSTEMTIME lt;
    GetLocalTime(&lt);
    wchar_t buf[40];
    swprintf(buf, 40, L"%04u-%02u-%02u %02u:%02u:%02u", lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
    return buf;
}

bool isDateKey(const std::string& k) { return k == "created" || k == "modified" || k == "printed"; }

struct MetaField { const char* key; S label; };
const MetaField kFields[] = {
    {"title", S::MetaTitle}, {"subject", S::MetaSubject}, {"author", S::MetaAuthor}, {"keywords", S::MetaKeywords},
    {"description", S::MetaDescription}, {"category", S::MetaCategory}, {"status", S::MetaStatus}, {"language", S::MetaLanguage},
    {"company", S::MetaCompany}, {"manager", S::MetaManager}, {"lastModifiedBy", S::MetaLastModifiedBy}, {"revision", S::MetaRevision},
    {"version", S::MetaVersion}, {"template", S::MetaTemplate}, {"created", S::MetaCreated}, {"modified", S::MetaModified},
    {"printed", S::MetaPrinted}, {"application", S::MetaApplication}, {"appVersion", S::MetaAppVersion}, {"producer", S::MetaProducer},
    {"identifier", S::MetaIdentifier}};

std::wstring documentsFolder() {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &p))) { out = p; CoTaskMemFree(p); }
    return out;
}


std::wstring pickFolder(HWND owner, const std::wstring& start) {
    IFileOpenDialog* d = nullptr;
    std::wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IShellItem* si = nullptr;
    if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&si)))) { d->SetFolder(si); si->Release(); }
    if (SUCCEEDED(d->Show(owner))) {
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

// ---------------------------------------------------------------- export

struct ExportDialog : Dialog {
    App& app;
    OpenDoc& d;
    std::vector<fmt::Format> formats = {fmt::Format::Docx, fmt::Format::Pdf, fmt::Format::Odt, fmt::Format::Rtf, fmt::Format::Html, fmt::Format::Markdown,
                                        fmt::Format::Txt, fmt::Format::Scroll};
    int fmtIdx = 0;
    std::wstring path;               // folder + name + extension, rebuilt every frame
    std::wstring folder, name;
    int profile = 0;
    bool themeColors = false, embedFonts = true, fileDates = true, saveMeta = false;
    std::map<std::string, std::wstring> values;
    std::vector<std::string> fields;
    std::map<std::string, std::wstring> fieldValues;
    std::wstring error;

    ExportDialog(App& a, OpenDoc& doc) : app(a), d(doc) {
        for (auto& f : kFields) {
            std::string v = d.doc.meta.get(f.key);
            values[f.key] = isDateKey(f.key) ? isoToLocal(v) : fromUtf8(v);
        }
        profile = d.doc.profile == doc::ProfileMode::Custom ? 1 : 0;
        fields = fmt::findFields(d.doc);
        for (auto& f : fields) fieldValues[f] = d.fieldValues.count(f) ? fromUtf8(d.fieldValues[f]) : L"";
        std::string last = app.lib.kv("export.format");
        for (size_t i = 0; i < formats.size(); ++i) if (last == fmt::formatKey(formats[i])) fmtIdx = (int)i;
        if (d.pdfMode) { formats = {fmt::Format::Pdf}; fmtIdx = 0; }   // a PDF in PDF mode stays a PDF (ADR-0024)
        updatePath();
    }
    void updatePath() {
        if (folder.empty()) {
            std::wstring base = d.path.empty() ? documentsFolder() + L"\\" + d.title : d.path;
            size_t sl = base.find_last_of(L"\\/");
            folder = sl == std::wstring::npos ? documentsFolder() : base.substr(0, sl);
            name = sl == std::wstring::npos ? base : base.substr(sl + 1);
            size_t dot = name.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0) name = name.substr(0, dot);
        }
        rebuildPath();
    }
    void rebuildPath() {
        std::wstring n = name;
        while (!n.empty() && (n.back() == L' ' || n.back() == L'.')) n.pop_back();
        path = n.empty() || folder.empty() ? std::wstring() : folder + L"\\" + n + L"." + extOf(formats[(size_t)fmtIdx]);
    }
    // one date field: a calendar for the day and three lists for hours, minutes and seconds (no typing needed)
    void dateTimeRow(Ctx& c, const char* key, const Rect& r) {
        std::wstring& v = values[key];
        Date day;
        int hh = 0, mm = 0, ss = 0;
        if (!v.empty()) {
            int Y = 0, M = 0, D = 0;
            if (swscanf(v.c_str(), L"%d-%d-%d %d:%d:%d", &Y, &M, &D, &hh, &mm, &ss) >= 3) day = Date{Y, M, D};
        }
        Date before = day;
        float dw = std::min(124.0f, r.w - 3 * 70);
        dateField(c, makeId("export-date", makeId(key)), {r.x, r.y, dw, r.h}, day, 0, L"\u2014", true);
        if (day != before) {
            if (!day.set()) { v.clear(); return; }
            if (!before.set()) {
                SYSTEMTIME lt;
                GetLocalTime(&lt);
                hh = lt.wHour; mm = lt.wMinute; ss = lt.wSecond;
            }
        }
        if (day.set()) {
            auto list = [&](const char* part, int count, int& val, float x) {
                std::vector<DropItem> items;
                for (int k = 0; k < count; ++k) { wchar_t b[4]; swprintf(b, 4, L"%02d", k); items.push_back({b}); }
                int sel = val;
                wchar_t cur[4];
                swprintf(cur, 4, L"%02d", val);
                if (dropdown(c, makeId("export-time", makeId(fromUtf8(std::string(key) + part))), {x, r.y, 64, r.h}, items, sel, cur) && sel >= 0) val = sel;
            };
            float x = r.x + dw + 8;
            list("h", 24, hh, x);
            c.g.text(L":", {x + 64, r.y, 6, r.h}, Font::Body, snow3, Align::Center);
            list("m", 60, mm, x + 70);
            c.g.text(L":", {x + 134, r.y, 6, r.h}, Font::Body, snow3, Align::Center);
            list("s", 60, ss, x + 140);
            wchar_t b[40];
            swprintf(b, 40, L"%04d-%02d-%02d %02d:%02d:%02d", day.y, day.m, day.d, hh, mm, ss);
            v = b;
        } else {
            c.g.text(tr(S::ExportDateEmpty), {r.x + dw + 10, r.y, r.w - dw - 10, r.h}, Font::Caption, snow3);
            v.clear();
        }
    }
    float width() const override { return 760; }
    float height(App& a) const override { return std::min(a.gfx.heightDip() - 48, 760.0f); }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::ExportTitle), {r.x + 28, r.y + 20, r.w - 56, 28}, Font::Subtitle, snow1);
        Rect body{r.x, r.y + 60, r.w, r.h - 60 - 72};
        float contentH = 390 + ((float)(sizeof(kFields) / sizeof(kFields[0])) + 1) / 2 * 58 + 120 + fields.size() * 44.0f;
        c.pushClip(body);
        float off = c.scrollBegin(makeId("export-scroll"), body, contentH);
        float y = body.y - off;
        float L = r.x + 28, W = r.w - 56;
        // format
        sectionLabel(c, {L, y, W, 18}, tr(S::ExportFormat));
        y += 24;
        std::vector<std::wstring> names;
        for (auto f : formats) { std::wstring n = fromUtf8(fmt::formatKey(f)); for (auto& ch : n) ch = (wchar_t)towupper(ch); names.push_back(n); }
        int nf = segmented(c, makeId("export-fmt"), {L, y, std::min(W, 560.0f), 32}, names, fmtIdx);
        if (nf != fmtIdx) { fmtIdx = nf; updatePath(); }
        g.text(filterName(formats[(size_t)fmtIdx]), {L + 572, y, W - 572, 32}, Font::Caption, snow3);
        y += 46;
        // file: folder and name are separate fields (the extension follows the format)
        sectionLabel(c, {L, y, W, 18}, tr(S::ExportFolder));
        y += 24;
        float bw = buttonWidth(c, tr(S::ExportBrowse));
        g.fillRound({L, y, W - bw - 10, 32}, radiusS + 2, night3);
        g.text(folder, {L + 12, y, W - bw - 30, 32}, Font::Small, snow2);
        if (button(c, makeId("export-browse"), {L + W - bw, y, bw, 32}, tr(S::ExportBrowse), Btn::Secondary)) {
            a.later([this, &a] {
                std::wstring f = pickFolder(a.hwnd, folder);
                if (!f.empty()) folder = f;
                rebuildPath();
            });
        }
        y += 42;
        sectionLabel(c, {L, y, W, 18}, tr(S::ExportFileName));
        y += 24;
        {
            std::wstring ext = std::wstring(L".") + extOf(formats[(size_t)fmtIdx]);
            float ew = g.measure(ext, Font::Body) + 16;
            FieldOpts fo;
            fo.maxLen = 200;
            if (textField(c, makeId("export-name"), {L, y, W - ew - 6, 32}, name, tr(S::ExportFileNameHint), fo).changed) {
                for (auto& ch : name) if (wcschr(L"\\/:*?\"<>|", ch)) ch = L'_';
            }
            g.text(ext, {L + W - ew, y, ew, 32}, Font::Body, snow3);
        }
        rebuildPath();
        y += 46;
        // look
        sectionLabel(c, {L, y, W, 18}, tr(S::ExportProfile));
        y += 24;
        std::vector<std::wstring> profs = {tr(S::ProfileClassic), fromUtf8(a.customProfile().name)};
        profile = segmented(c, makeId("export-prof"), {L, y, 240, 32}, profs, profile);
        y += 42;
        {
            // options on their own row so long labels never run past the dialog edge
            float cx = L;
            bool any = false;
            if (profile == 1 && a.customProfile().darkPaper()) {
                float w = std::min(W, g.measure(tr(S::ExportThemeColors), Font::Body) + 36);
                checkbox(c, makeId("export-theme"), {cx, y, w, 22}, themeColors, tr(S::ExportThemeColors));
                cx += w + 18;
                any = true;
            }
            if (formats[(size_t)fmtIdx] == fmt::Format::Docx) {
                float w = std::min(L + W - cx, g.measure(tr(S::ExportEmbedFonts), Font::Body) + 36);
                if (w < 120) { cx = L; y += 30; w = std::min(W, g.measure(tr(S::ExportEmbedFonts), Font::Body) + 36); }
                checkbox(c, makeId("export-fonts"), {cx, y, w, 22}, embedFonts, tr(S::ExportEmbedFonts));
                any = true;
            }
            y += any ? 40 : 8;
        }
        // metadata
        sectionLabel(c, {L, y, W, 18}, tr(S::ExportMeta));
        y += 24;
        float qx = L;
        auto quick = [&](const char* key, S label) {
            float w = buttonWidth(c, tr(label));
            bool hit = button(c, makeId(key), {qx, y, w, 30}, tr(label), Btn::Secondary);
            qx += w + 8;
            return hit;
        };
        if (quick("export-now", S::ExportDatesNow)) { values["created"] = nowLocal(); values["modified"] = values["created"]; }
        if (!d.sourceProps.empty() && quick("export-src", S::ExportFromSource)) {
            for (auto& f : kFields) {
                auto it = d.sourceProps.find(f.key);
                if (it != d.sourceProps.end()) values[f.key] = isDateKey(f.key) ? isoToLocal(it->second) : fromUtf8(it->second);
            }
        }
        if (quick("export-clear", S::ExportClearAll)) for (auto& [k, v] : values) v.clear();
        y += 40;
        g.text(tr(S::ExportEmptyHint), {L, y, W, 18}, Font::Caption, snow3);
        y += 24;
        float colW = (W - 20) / 2;
        int n = (int)(sizeof(kFields) / sizeof(kFields[0]));
        for (int i = 0; i < n; ++i) {
            float fx = L + (i % 2) * (colW + 20);
            float fy = y + (i / 2) * 58;
            g.text(tr(kFields[i].label), {fx, fy, colW, 18}, Font::Caption, snow3);
            if (isDateKey(kFields[i].key)) { dateTimeRow(c, kFields[i].key, {fx, fy + 20, colW, 30}); continue; }
            FieldOpts fo;
            textField(c, makeId("export-meta", makeId(kFields[i].key)), {fx, fy + 20, colW, 30}, values[kFields[i].key], L"", fo);
        }
        y += ((n + 1) / 2) * 58 + 4;
        checkbox(c, makeId("export-filedates"), {L, y, W, 22}, fileDates, tr(S::ExportFileDates));
        y += 24;
        g.text(tr(S::ExportFileDatesHint), {L + 30, y, W - 30, 18}, Font::Caption, snow3);
        y += 28;
        checkbox(c, makeId("export-savemeta"), {L, y, W, 22}, saveMeta, tr(S::ExportSaveMeta));
        y += 36;
        if (!fields.empty()) {
            sectionLabel(c, {L, y, W, 18}, tr(S::ExportFields));
            y += 24;
            for (auto& f : fields) {
                g.text(fromUtf8("{" + f + "}"), {L, y, 200, 30}, Font::Body, snow2);
                textField(c, makeId("export-field", makeId(fromUtf8(f))), {L + 210, y, W - 210, 30}, fieldValues[f], L"");
                y += 40;
            }
        }
        c.scrollEnd();
        c.popClip();
        // footer
        if (!error.empty()) g.text(error, {L, r.b() - 64, W - 260, 22}, Font::Caption, red);
        float ew = buttonWidth(c, tr(S::ExportDo)), cw = buttonWidth(c, tr(S::Cancel));
        float by = r.b() - 24 - theme::buttonH;
        if (button(c, makeId("export-cancel"), {r.r() - 28 - ew - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        // the export runs after the frame: PDF drawing needs the Direct2D context outside BeginDraw/EndDraw
        if (button(c, makeId("export-do"), {r.r() - 28 - ew, by, ew, theme::buttonH}, tr(S::ExportDo), Btn::Primary)) a.later([this, &a] { run(a); });
    }
    void run(App& a) {
        doc::Meta m = d.doc.meta;
        m.fields.clear();
        for (auto& f : kFields) {
            std::wstring v = values[f.key];
            while (!v.empty() && v.back() == L' ') v.pop_back();
            if (isDateKey(f.key)) {
                std::string iso;
                if (!localToIso(v, iso)) { error = std::wstring(tr(f.label)) + L": " + tr(S::ExportBadDate); return; }
                m.set(f.key, iso);
            } else {
                m.set(f.key, toUtf8(v));
            }
        }
        if (path.empty()) { error = tr(S::ExportNoFile); return; }
        fmt::ExportStyle st;
        st.themeColors = themeColors;
        st.embedFonts = embedFonts;
        for (auto& [k, v] : fieldValues) {
            st.fields[k] = toUtf8(v);
            d.fieldValues[k] = toUtf8(v);
        }
        // export with the chosen look without touching the document
        doc::ProfileMode keep = d.doc.profile;
        d.doc.profile = profile == 1 ? doc::ProfileMode::Custom : doc::ProfileMode::Classic;
        bool ok = a.exportTo(d, formats[(size_t)fmtIdx], path, st, m, fileDates);
        d.doc.profile = keep;
        if (!ok) { error = tr(S::SaveFailed); return; }
        a.lib.setKv("export.format", fmt::formatKey(formats[(size_t)fmtIdx]));
        if (saveMeta) d.view.apply(doc::editMeta(d.doc, m));
        std::wstring p = path;
        a.showToastAction(trf(S::ExportDone, fileNameOf(p)), tr(S::ShowInFolder), [&a, p] { a.showInFolder(p); });
        done = true;
    }
};

// ---------------------------------------------------------------- cleanup

struct CleanupDialog : Dialog {
    App& app;
    OpenDoc& d;
    int mode = 0;   // 0 A, 1 B
    doc::CleanupOptions opt[2];
    doc::CleanupReport report;
    bool dirty = true;

    CleanupDialog(App& a, OpenDoc& doc) : app(a), d(doc) {
        opt[0] = doc::cleanupDefaults(true);
        opt[1] = doc::cleanupDefaults(false);
        for (int m = 0; m < 2; ++m) {
            std::string saved = app.lib.kv(m == 0 ? "cleanup.a" : "cleanup.b");
            json::Value v;
            if (!saved.empty() && json::parse(saved, v))
                for (int i = 0; i < (int)doc::Rule::Count; ++i)
                    if (const json::Value* x = v.get(doc::ruleInfo((doc::Rule)i).key)) opt[m].on[i] = x->b;
        }
    }
    void recount() {
        doc::Sel sel = d.view.sel;
        int first = 0, last = (int)d.doc.blocks.size() - 1;
        if (!sel.empty()) { first = sel.start().block; last = sel.end().block; }
        std::vector<doc::Block> range(d.doc.blocks.begin() + first, d.doc.blocks.begin() + last + 1);
        doc::Document tmp;
        tmp.nextId = d.doc.nextId;
        uint32_t lid = 1;
        report = doc::runCleanup(range, opt[mode], [](void* c) { return static_cast<doc::Document*>(c)->newId(); }, &tmp, lid).report;
        dirty = false;
    }
    float width() const override { return 640; }
    float height(App& a) const override { return std::min(a.gfx.heightDip() - 48, 780.0f); }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        if (dirty) recount();
        g.text(tr(S::CleanupTitle), {r.x + 28, r.y + 20, 200, 28}, Font::Subtitle, snow1);
        std::vector<std::wstring> modes = {tr(S::CleanupModeA), tr(S::CleanupModeB)};
        int nm = segmented(c, makeId("cl-mode"), {r.r() - 28 - 300, r.y + 18, 300, 32}, modes, mode);
        if (nm != mode) { mode = nm; dirty = true; }
        g.text(tr(S::CleanupScope), {r.x + 28, r.y + 56, r.w - 56, 20}, Font::Caption, snow3);
        Rect body{r.x, r.y + 84, r.w, r.h - 84 - 72};
        struct Group { S title; doc::Rule from, to; };
        const Group groups[] = {{S::CleanupGroupChars, doc::Rule::S1ZeroWidth, doc::Rule::S7MixedScripts},
                                {S::CleanupGroupSpaces, doc::Rule::W1MultiSpace, doc::Rule::W6LineBreaks},
                                {S::CleanupGroupParas, doc::Rule::P1Empty, doc::Rule::P3Dehyphen},
                                {S::CleanupGroupMarkup, doc::Rule::M1Markdown, doc::Rule::M4RealLists},
                                {S::CleanupGroupFormat, doc::Rule::F1CharFmt, doc::Rule::F11Classic},
                                {S::CleanupGroupTypo, doc::Rule::T1EmDash, doc::Rule::T4Ellipsis}};
        float contentH = 0;
        for (auto& gr : groups) {
            contentH += 30;
            for (int i = (int)gr.from; i <= (int)gr.to; ++i) {
                int8_t avail = mode == 0 ? doc::ruleInfo((doc::Rule)i).inA : doc::ruleInfo((doc::Rule)i).inB;
                if (avail >= 0) contentH += 30;
            }
        }
        c.pushClip(body);
        float off = c.scrollBegin(makeId("cl-scroll"), body, contentH + 10);
        float y = body.y - off;
        float L = r.x + 28, W = r.w - 56;
        for (auto& gr : groups) {
            bool any = false;
            for (int i = (int)gr.from; i <= (int)gr.to; ++i) if ((mode == 0 ? doc::ruleInfo((doc::Rule)i).inA : doc::ruleInfo((doc::Rule)i).inB) >= 0) any = true;
            if (!any) continue;
            sectionLabel(c, {L, y + 6, W, 18}, tr(gr.title));
            y += 30;
            for (int i = (int)gr.from; i <= (int)gr.to; ++i) {
                const doc::RuleInfo& ri = doc::ruleInfo((doc::Rule)i);
                if ((mode == 0 ? ri.inA : ri.inB) < 0) continue;
                // the string id is "Rule_" + key
                std::wstring label = fromUtf8(ri.key);
                for (int s = 0; s < (int)S::Count; ++s) {
                    (void)s;
                }
                S sid = S::AppName;
                static const std::pair<const char*, S> names[] = {
                    {"s1_zero_width", S::Rule_s1_zero_width}, {"s2_tags", S::Rule_s2_tags}, {"s3_bidi", S::Rule_s3_bidi},
                    {"s4_soft_hyphen", S::Rule_s4_soft_hyphen}, {"s5_controls", S::Rule_s5_controls}, {"s6_spaces", S::Rule_s6_spaces},
                    {"s7_mixed_scripts", S::Rule_s7_mixed_scripts}, {"w1_multi_space", S::Rule_w1_multi_space},
                    {"w2_edge_space", S::Rule_w2_edge_space}, {"w3_punct_space", S::Rule_w3_punct_space},
                    {"w4_tab_to_space", S::Rule_w4_tab_to_space}, {"w5_multi_tab", S::Rule_w5_multi_tab},
                    {"w6_line_breaks", S::Rule_w6_line_breaks}, {"p1_empty", S::Rule_p1_empty}, {"p2_join_lines", S::Rule_p2_join_lines},
                    {"p3_dehyphen", S::Rule_p3_dehyphen}, {"m1_markdown", S::Rule_m1_markdown}, {"m2_html", S::Rule_m2_html},
                    {"m3_typed_markers", S::Rule_m3_typed_markers}, {"m4_real_lists", S::Rule_m4_real_lists},
                    {"f1_char_fmt", S::Rule_f1_char_fmt}, {"f2_keep_sup_sub", S::Rule_f2_keep_sup_sub}, {"f3_styles", S::Rule_f3_styles},
                    {"f4_keep_headings", S::Rule_f4_keep_headings}, {"f5_para_fmt", S::Rule_f5_para_fmt}, {"f6_links", S::Rule_f6_links},
                    {"f11_classic", S::Rule_f11_classic}, {"t1_em_dash", S::Rule_t1_em_dash}, {"t2_spaced_hyphen", S::Rule_t2_spaced_hyphen},
                    {"t3_quotes", S::Rule_t3_quotes}, {"t4_ellipsis", S::Rule_t4_ellipsis}};
                for (auto& [k, s] : names) if (std::string(ri.key) == k) sid = s;
                bool on = opt[mode].on[i];
                if (checkbox(c, makeId("cl-rule", (Id)i + 1), {L, y + 3, W - 70, 22}, on, tr(sid))) {
                    opt[mode].on[i] = on;
                    dirty = true;
                }
                int n = report.count[i];
                if (n > 0 && opt[mode].on[i]) g.text(std::to_wstring(n), {L + W - 60, y, 60, 28}, Font::BodyStrong, frost, Align::Right);
                y += 30;
            }
        }
        c.scrollEnd();
        c.popClip();
        float by = r.b() - 24 - theme::buttonH;
        g.text(std::wstring(tr(S::CleanupTotal)) + L": " + std::to_wstring(report.total()), {r.x + 28, by, 300, theme::buttonH}, Font::BodyStrong, snow1);
        float aw = buttonWidth(c, tr(S::CleanupApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("cl-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("cl-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::CleanupApply), Btn::Primary)) {
            json::Value v = json::Value::obj();
            for (int i = 0; i < (int)doc::Rule::Count; ++i) v.set(doc::ruleInfo((doc::Rule)i).key, json::Value::boolean(opt[mode].on[i]));
            a.lib.setKv(mode == 0 ? "cleanup.a" : "cleanup.b", json::write(v));
            doc::CleanupOptions o = opt[mode];
            done = true;
            a.runCleanup(mode == 0, &o);
        }
    }
};

// ---------------------------------------------------------------- close and lossy

struct ChoiceDialog : Dialog {
    S title, text;
    std::vector<std::pair<S, std::function<void()>>> buttons;   // last one is primary
    float width() const override { return 520; }
    float height(App& a) const override { return 120 + a.gfx.wrappedHeight(tr(text), Font::Body, 464) + 60; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        a.gfx.text(tr(title), {r.x + 28, r.y + 22, r.w - 56, 28}, Font::Subtitle, snow1);
        float h = a.gfx.wrappedHeight(tr(text), Font::Body, r.w - 56);
        a.gfx.textWrapped(tr(text), {r.x + 28, r.y + 62, r.w - 56, h + 4}, Font::Body, snow2);
        float x = r.r() - 28;
        float by = r.b() - 24 - theme::buttonH;
        for (size_t i = buttons.size(); i-- > 0;) {
            float w = buttonWidth(c, tr(buttons[i].first));
            x -= w;
            if (button(c, makeId("choice", (Id)i + 1), {x, by, w, theme::buttonH}, tr(buttons[i].first), i + 1 == buttons.size() ? Btn::Primary : Btn::Secondary)) {
                done = true;
                if (buttons[i].second) buttons[i].second();
                return;
            }
            x -= 10;
        }
    }
};

// ---------------------------------------------------------------- insert table: pick the size on a grid

struct TableDialog : Dialog {
    OpenDoc& d;
    int rows = 3, cols = 3;
    std::wstring rowsText = L"3", colsText = L"3";
    explicit TableDialog(OpenDoc& doc) : d(doc) {}
    float width() const override { return 420; }
    float height(App&) const override { return 470; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::TblInsertTitle), {r.x + 28, r.y + 20, r.w - 56, 28}, Font::Subtitle, snow1);
        const int GC = 10, GR = 8;
        const float cell = 26, gap = 4;
        float gx = r.x + 28, gy = r.y + 64;
        float mx = c.in.mx - gx, my = c.in.my - gy;
        bool over = mx >= 0 && my >= 0 && mx < GC * (cell + gap) && my < GR * (cell + gap);
        if (over) {
            cols = std::clamp((int)(mx / (cell + gap)) + 1, 1, GC);
            rows = std::clamp((int)(my / (cell + gap)) + 1, 1, GR);
            rowsText = std::to_wstring(rows);
            colsText = std::to_wstring(cols);
            c.cursor = Cursor::Hand;
        }
        for (int y = 0; y < GR; ++y)
            for (int x = 0; x < GC; ++x) {
                Rect q{gx + x * (cell + gap), gy + y * (cell + gap), cell, cell};
                bool on = x < cols && y < rows;
                g.fillRound(q, 4, on ? look.accent.withAlpha(0.55f) : night3);
                g.strokeRound(q, 4, on ? look.accent : hairline);
            }
        float y = gy + GR * (cell + gap) + 10;
        g.text(trf(S::TblSize, std::to_wstring(rows) + L" \u00D7 " + std::to_wstring(cols)), {gx, y, 200, 24}, Font::BodyStrong, snow1);
        // exact numbers for bigger tables
        FieldOpts fo;
        fo.digitsOnly = true;
        fo.maxLen = 3;
        y += 34;
        float lw1 = g.measure(tr(S::TblRows), Font::Caption) + 8, lw2 = g.measure(tr(S::TblCols), Font::Caption) + 8;
        g.text(tr(S::TblRows), {gx, y, lw1, 28}, Font::Caption, snow3);
        if (textField(c, makeId("tbl-rows"), {gx + lw1, y, 52, 28}, rowsText, L"3", fo).changed) rows = std::clamp(_wtoi(rowsText.c_str()), 1, 200);
        g.text(tr(S::TblCols), {gx + lw1 + 70, y, lw2, 28}, Font::Caption, snow3);
        if (textField(c, makeId("tbl-cols"), {gx + lw1 + 70 + lw2, y, 52, 28}, colsText, L"3", fo).changed) cols = std::clamp(_wtoi(colsText.c_str()), 1, 40);
        bool clickedGrid = over && c.in.released && c.in.downX - gx >= 0 && c.in.downY - gy >= 0;
        float by = r.b() - 24 - theme::buttonH;
        float iw = buttonWidth(c, tr(S::TblInsert)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("tbl-cancel"), {r.r() - 28 - iw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        bool ins = button(c, makeId("tbl-insert"), {r.r() - 28 - iw, by, iw, theme::buttonH}, tr(S::TblInsert), Btn::Primary) || c.consumeKey(VK_RETURN);
        if (ins || clickedGrid) {
            int R = rows, C = cols;
            OpenDoc* od = &d;
            done = true;
            a.later([od, R, C] { od->view.insertTable(R, C); });
        }
    }
};


// ---------------------------------------------------------------- paragraph: alignment, indents, spacing, page rules

// Numbers in the fields are written the way the language writes them: "1,25" in Russian, "1.25" in English.
std::wstring numText(double v, int decimals = 2) {
    wchar_t b[32];
    swprintf(b, 32, L"%.*f", decimals, v);
    std::wstring s = b;
    if (s.find(L'.') != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    if (lang() == Lang::Ru)
        for (auto& ch : s) if (ch == L'.') ch = L',';
    return s;
}
// Reads "1,25" or "1.25"; false when the field holds no number.
bool readNum(const std::wstring& s, double& v) {
    std::wstring t;
    for (wchar_t ch : s) {
        if (ch == L' ' || ch == 0x00A0) continue;
        t += ch == L',' ? L'.' : ch;
    }
    if (t.empty()) return false;
    wchar_t* end = nullptr;
    double x = wcstod(t.c_str(), &end);
    if (!end || *end) return false;
    v = x;
    return true;
}

struct ParagraphDialog : Dialog {
    OpenDoc& d;
    // what the window shows; a value is applied only when it differs from what the window opened with, so a
    // selection of different paragraphs keeps everything the person did not touch
    struct Vals {
        int align = 0;
        std::wstring left, right, first, before, after, line;
        bool keepNext = false, keepLines = false, breakBefore = false;
        bool operator==(const Vals&) const = default;
    };
    Vals v, was;
    explicit ParagraphDialog(OpenDoc& doc) : d(doc) {
        const doc::Block* b = d.view.caretBlock();
        doc::ResolvedPara rp = b ? doc::resolvePara(d.view.profile(), *b) : doc::ResolvedPara{};
        v.align = std::clamp((int)rp.align, 0, 3);
        v.left = numText(rp.indentL / 567.0);
        v.right = numText(rp.indentR / 567.0);
        v.first = numText(rp.firstLine / 567.0);
        v.before = numText(rp.spaceBefore / 20.0, 1);
        v.after = numText(rp.spaceAfter / 20.0, 1);
        v.line = numText(rp.lineSpacing / 100.0);
        v.keepNext = rp.keepNext;
        v.keepLines = rp.keepLines;
        v.breakBefore = rp.pageBreakBefore;
        was = v;
    }
    float width() const override { return 560; }
    float height(App& a) const override {
        float hint = a.gfx.wrappedHeight(tr(S::ParaLineHint), Font::Caption, width() - 56);
        return 62 + (24 + 32 + 18) + (24 + 30 + 18) + (24 + 30 + 18) + (24 + 32 + 6 + hint + 18) + 3 * 30 + 14 + theme::buttonH + 24;
    }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        g.text(tr(S::ParaTitle), {L, y, W, 28}, Font::Subtitle, snow1);
        y += 42;
        g.text(tr(S::ParaAlign), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        std::vector<std::wstring> als{tr(S::HfAlignLeft), tr(S::HfAlignCenter), tr(S::HfAlignRight), tr(S::ParaAlignJustify)};
        v.align = segmented(c, makeId("para-align"), {L, y, W, 32}, als, v.align);
        y += 32 + 18;
        FieldOpts fo;
        fo.maxLen = 6;
        // a caption and a short number field after it; returns where the next one starts
        auto num = [&](const char* key, S label, float x, std::wstring& text) {
            float lw = g.measure(tr(label), Font::Body) + 8;
            g.text(tr(label), {x, y, lw, 30}, Font::Body, snow2);
            textField(c, makeId(key), {x + lw, y, 64, 30}, text, L"0", fo);
            return x + lw + 64 + 18;
        };
        g.text(tr(S::ParaIndents), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            float x = num("para-left", S::ParaLeft, L, v.left);
            x = num("para-right", S::ParaRight, x, v.right);
            num("para-first", S::ParaFirst, x, v.first);
        }
        y += 30 + 18;
        g.text(tr(S::ParaSpacing), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            float x = num("para-before", S::ParaBefore, L, v.before);
            num("para-after", S::ParaAfter, x, v.after);
        }
        y += 30 + 18;
        g.text(tr(S::ParaLine), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            // the usual values as buttons, and a field for any other
            static const int presets[] = {100, 115, 150, 200};
            std::vector<std::wstring> items;
            int sel = 4;
            double cur = 0;
            bool ok = readNum(v.line, cur);
            for (int i = 0; i < 4; ++i) {
                items.push_back(lineSpacingLabel(presets[i]));
                if (ok && std::lround(cur * 100) == presets[i]) sel = i;
            }
            items.push_back(tr(S::ParaLineOther));
            float fw = 70, sw = W - fw - 12;
            int pick = segmented(c, makeId("para-line"), {L, y, sw, 32}, items, sel);
            if (pick != sel && pick < 4) v.line = numText(presets[pick] / 100.0);
            if (pick != sel && pick == 4) c.requestFocus(makeId("para-line-val"));
            textField(c, makeId("para-line-val"), {L + sw + 12, y + 1, fw, 30}, v.line, L"1", fo);
        }
        y += 32 + 6;
        float hh = g.wrappedHeight(tr(S::ParaLineHint), Font::Caption, W);
        g.textWrapped(tr(S::ParaLineHint), {L, y, W, hh + 2}, Font::Caption, snow3);
        y += hh + 18;
        checkbox(c, makeId("para-kn"), {L, y, W, 22}, v.keepNext, tr(S::ParaKeepNext));
        y += 30;
        checkbox(c, makeId("para-kl"), {L, y, W, 22}, v.keepLines, tr(S::ParaKeepLines));
        y += 30;
        checkbox(c, makeId("para-pb"), {L, y, W, 22}, v.breakBefore, tr(S::ParaBreakBefore));

        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel)), rw = buttonWidth(c, tr(S::ParaReset));
        OpenDoc* od = &d;
        if (button(c, makeId("para-reset"), {L, by, rw, theme::buttonH}, tr(S::ParaReset), Btn::Ghost)) {
            // everything the paragraph sets by itself goes: it looks the way its style says again
            done = true;
            a.later([od] {
                od->view.setParaFmt([](doc::Block& b) {
                    auto tabs = b.pf.tabs;
                    b.pf = doc::ParaFmt{};
                    b.pf.tabs = tabs;
                });
            });
        }
        if (button(c, makeId("para-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        bool apply = button(c, makeId("para-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary) || c.consumeKey(VK_RETURN);
        if (apply) {
            done = true;
            if (v == was) return;
            Vals now = v, old = was;
            a.later([od, now, old] {
                od->view.setParaFmt([&](doc::Block& b) {
                    double x = 0;
                    auto twips = [&](const std::wstring& s, double unit, double lo, double hi, int32_t& out) {
                        if (readNum(s, x)) out = (int32_t)std::lround(std::clamp(x, lo, hi) * unit);
                    };
                    if (now.align != old.align) b.pf.align = (doc::Align)now.align;
                    if (now.left != old.left) twips(now.left, 567, 0, 20, b.pf.indentL);
                    if (now.right != old.right) twips(now.right, 567, 0, 20, b.pf.indentR);
                    if (now.first != old.first) twips(now.first, 567, -15, 15, b.pf.firstLine);
                    if (now.before != old.before) twips(now.before, 20, 0, 300, b.pf.spaceBefore);
                    if (now.after != old.after) twips(now.after, 20, 0, 300, b.pf.spaceAfter);
                    if (now.line != old.line) twips(now.line, 100, 0.5, 5, b.pf.lineSpacing);
                    if (now.keepNext != old.keepNext) b.pf.keepNext = now.keepNext ? 1 : 0;
                    if (now.keepLines != old.keepLines) b.pf.keepLines = now.keepLines ? 1 : 0;
                    if (now.breakBefore != old.breakBefore) b.pf.pageBreakBefore = now.breakBefore ? 1 : 0;
                });
            });
        }
    }
};

// ---------------------------------------------------------------- page setup: paper, orientation, margins

struct PageSetupDialog : Dialog {
    OpenDoc& d;
    int sect, sections;
    struct Paper { const wchar_t* name; int32_t w, h; };   // twips, short and long side
    static constexpr Paper kPapers[] = {{L"A4", 11906, 16838}, {L"A5", 8391, 11906}, {L"A3", 16838, 23811}, {L"Letter", 12240, 15840}, {L"Legal", 12240, 20160}};
    std::wstring w, h, top, bottom, left, right;
    int landscape = 0;
    bool all = true;
    PageSetupDialog(OpenDoc& doc, int sectBlock) : d(doc), sect(sectBlock) {
        const doc::SectionProps& sp = d.view.sectionProps(sectBlock);
        w = numText(std::min(sp.pageW, sp.pageH) / 567.0);
        h = numText(std::max(sp.pageW, sp.pageH) / 567.0);
        landscape = sp.landscape ? 1 : 0;
        top = numText(sp.marginT / 567.0);
        bottom = numText(sp.marginB / 567.0);
        left = numText(sp.marginL / 567.0);
        right = numText(sp.marginR / 567.0);
        sections = d.view.sectionCount();
        all = sections == 1;
    }
    float width() const override { return 600; }
    float height(App&) const override {
        return 62 + (24 + 32 + 10 + 30 + 18) + (24 + 32 + 18) + (24 + 30 + 10 + 30 + 18) + (sections > 1 ? 30 : 0) + 14 + theme::buttonH + 24;
    }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        std::wstring title = tr(S::PageTitle);
        if (sections > 1) {
            int idx = 1;
            const auto& bl = d.doc.blocks;
            for (int i = 0; i < (int)bl.size() && i <= sect; ++i) if (bl[(size_t)i].kind == doc::BlockKind::SectionBreak) ++idx;
            std::wstring part = tr(S::HfSection);
            for (const std::wstring& v : {std::to_wstring(idx), std::to_wstring(sections)}) {
                size_t k = part.find(L"%s");
                if (k != std::wstring::npos) part.replace(k, 2, v);
            }
            title += L"  \u00B7  " + part;
        }
        g.text(title, {L, y, W, 28}, Font::Subtitle, snow1);
        y += 42;
        FieldOpts fo;
        fo.maxLen = 6;
        auto num = [&](const char* key, S label, float x, std::wstring& text) {
            float lw = g.measure(tr(label), Font::Body) + 8;
            g.text(tr(label), {x, y, lw, 30}, Font::Body, snow2);
            textField(c, makeId(key), {x + lw, y, 64, 30}, text, L"0", fo);
            return x + lw + 64 + 18;
        };
        // paper: the usual sizes, or any other by its sides
        g.text(tr(S::PagePaper), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            const int n = (int)std::size(kPapers);
            std::vector<std::wstring> items;
            int sel = n;
            double cw = 0, ch = 0;
            bool ok = readNum(w, cw) && readNum(h, ch);
            for (int i = 0; i < n; ++i) {
                items.push_back(kPapers[i].name);
                if (ok && std::abs(cw * 567 - kPapers[i].w) < 15 && std::abs(ch * 567 - kPapers[i].h) < 15) sel = i;
            }
            items.push_back(tr(S::PageOther));
            int pick = segmented(c, makeId("page-paper"), {L, y, W, 32}, items, sel);
            if (pick != sel && pick < n) {
                w = numText(kPapers[pick].w / 567.0);
                h = numText(kPapers[pick].h / 567.0);
            }
            if (pick != sel && pick == n) c.requestFocus(makeId("page-w"));
        }
        y += 32 + 10;
        {
            float lw = g.measure(tr(S::PageSize), Font::Body) + 10;
            g.text(tr(S::PageSize), {L, y, lw, 30}, Font::Body, snow2);
            textField(c, makeId("page-w"), {L + lw, y, 64, 30}, w, L"21", fo);
            g.text(L"\u00D7", {L + lw + 64, y, 22, 30}, Font::Body, snow3, Align::Center);
            textField(c, makeId("page-h"), {L + lw + 86, y, 64, 30}, h, L"29,7", fo);
        }
        y += 30 + 18;
        g.text(tr(S::PageOrient), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        landscape = segmented(c, makeId("page-orient"), {L, y, 300, 32}, {tr(S::PagePortrait), tr(S::PageLandscape)}, landscape);
        y += 32 + 18;
        g.text(tr(S::PageMargins), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            float x = num("page-mt", S::PageTop, L, top);
            x = num("page-mb", S::PageBottom, x, bottom);
            x = num("page-ml", S::PageLeft, x, left);
            num("page-mr", S::PageRight, x, right);
        }
        y += 30 + 10;
        {
            // ready sets; the GOST one is what Russian business documents use (GOST R 7.0.97)
            struct Set { const char* id; S label; double t, b, l, r; };
            const Set sets[] = {{"n", S::PageMNormal, 2, 2, 2, 2}, {"w", S::PageMNarrow, 1.27, 1.27, 1.27, 1.27}, {"g", S::PageMGost, 2, 2, 3, 1}};
            float x = L;
            for (const Set& s : sets) {
                float bw = buttonWidth(c, tr(s.label));
                if (button(c, makeId("page-set", makeId(s.id)), {x, y, bw, 30}, tr(s.label), Btn::Ghost)) {
                    top = numText(s.t);
                    bottom = numText(s.b);
                    left = numText(s.l);
                    right = numText(s.r);
                }
                x += bw + 6;
            }
        }
        y += 30 + 18;
        if (sections > 1) {
            checkbox(c, makeId("page-all"), {L, y, W, 22}, all, trf(S::HfAllSections, std::to_wstring(sections)));
            y += 30;
        }
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("page-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("page-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary) || c.consumeKey(VK_RETURN)) {
            doc::SectionProps cur = d.view.sectionProps(sect);
            auto tw = [](const std::wstring& s, double lo, double hi, int32_t keep) {
                double x = 0;
                return readNum(s, x) ? (int32_t)std::lround(std::clamp(x, lo, hi) * 567) : keep;
            };
            int32_t pw = tw(w, 5, 100, std::min(cur.pageW, cur.pageH)), ph = tw(h, 5, 100, std::max(cur.pageW, cur.pageH));
            if (pw > ph) std::swap(pw, ph);
            bool land = landscape == 1;
            // the text keeps at least 3 cm in each direction, whatever the margins say
            int32_t pageWide = land ? ph : pw, pageTall = land ? pw : ph;
            int32_t maxSide = std::max(0, (pageWide - 1701) / 2), maxTop = std::max(0, (pageTall - 1701) / 2);
            int32_t mt = std::min(tw(top, 0, 50, cur.marginT), maxTop), mb = std::min(tw(bottom, 0, 50, cur.marginB), maxTop);
            int32_t ml = std::min(tw(left, 0, 50, cur.marginL), maxSide), mr = std::min(tw(right, 0, 50, cur.marginR), maxSide);
            OpenDoc* od = &d;
            int sb = sect;
            bool al = all;
            done = true;
            a.later([od, sb, al, pw, ph, land, mt, mb, ml, mr] {
                od->view.editSections(sb, al, [&](doc::SectionProps& sp) {
                    sp.pageW = pw;
                    sp.pageH = ph;
                    sp.landscape = land;
                    sp.marginT = mt;
                    sp.marginB = mb;
                    sp.marginL = ml;
                    sp.marginR = mr;
                });
            });
        }
    }
};

// Headers and footers (ADR-0013): one paragraph-like text at the top and bottom of every page plus page numbers.
// "{PAGE}" and "{PAGES}" in the text are the page number and the number of pages ("Page 3 of 12").
struct HeaderFooterDialog : Dialog {
    OpenDoc& d;
    int sect;
    int sections;
    std::wstring header, footer;
    int headerAlign = 1, footerAlign = 1;   // 0 left, 1 centre, 2 right
    int pn = 0;
    bool firstDiff = false, all = true;
    int64_t color = -1;
    bool focusFooter;
    bool focused = false;
    float areaH1 = 58, areaH2 = 58;
    HeaderFooterDialog(OpenDoc& doc, int sectBlock, bool foot) : d(doc), sect(sectBlock), focusFooter(foot) {
        const doc::SectionProps& sp = d.view.sectionProps(sectBlock);
        header = wideOf(sp.header);
        footer = wideOf(sp.footer);
        headerAlign = std::clamp((int)sp.headerAlign, 0, 2);
        footerAlign = std::clamp((int)sp.footerAlign, 0, 2);
        pn = std::clamp((int)sp.pageNumbers, 0, 3);
        firstDiff = sp.firstDifferent;
        color = sp.hfColor;
        sections = d.view.sectionCount();
        all = sections == 1;
    }
    static constexpr float kToolsH = 6 + 30 + 6 + 26;   // under a text field: the buttons row and the preview line
    float width() const override { return 640; }
    float height(App& a) const override {
        float intro = a.gfx.wrappedHeight(tr(S::HfIntro), Font::Caption, width() - 56);
        return 70 + intro + 18 + 22 + areaH1 + kToolsH + 16 + 22 + areaH2 + kToolsH + 20 + 22 + 34 + 16 + 24 + 34 + 12 + 26 + (sections > 1 ? 30 : 0) + 30 +
               theme::buttonH + 24;
    }
    // Under a text field: buttons that put a page field at the caret, the alignment, and a line that shows the result.
    void tools(App& a, Ctx& c, Id area, const char* key, float L, float W, float& y, std::wstring& text, int& align) {
        Gfx& g = a.gfx;
        y += 6;
        auto insert = [&](const std::wstring& what) {
            EditState& st = c.edit(area);
            int n = (int)text.size();
            int from = std::clamp(std::min(st.caret, st.anchor), 0, n), to = std::clamp(std::max(st.caret, st.anchor), 0, n);
            if (c.focus != area) from = to = n;   // the field was not in use: add at the end
            std::wstring w = what;
            if (from > 0 && text[(size_t)from - 1] != L' ' && text[(size_t)from - 1] != L'\n') w = L" " + w;
            text.replace((size_t)from, (size_t)(to - from), w);
            st.caret = st.anchor = from + (int)w.size();
            c.focus = area;
        };
        float x = L;
        struct Ins { const char* id; S label; std::wstring text; };
        const Ins ins[] = {{"p", S::HfInsPage, wideOf(doc::kPageField)}, {"n", S::HfInsPages, wideOf(doc::kPagesField)}, {"x", S::HfInsXofY, tr(S::HfXofYText)}};
        for (const Ins& i : ins) {
            float bw = buttonWidth(c, tr(i.label));
            if (button(c, makeId(key, makeId(i.id)), {x, y, bw, 30}, tr(i.label), Btn::Ghost)) insert(i.text);
            x += bw + 6;
        }
        float sw = std::min(250.0f, L + W - x - 8);
        std::vector<std::wstring> als{tr(S::HfAlignLeft), tr(S::HfAlignCenter), tr(S::HfAlignRight)};
        align = segmented(c, makeId(key, makeId("align")), {L + W - sw, y, sw, 30}, als, align);
        y += 30 + 6;
        // how it will look: the fields filled in, at the side it is aligned to
        Rect box{L, y, W, 26};
        g.fillRound(box, 6, night2);
        Text shown = doc::expandPageFields(toText(text), 1, std::max(1, d.view.pageCount()));
        for (auto& ch : shown) if (ch == u'\n') ch = u' ';
        ui::Align al = align == 0 ? ui::Align::Left : align == 2 ? ui::Align::Right : ui::Align::Center;
        if (shown.empty()) g.text(tr(S::HfPreviewEmpty), {box.x + 12, box.y, box.w - 24, box.h}, Font::Caption, snow3, al);
        else g.text(wideOf(shown), {box.x + 12, box.y, box.w - 24, box.h}, Font::Caption, snow2, al);
        y += 26;
    }
    static Text toText(const std::wstring& w) {
        Text t = textOfWide(w);
        // trim each line and drop empty ones at the ends
        Text out;
        size_t i = 0;
        while (i <= t.size()) {
            size_t e = t.find(u'\n', i);
            if (e == Text::npos) e = t.size();
            Text line = t.substr(i, e - i);
            for (auto& ch : line) if (ch == u'\t' || ch == u'\r') ch = u' ';
            size_t a = line.find_first_not_of(u' '), b = line.find_last_not_of(u' ');
            line = a == Text::npos ? Text() : line.substr(a, b - a + 1);
            if (!out.empty() || !line.empty()) {
                if (!out.empty()) out += u'\n';
                out += line;
            }
            i = e + 1;
        }
        while (!out.empty() && out.back() == u'\n') out.pop_back();
        return out;
    }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        std::wstring title = tr(S::HfTitle);
        if (sections > 1) {
            int idx = 1;
            const auto& bl = d.doc.blocks;
            for (int i = 0; i < (int)bl.size() && i <= sect; ++i) if (bl[(size_t)i].kind == doc::BlockKind::SectionBreak) ++idx;
            std::wstring part = tr(S::HfSection);
            for (const std::wstring& v : {std::to_wstring(idx), std::to_wstring(sections)}) {
                size_t k = part.find(L"%s");
                if (k != std::wstring::npos) part.replace(k, 2, v);
            }
            title += L"  \u00B7  " + part;
        }
        g.text(title, {L, y, W, 28}, Font::Subtitle, snow1);
        y += 42;
        float ih = g.wrappedHeight(tr(S::HfIntro), Font::Caption, W);
        g.textWrapped(tr(S::HfIntro), {L, y, W, ih + 2}, Font::Caption, snow3);
        y += ih + 18;
        AreaOpts ao;
        ao.minH = 58;
        ao.maxH = 110;
        ao.maxLen = 600;
        Id hid = makeId("hf-header"), fid = makeId("hf-footer");
        if (!focused) {
            c.requestFocus(focusFooter ? fid : hid);
            focused = true;
        }
        g.text(tr(S::HfHeader), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        areaH1 = textArea(c, hid, {L, y, W, 58}, header, tr(S::HfHeaderPh), ao).height;
        y += areaH1;
        tools(a, c, hid, "hf-h", L, W, y, header, headerAlign);
        y += 16;
        g.text(tr(S::HfFooter), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        areaH2 = textArea(c, fid, {L, y, W, 58}, footer, tr(S::HfFooterPh), ao).height;
        y += areaH2;
        tools(a, c, fid, "hf-f", L, W, y, footer, footerAlign);
        y += 20;
        g.text(tr(S::HfPageNumbers), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        std::vector<std::wstring> pns{tr(S::HfPnNone), tr(S::HfPnBottomCenter), tr(S::HfPnBottomRight), tr(S::HfPnTopRight)};
        pn = segmented(c, makeId("hf-pn"), {L, y, W, 32}, pns, pn);
        y += 32 + 16;
        // colour of the header and footer text: auto (muted text colour of the theme) or one of the usual colours
        g.text(tr(S::HfColor), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            static const uint32_t kCols[] = {0x000000, 0x404040, 0x7F7F7F, 0xC00000, 0xE36C09, 0x9C6500, 0x00703C, 0x0F6FC6, 0x1F3864, 0x7030A0};
            float aw = buttonWidth(c, tr(S::ColorAuto));
            if (button(c, makeId("hf-col-auto"), {L, y, aw, 30}, tr(S::ColorAuto), color < 0 ? Btn::Primary : Btn::Ghost)) color = -1;
            float x = L + aw + 12;
            for (int k = 0; k < 10; ++k) {
                if (swatch(c, makeId("hf-col", (Id)k), {x, y + 2, 26, 26}, rgb(kCols[k]), color == (int64_t)kCols[k])) color = kCols[k];
                x += 32;
            }
        }
        y += 34 + 12;
        checkbox(c, makeId("hf-first"), {L, y, W, 22}, firstDiff, tr(S::HfFirstDifferent));
        y += 30;
        if (sections > 1) {
            checkbox(c, makeId("hf-all"), {L, y, W, 22}, all, trf(S::HfAllSections, std::to_wstring(sections)));
            y += 30;
        }
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel)), clw = buttonWidth(c, tr(S::HfClear));
        if (button(c, makeId("hf-clear"), {L, by, clw, theme::buttonH}, tr(S::HfClear), Btn::Ghost)) {
            header.clear();
            footer.clear();
            headerAlign = footerAlign = 1;
            pn = 0;
            firstDiff = false;
            color = -1;
        }
        if (button(c, makeId("hf-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("hf-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary)) {
            OpenDoc* od = &d;
            Text h = toText(header), f = toText(footer);
            int8_t p = (int8_t)pn;
            bool fd = firstDiff, al = all;
            int sb = sect;
            int64_t col = color;
            int8_t ha = (int8_t)headerAlign, fa = (int8_t)footerAlign;
            done = true;
            a.later([od, sb, al, h, f, p, fd, col, ha, fa] { od->view.setHeaderFooter(sb, al, h, f, p, fd, col, ha, fa); });
        }
    }
};
}  // namespace

std::wstring lineSpacingLabel(int percent) {
    wchar_t b[16];
    swprintf(b, 16, percent % 10 ? L"%.2f" : L"%.1f", percent / 100.0);
    std::wstring s = b;
    if (lang() == Lang::Ru)
        for (auto& ch : s) if (ch == L'.') ch = L',';
    return s;
}

std::unique_ptr<Dialog> makeTableDialog(App&, OpenDoc& d) { return std::make_unique<TableDialog>(d); }
std::unique_ptr<Dialog> makeParagraphDialog(App&, OpenDoc& d) { return std::make_unique<ParagraphDialog>(d); }

// ---------------------------------------------------------------- lines and cell backgrounds (ADR-0028)

namespace {

const uint8_t kLineWeights[] = {4, 6, 8, 12, 18, 24, 36};   // eighths of a point: 0.5 … 4.5 pt
const auto& kLineColors = kInkPalette;
const auto& kCellFills = kFillPalette;

// Thickness, kind and colour of a line: the three rows both windows share. Returns the height it took.
struct LinePick {
    int weight = 0;        // index in kLineWeights
    int kind = 0;
    int64_t color = -1;
    void from(doc::BorderLine l, int64_t col) {
        int best = 0;
        for (int i = 0; i < (int)std::size(kLineWeights); ++i)
            if (std::abs((int)kLineWeights[i] - (int)l.w) < std::abs((int)kLineWeights[best] - (int)l.w)) best = i;
        weight = l.on() ? best : 0;
        kind = l.on() ? std::clamp((int)l.kind, 0, 3) : 0;
        color = col;
    }
    doc::BorderLine line() const { return {kLineWeights[std::clamp(weight, 0, (int)std::size(kLineWeights) - 1)], (uint8_t)kind}; }
    static float height() { return (24 + 32 + 16) * 2 + 24 + 30 + 16; }
    void draw(Ctx& c, Gfx& g, const char* key, float L, float W, float& y) {
        g.text(tr(S::LineWeight), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        std::vector<std::wstring> ws;
        for (uint8_t w8 : kLineWeights) ws.push_back(numText(w8 / 8.0));
        weight = segmented(c, makeId(key, 1), {L, y, W, 32}, ws, weight);
        y += 32 + 16;
        g.text(tr(S::LineKind), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        kind = segmented(c, makeId(key, 2), {L, y, W, 32}, {tr(S::LineSolid), tr(S::LineDouble), tr(S::LineDashed), tr(S::LineDotted)}, kind);
        y += 32 + 16;
        g.text(tr(S::LineColor), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        float aw = buttonWidth(c, tr(S::ColorAuto));
        if (button(c, makeId(key, 3), {L, y, aw, 30}, tr(S::ColorAuto), color < 0 ? Btn::Primary : Btn::Ghost)) color = -1;
        float x = L + aw + 12;
        for (int k = 0; k < (int)std::size(kLineColors); ++k) {
            if (swatch(c, makeId(key, (Id)(10 + k)), {x, y + 2, 26, 26}, rgb(kLineColors[k]), color == (int64_t)kLineColors[k])) color = kLineColors[k];
            x += 31;
        }
        y += 30 + 16;
    }
};

// a white sheet of paper with the line on it, as it will be drawn in the document
void linePreview(Gfx& g, const Rect& box, doc::BorderLine top, doc::BorderLine bottom, int64_t color) {
    g.fillRound(box, radiusS, rgb(0xFFFFFF));
    Color col = color < 0 ? rgb(0x000000) : rgb((uint32_t)color);
    Color txt = rgb(0x9AA3B2);
    float x0 = box.x + 18, x1 = box.r() - 18, my = box.y + box.h / 2;
    g.fillRound({x0, my - 3, (x1 - x0) * 0.45f, 6}, 3, txt);
    auto thick = [](doc::BorderLine l) { return l.w / 6.0f * (l.kind == 1 ? 3 : 1); };
    if (top.on()) g.rule(x0, my - 9 - thick(top) / 2, x1, my - 9 - thick(top) / 2, col, top.w / 6.0f, top.kind);
    if (bottom.on()) g.rule(x0, my + 9 + thick(bottom) / 2, x1, my + 9 + thick(bottom) / 2, col, bottom.w / 6.0f, bottom.kind);
}

struct RuleDialog : Dialog {
    OpenDoc& d;
    int where = 0;   // 0 below, 1 above, 2 both, 3 none
    LinePick pick;
    explicit RuleDialog(OpenDoc& doc) : d(doc) {
        doc::BorderLine t, b;
        int64_t col;
        d.view.paraRules(t, b, col);
        where = t.on() && b.on() ? 2 : t.on() ? 1 : 0;
        if (t.on() || b.on()) pick.from(b.on() ? b : t, col);
        else pick.from({18, 0}, -1);   // a new line starts bold: the line under a heading
    }
    float width() const override { return 560; }
    float height(App& a) const override {
        float intro = a.gfx.wrappedHeight(tr(S::RuleIntro), Font::Caption, width() - 56);
        return 62 + intro + 18 + (24 + 32 + 16) + LinePick::height() + (24 + 56 + 18) + theme::buttonH + 24;
    }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        g.text(tr(S::RuleTitle), {L, y, W, 28}, Font::Subtitle, snow1);
        y += 42;
        float ih = g.wrappedHeight(tr(S::RuleIntro), Font::Caption, W);
        g.textWrapped(tr(S::RuleIntro), {L, y, W, ih + 2}, Font::Caption, snow3);
        y += ih + 18;
        g.text(tr(S::RuleWhere), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        where = segmented(c, makeId("rule-where"), {L, y, W, 32}, {tr(S::RuleWhereBelow), tr(S::RuleWhereAbove), tr(S::RuleWhereBoth), tr(S::RuleWhereNone)}, where);
        y += 32 + 16;
        pick.draw(c, g, "rule-pick", L, W, y);
        doc::BorderLine line = pick.line();
        doc::BorderLine top = where == 1 || where == 2 ? line : doc::BorderLine{}, bottom = where == 0 || where == 2 ? line : doc::BorderLine{};
        g.text(tr(S::LinePreview), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        linePreview(g, {L, y, W, 56}, top, bottom, pick.color);
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("rule-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("rule-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary) || c.consumeKey(VK_RETURN)) {
            OpenDoc* od = &d;
            int64_t col = pick.color;
            done = true;
            a.later([od, top, bottom, col] { od->view.setParaRules(top, bottom, col); });
        }
    }
};

struct CellsDialog : Dialog {
    OpenDoc& d;
    bool multi = false, manyRows = false, manyCols = false;
    int scope = 0;
    int64_t fill = -2;   // -2 keep, -1 none
    int lines = 0;       // 0 keep, then all, outside, inside, top, bottom, left, right
    int action = 0;      // 0 draw the line, 1 remove it
    LinePick pick;
    explicit CellsDialog(OpenDoc& doc) : d(doc) {
        uint32_t t;
        int r0 = 0, r1 = 0, c0 = 0, c1 = 0;
        d.view.cellRange(t, r0, r1, c0, c1, multi);
        manyRows = r1 > r0;
        manyCols = c1 > c0;
        const doc::CellRef* cell = d.view.caretCell();
        doc::BorderLine l = cell ? (cell->bB.on() ? cell->bB : cell->bT.on() ? cell->bT : cell->bL.on() ? cell->bL : cell->bR) : doc::kThinLine;
        pick.from(l.on() ? l : doc::kThinLine, cell ? cell->lineColor(l) : -1);
    }
    float width() const override { return 660; }
    float height(App& a) const override {
        float hint = a.gfx.wrappedHeight(tr(S::CellsHint), Font::Caption, width() - 56);
        return 62 + hint + 18 + (24 + 32 + 16) + (24 + 6 * 27 + 14) + (24 + 32 + 12 + 32 + 16) + LinePick::height() + 6 + theme::buttonH + 24;
    }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        g.text(tr(S::CellsTitle), {L, y, W, 28}, Font::Subtitle, snow1);
        y += 42;
        float hh = g.wrappedHeight(tr(S::CellsHint), Font::Caption, W);
        g.textWrapped(tr(S::CellsHint), {L, y, W, hh + 2}, Font::Caption, snow3);
        y += hh + 18;
        g.text(tr(S::CellsScope), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        scope = segmented(c, makeId("cells-scope"), {L, y, W, 32},
                          {tr(multi ? S::CellsScopeSel : S::CellsScopeCell), tr(manyRows ? S::CellsScopeRows : S::CellsScopeRow),
                           tr(manyCols ? S::CellsScopeCols : S::CellsScopeCol), tr(S::CellsScopeTable)}, scope);
        y += 32 + 16;
        g.text(tr(S::CellsFill), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        {
            float kw = std::max(buttonWidth(c, tr(S::CellsKeep)), buttonWidth(c, tr(S::CellsNoFill)));
            if (button(c, makeId("cells-keep"), {L, y, kw, 30}, tr(S::CellsKeep), fill == -2 ? Btn::Primary : Btn::Ghost)) fill = -2;
            if (button(c, makeId("cells-nofill"), {L, y + 36, kw, 30}, tr(S::CellsNoFill), fill == -1 ? Btn::Primary : Btn::Ghost)) fill = -1;
            // rows of small sheets, a hue in every column: from greys and faint tints to bright and deep colours
            static const S rows[] = {S::CellsFillGrey, S::CellsFillLight, S::CellsFillPastel, S::CellsFillSoft, S::CellsFillFlat, S::CellsFillDark};
            const int NC = kFillCols;
            float gx = L + kw + 20;
            for (int k = 0; k < (int)std::size(kCellFills); ++k) {
                Rect q{gx + (k % NC) * 29.0f, y + (k / NC) * 27.0f, 26, 24};
                Id id = makeId("cells-fill", (Id)k);
                if (hoverArea(c, id, q, 4, night3)) fill = kCellFills[k];
                g.fillRound({q.x + 1, q.y + 1, 24, 22}, 3, rgb(kCellFills[k]));
                if (fill == (int64_t)kCellFills[k]) g.strokeRound({q.x - 1, q.y - 1, 28, 26}, 5, look.accent, 2.0f);
            }
            for (int k = 0; k < 6; ++k) g.text(tr(rows[k]), {gx + NC * 29 + 10, y + k * 27.0f, L + W - (gx + NC * 29 + 10), 24}, Font::Caption, snow3);
        }
        y += 6 * 27 + 14;
        g.text(tr(S::CellsLines), {L, y, W, 20}, Font::BodyStrong, snow2);
        y += 24;
        lines = segmented(c, makeId("cells-lines"), {L, y, W, 32},
                          {tr(S::CellsLinesKeep), tr(S::CellsLinesAll), tr(S::CellsLinesOuter), tr(S::CellsLinesInner), tr(S::CellsLinesTop), tr(S::CellsLinesBottom),
                           tr(S::CellsLinesLeft), tr(S::CellsLinesRight)}, lines);
        y += 32 + 12;
        g.pushOpacity(lines == 0 ? 0.45f : 1.0f);
        action = segmented(c, makeId("cells-action"), {L, y, W, 32}, {tr(S::CellsActionSet), tr(S::CellsActionClear)}, action);
        g.popOpacity();
        y += 32 + 16;
        g.pushOpacity(lines == 0 || action == 1 ? 0.45f : 1.0f);
        pick.draw(c, g, "cells-pick", L, W, y);
        g.popOpacity();
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("cells-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("cells-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary) || c.consumeKey(VK_RETURN)) {
            editor::DocView::CellLook op;
            op.scope = scope;
            op.fill = fill;
            static const int map[] = {-1, 0, 3, 6, 5, 4, 7, 8};
            op.lines = map[std::clamp(lines, 0, 7)];
            op.clear = action == 1;
            op.line = pick.line();
            op.color = pick.color;
            OpenDoc* od = &d;
            done = true;
            if (op.fill != -2 || op.lines >= 0) a.later([od, op] { od->view.tableLook(op); });
        }
    }
};

}  // namespace

std::unique_ptr<Dialog> makeRuleDialog(App&, OpenDoc& d) { return std::make_unique<RuleDialog>(d); }
std::unique_ptr<Dialog> makeCellsDialog(App&, OpenDoc& d) { return std::make_unique<CellsDialog>(d); }
std::unique_ptr<Dialog> makePageSetupDialog(App&, OpenDoc& d, int sectBlock) { return std::make_unique<PageSetupDialog>(d, sectBlock); }
std::unique_ptr<Dialog> makeHeaderFooterDialog(App&, OpenDoc& d, int sectBlock, bool focusFooter) {
    return std::make_unique<HeaderFooterDialog>(d, sectBlock, focusFooter);
}

std::unique_ptr<Dialog> makeExportDialog(App& a, OpenDoc& d) { return std::make_unique<ExportDialog>(a, d); }
std::unique_ptr<Dialog> makeCleanupDialog(App& a, OpenDoc& d) { return std::make_unique<CleanupDialog>(a, d); }

std::unique_ptr<Dialog> makeCloseDialog(App& a, int idx) {
    auto d = std::make_unique<ChoiceDialog>();
    d->title = S::CloseTitle;
    d->text = S::CloseText;
    d->buttons.push_back({S::Cancel, nullptr});
    d->buttons.push_back({S::DontSave, [&a, idx] { a.later([&a, idx] { a.closeTab(idx, true); }); }});
    d->buttons.push_back({S::CmdSave, [&a, idx] {
        a.later([&a, idx] {
            a.activate(idx);
            if (OpenDoc* od = a.active())
                if (a.saveDoc(*od, false)) a.closeTab(idx, true);
        });
    }});
    return d;
}

std::unique_ptr<Dialog> makeLossyDialog(App& a, OpenDoc& od) {
    auto d = std::make_unique<ChoiceDialog>();
    d->title = S::LossyTitle;
    d->text = S::LossyText;
    OpenDoc* p = &od;
    d->buttons.push_back({S::Cancel, nullptr});
    d->buttons.push_back({S::SaveAnyway, [&a, p] {
        a.later([&a, p] {
            fmt::ExportStyle st;
            if (a.exportTo(*p, p->format, p->path, st, p->doc.meta, false)) { p->dirtyFile = false; a.showToast(trf(S::Saved, fileNameOf(p->path))); }
            else a.showToast(tr(S::SaveFailed), true);
        });
    }});
    d->buttons.push_back({S::SaveDocx, [&a, p] {
        a.later([&a, p] {
            fmt::Format f = fmt::Format::Docx;
            std::wstring path = a.pickSave(fileNameOf(p->path), f, false);
            if (path.empty()) return;
            fmt::ExportStyle st;
            if (a.exportTo(*p, f, path, st, p->doc.meta, false)) {
                p->path = path;
                p->format = f;
                p->title = fileNameOf(path);
                p->dirtyFile = false;
                a.showToast(trf(S::Saved, p->title));
            } else {
                a.showToast(tr(S::SaveFailed), true);
            }
        });
    }});
    return d;
}

}  // namespace sc
