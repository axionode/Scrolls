// Pictures, floats and the facsimile library in the editor (ADR-0012).
#include <windows.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"
#include "editor/images.h"
#include "formats/image.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

// ---------------------------------------------------------------- inserting pictures

std::wstring App::pickImage() {
    std::wstring out;
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    std::wstring pics = tr(S::FilterImages), all = tr(S::OpenFilterAll);
    COMDLG_FILTERSPEC spec[] = {{pics.c_str(), L"*.png;*.jpg;*.jpeg;*.jpe;*.gif;*.bmp;*.dib;*.tif;*.tiff;*.webp;*.heic;*.heif;*.ico"},
                                {all.c_str(), L"*.*"}};
    d->SetFileTypes(2, spec);
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(d->Show(hwnd))) {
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

void App::insertImageFromFile() {
    OpenDoc* d = active();
    if (!d) return;
    std::wstring path = pickImage();
    if (path.empty()) return;
    Bytes data;
    doc::Media m;
    if (!editor::readFileBytes(path, data) || !editor::toMedia(data, m)) { showToast(tr(S::ImageFailed), true); return; }
    d->view.insertImage(m);
}

// Pictures from other files and programs come in any format; the store keeps PNG and JPEG (ADR-0012).
void App::normalizeMedia(doc::Document& d) {
    for (auto& [id, m] : d.media) {
        if (m.mime == "image/png" || m.mime == "image/jpeg") continue;
        doc::Media n;
        if (editor::toMedia(m.data, n)) m = std::move(n);
    }
}

// ---------------------------------------------------------------- float bar and menu

static const S kRuleNames[] = {S::FloatHere, S::FloatThisPage, S::FloatAll, S::FloatPages, S::FloatFirst, S::FloatLast, S::FloatAllButFirst,
                               S::FloatEven, S::FloatOdd};

std::vector<MenuItem> floatMenu(OpenDoc& d) {
    std::vector<MenuItem> items;
    const doc::Float* f = d.view.selectedFloat();
    if (!f) return items;
    MenuItem rules;
    rules.text = tr(S::FloatRepeat);
    rules.icon = Icon::Layers;
    for (int k = 0; k <= (int)doc::FloatRule::Odd; ++k) {
        MenuItem m;
        m.text = tr(kRuleNames[k]);
        if (k == (int)doc::FloatRule::List) m.text += L"…";
        m.cmd = CmdFloatRuleBase + k;
        m.checked = (int)f->rule == k;
        rules.sub.push_back(m);
    }
    items.push_back(rules);
    auto add = [&](S s, int cmd, Icon ic, bool checked = false, bool disabled = false) {
        MenuItem m;
        m.text = tr(s);
        m.cmd = cmd;
        m.icon = ic;
        m.checked = checked;
        m.disabled = disabled;
        items.push_back(m);
    };
    add(S::FloatFront, CmdFloatFront, Icon::None, !f->behind);
    add(S::FloatBehind, CmdFloatBehind, Icon::None, f->behind);
    add(S::FloatFromCorner, CmdFloatCorner, Icon::None, f->fromRight, f->rule == doc::FloatRule::Here);
    items.push_back(MenuItem::sep());
    add(S::FloatSize, CmdFloatSize, Icon::Sliders);
    add(S::FloatResetSize, CmdFloatResetSize, Icon::Repeat);
    add(S::FloatToInline, CmdFloatInline, Icon::None);
    items.push_back(MenuItem::sep());
    add(S::FloatDelete, CmdFloatDelete, Icon::Trash);
    return items;
}

void drawFloatBar(App& a, OpenDoc& d, const Rect& content) {
    Ctx& c = a.ctx;
    Gfx& g = a.gfx;
    editor::DocView& v = d.view;
    const doc::Float* f = v.selectedFloat();
    Rect fr;
    if (!f || !v.selectedFloatRect(fr)) return;
    // a small bar above the picture: where it repeats, over or under the text, delete
    std::vector<DropItem> rules;
    for (int k = 0; k <= (int)doc::FloatRule::Odd; ++k) rules.push_back({tr(kRuleNames[k]) + std::wstring(k == (int)doc::FloatRule::List ? L"…" : L"")});
    float w = 236 + 3 * 34 + 16;
    float x = std::clamp(fr.x, content.x + 8, content.r() - w - 8);
    float y = fr.y - 44;
    if (y < content.y + 6) y = std::min(content.b() - 46, fr.b() + 8);
    Rect bar{x, y, w, 38};
    // one layer above the page, so a click on the bar never reaches the document under it
    // (the document runs first in the frame and used to drop the selection before the bar saw the click)
    struct LayerUp { Ctx& c; int saved; ~LayerUp() { c.overlayLayer(saved); } } up{c, c.layer};
    c.overlayLayer(c.layer + 1);
    g.shadow(bar, radiusM, 8, 0.25f);
    g.fillRound(bar, radiusM, night2);
    g.strokeRound(bar, radiusM, hairlineStrong);
    c.block(bar);
    int sel = (int)f->rule;
    Rect dr{bar.x + 6, bar.y + 4, 236, 30};
    if (dropdown(c, makeId("float-rule"), dr, rules, sel) && sel != (int)f->rule) a.runCommand(CmdFloatRuleBase + sel);
    c.tooltip(dr, tr(S::FloatRepeat));
    float bx = dr.r() + 6;
    auto btn = [&](const char* key, Icon ic, bool on, S tip) {
        Rect r{bx, bar.y + 4, 30, 30};
        bool hit = iconButton(c, makeId(key), r, ic, on ? look.accent : snow2, on, 16);
        c.tooltip(r, tr(tip));
        bx += 34;
        return hit;
    };
    if (btn("float-layer", Icon::Layers, f->behind, f->behind ? S::FloatBehind : S::FloatFront)) a.runCommand(f->behind ? CmdFloatFront : CmdFloatBehind);
    if (btn("float-more", Icon::Sliders, false, S::FloatMore)) c.openMenu(makeId("doc-menu"), bx - 34, bar.b() + 4, floatMenu(d));
    if (btn("float-del", Icon::Trash, false, S::FloatDelete)) a.runCommand(CmdFloatDelete);
    // pages past the end of the document for "on pages 1, 3, 5-7"
    std::vector<int> miss = v.missingListPages();
    if (!miss.empty()) {
        std::wstring list;
        for (int p : miss) { if (!list.empty()) list += L", "; list += std::to_wstring(p); }
        Rect wr{bar.x, bar.b() + 4, std::max(bar.w, g.measure(trf(S::FloatMissingPages, list), Font::Caption) + 20), 24};
        g.fillRound(wr, radiusS, night3);
        g.text(trf(S::FloatMissingPages, list), wr.inset(10, 0), Font::Caption, yellow);
    }
}

// ---------------------------------------------------------------- small dialogs

namespace {

struct PageListDialog : Dialog {
    OpenDoc& d;
    std::wstring text;
    explicit PageListDialog(OpenDoc& od) : d(od) {
        if (const doc::Float* f = d.view.selectedFloat()) text = fromUtf8(f->pages);
    }
    float width() const override { return 440; }
    float height(App&) const override { return 230; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::FloatPagesTitle), {r.x + 28, r.y + 20, r.w - 56, 28}, Font::Subtitle, snow1);
        g.text(trf(S::FloatPagesHint, std::to_wstring(d.view.pageCount())), {r.x + 28, r.y + 54, r.w - 56, 20}, Font::Caption, snow3);
        Id id = makeId("fl-pages");
        if (!c.focus) c.requestFocus(id);
        FieldResult fr = textField(c, id, {r.x + 28, r.y + 82, r.w - 56, 32}, text, L"1, 3, 5-7");
        std::vector<int> pages = doc::parsePageList(toUtf8(text));
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("fl-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        bool ok = !pages.empty();
        if ((button(c, makeId("fl-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), ok ? Btn::Primary : Btn::Secondary) || fr.submitted) && ok) {
            OpenDoc* od = &d;
            std::string s = toUtf8(text);
            done = true;
            a.later([od, s] { od->view.setFloatRule(doc::FloatRule::List, s); });
        }
    }
};

struct FloatSizeDialog : Dialog {
    OpenDoc& d;
    std::wstring wText, hText;
    double aspect = 1;
    bool keep = true;
    explicit FloatSizeDialog(OpenDoc& od) : d(od) {
        if (const doc::Float* f = d.view.selectedFloat()) {
            wText = fmtMm(f->w);
            hText = fmtMm(f->h);
            aspect = (double)f->w / std::max(1, f->h);
        }
    }
    static std::wstring fmtMm(int32_t tw) {
        wchar_t b[32];
        swprintf(b, 32, L"%.1f", tw * 25.4 / 1440.0);
        return b;
    }
    float width() const override { return 420; }
    float height(App&) const override { return 260; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::FloatSizeTitle), {r.x + 28, r.y + 20, r.w - 56, 28}, Font::Subtitle, snow1);
        float y = r.y + 70, L = r.x + 28;
        g.text(tr(S::FloatWidthMm), {L, y, 150, 30}, Font::Body, snow2);
        FieldResult fw = textField(c, makeId("fs-w"), {L + 160, y, 100, 30}, wText, L"40");
        y += 40;
        g.text(tr(S::FloatHeightMm), {L, y, 150, 30}, Font::Body, snow2);
        FieldResult fh = textField(c, makeId("fs-h"), {L + 160, y, 100, 30}, hText, L"20");
        y += 40;
        checkbox(c, makeId("fs-keep"), {L, y, 300, 22}, keep, tr(S::FloatKeepAspect));
        if (keep && fw.changed) { double w = _wtof(wText.c_str()); wchar_t b[32]; swprintf(b, 32, L"%.1f", w / aspect); hText = b; }
        if (keep && fh.changed) { double h = _wtof(hText.c_str()); wchar_t b[32]; swprintf(b, 32, L"%.1f", h * aspect); wText = b; }
        float by = r.b() - 24 - theme::buttonH;
        float aw = buttonWidth(c, tr(S::HfApply)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("fs-cancel"), {r.r() - 28 - aw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("fs-apply"), {r.r() - 28 - aw, by, aw, theme::buttonH}, tr(S::HfApply), Btn::Primary) || c.consumeKey(VK_RETURN)) {
            double w = _wtof(wText.c_str()), h = _wtof(hText.c_str());
            if (w > 1 && h > 1 && w < 1000 && h < 1000) {
                OpenDoc* od = &d;
                int32_t tw = (int32_t)std::lround(w / 25.4 * 1440), th = (int32_t)std::lround(h / 25.4 * 1440);
                done = true;
                a.later([od, tw, th] { od->view.setFloatSize(tw, th); });
            }
        }
    }
};

// Facsimile: scan or photo of a signature or a stamp -> transparent PNG of the right size (ADR-0012).
struct FacsimileDialog : Dialog {
    std::string editId;
    img::Rgba original, processed;
    ComPtrBitmap preview;
    bool dirty = true, failed = false;
    std::wstring name, widthMm = L"40";
    bool crop = true, removeBg = true;
    float threshold = 215, softness = 35;
    int ink = 0;   // 0 as is, 1 blue, 2 black
    bool onPaper = false;
    int lastHash = -1;
    // millimetres per pixel of `original`, from the file's DPI; 0 when the file has none. The suggested width follows
    // the cropped picture: a signature cut out of an A4 scan must not get the width of the whole sheet (210 mm).
    double mmPerPx = 0;
    bool widthTyped = false;

    FacsimileDialog(App& a, const std::wstring& path, const std::string& id) : editId(id) {
        Bytes data;
        if (!id.empty()) {
            for (auto& f : a.lib.facsimiles())
                if (f.id == id) {
                    data = f.png;
                    name = f.name;
                    wchar_t b[32];
                    swprintf(b, 32, L"%.0f", f.wMm);
                    widthMm = b;
                }
            crop = false;
            removeBg = false;
        } else {
            editor::readFileBytes(path, data);
            name = fileNameOf(path);
            size_t dot = name.find_last_of(L'.');
            if (dot != std::wstring::npos) name = name.substr(0, dot);
        }
        if (!editor::decodeImage(data, original)) { failed = true; return; }
        int rawW = original.w;
        img::limitSize(original, 1600);
        // a scan without transparency gets its white paper removed by default; a clean PNG keeps its alpha
        if (id.empty()) removeBg = !img::hasTransparency(original);
        img::Info info;
        if (img::probe(data, info) && info.dpiX > 30 && id.empty() && original.w > 0)
            mmPerPx = 25.4 / info.dpiX * rawW / original.w;   // limitSize may have scaled the picture down
        widthTyped = !id.empty();   // a saved facsimile keeps its width
    }
    float width() const override { return 760; }
    float height(App&) const override { return 560; }

    void process() {
        processed = original;
        if (removeBg) img::removeBackground(processed, (int)threshold, (int)softness);
        if (crop) img::autoCrop(processed, 2);
        if (ink == 1) img::recolor(processed, 0x1F3BA8);
        else if (ink == 2) img::recolor(processed, 0x111111);
        if (mmPerPx > 0 && !widthTyped && processed.w > 0) {
            double mm = processed.w * mmPerPx;
            // wider than 120 mm is a whole page, not a signature or a stamp: keep the usual 40 mm then
            wchar_t b[32];
            swprintf(b, 32, L"%.0f", mm > 120 ? 40.0 : std::max(5.0, mm));
            widthMm = b;
        }
        dirty = true;
    }

    static bool slider(Ctx& c, Id id, const Rect& r, float& v, float lo, float hi) {
        bool over = c.mouseOver(r) && c.interactive();
        if (over && c.in.pressed) { c.active = id; c.consumeMouse(); }
        bool changed = false;
        if (c.active == id) {
            if (!c.in.down) c.active = 0;
            float t = std::clamp((c.in.mx - r.x) / r.w, 0.0f, 1.0f);
            float nv = lo + t * (hi - lo);
            if (std::fabs(nv - v) > 0.01f) { v = nv; changed = true; }
            c.repaint = true;
        }
        float t = (v - lo) / (hi - lo);
        c.g.fillRound({r.x, r.cy() - 2, r.w, 4}, 2, night4);
        c.g.fillRound({r.x, r.cy() - 2, r.w * t, 4}, 2, look.accent);
        c.g.circle(r.x + r.w * t, r.cy(), 7, over || c.active == id ? snow1 : snow2);
        if (over) c.cursor = Cursor::Hand;
        return changed;
    }

    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(editId.empty() ? S::FaxAddTitle : S::FaxEditTitle), {r.x + 28, r.y + 20, r.w - 56, 28}, Font::Subtitle, snow1);
        if (failed) {
            g.text(tr(S::ImageFailed), {r.x + 28, r.y + 70, r.w - 56, 24}, Font::Body, red);
            if (button(c, makeId("fx-close"), {r.r() - 28 - 100, r.b() - 24 - theme::buttonH, 100, theme::buttonH}, tr(S::Close), Btn::Secondary)) done = true;
            return;
        }
        int hash = (int)threshold * 7 + (int)softness * 131 + crop * 3 + removeBg * 5 + ink * 11;
        if (hash != lastHash) { process(); lastHash = hash; }
        if (dirty) { preview = editor::makeBitmap(g.dc(), processed); dirty = false; }
        // preview: chequerboard shows transparency, the white sheet shows how it will look on paper
        Rect pv{r.x + 28, r.y + 64, 360, 360};
        if (onPaper) g.fillRound(pv, radiusM, rgb(0xFFFFFF));
        else {
            g.fillRound(pv, radiusM, rgb(0xE5E9F0));
            c.pushClip(pv);
            for (float yy = pv.y; yy < pv.b(); yy += 12)
                for (float xx = pv.x + (((int)((yy - pv.y) / 12)) % 2) * 12; xx < pv.r(); xx += 24) g.fill({xx, yy, 12, 12}, rgb(0xC9CED8));
            c.popClip();
        }
        g.strokeRound(pv, radiusM, hairlineStrong);
        if (preview && !processed.empty()) {
            float s = std::min((pv.w - 24) / processed.w, (pv.h - 24) / processed.h);
            s = std::min(s, 2.0f);
            float w = processed.w * s, h = processed.h * s;
            D2D1_RECT_F rc{pv.cx() - w / 2, pv.cy() - h / 2, pv.cx() + w / 2, pv.cy() + h / 2};
            g.dc()->DrawBitmap(preview.Get(), &rc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        }
        int bgSel = onPaper ? 1 : 0;
        bgSel = segmented(c, makeId("fx-bg"), {pv.x, pv.b() + 10, pv.w, 30}, {tr(S::FaxOnChequer), tr(S::FaxOnPaper)}, bgSel);
        onPaper = bgSel == 1;
        // options
        float L = pv.r() + 28, W = r.r() - 28 - L, y = r.y + 64;
        g.text(tr(S::FaxName), {L, y, W, 18}, Font::Caption, snow3);
        textField(c, makeId("fx-name"), {L, y + 20, W, 30}, name, tr(S::FaxNamePh));
        y += 64;
        checkbox(c, makeId("fx-crop"), {L, y, W, 22}, crop, tr(S::FaxCrop));
        y += 32;
        checkbox(c, makeId("fx-bgrm"), {L, y, W, 22}, removeBg, tr(S::FaxRemoveBg));
        y += 30;
        if (removeBg) {
            g.text(tr(S::FaxThreshold), {L + 28, y, W - 28, 18}, Font::Caption, snow3);
            slider(c, makeId("fx-th"), {L + 28, y + 18, W - 36, 20}, threshold, 150, 252);
            y += 44;
            g.text(tr(S::FaxSoftness), {L + 28, y, W - 28, 18}, Font::Caption, snow3);
            slider(c, makeId("fx-soft"), {L + 28, y + 18, W - 36, 20}, softness, 2, 90);
            y += 48;
        } else {
            y += 8;
        }
        g.text(tr(S::FaxInk), {L, y, W, 18}, Font::Caption, snow3);
        ink = segmented(c, makeId("fx-ink"), {L, y + 20, W, 30}, {tr(S::FaxInkAsIs), tr(S::FaxInkBlue), tr(S::FaxInkBlack)}, ink);
        y += 64;
        g.text(tr(S::FaxWidth), {L, y, W, 18}, Font::Caption, snow3);
        FieldOpts fo;
        fo.digitsOnly = true;
        fo.maxLen = 3;
        if (textField(c, makeId("fx-w"), {L, y + 20, 80, 30}, widthMm, L"40", fo).changed) widthTyped = true;
        double wmm = std::clamp(_wtof(widthMm.c_str()), 5.0, 250.0);
        double hmm = processed.empty() ? 0 : wmm * processed.h / std::max(1, processed.w);
        wchar_t hb[64];
        swprintf(hb, 64, L"× %.0f %ls", hmm, tr(S::UnitMm));
        g.text(hb, {L + 90, y + 20, W - 90, 30}, Font::Body, snow2);
        // buttons
        float by = r.b() - 24 - theme::buttonH;
        float sw = buttonWidth(c, tr(S::FaxSave)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("fx-cancel"), {r.r() - 28 - sw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("fx-save"), {r.r() - 28 - sw, by, sw, theme::buttonH}, tr(S::FaxSave), Btn::Primary) && !processed.empty()) {
            FacsimileInfo f;
            f.id = editId;
            f.name = name.empty() ? std::wstring(tr(S::FaxDefaultName)) : name;
            f.png = img::encodePng(processed);
            f.wMm = wmm;
            f.hMm = hmm;
            if (a.lib.saveFacsimile(f)) a.reloadFacsimiles();
            else a.showToast(tr(S::SaveFailed), true);
            done = true;
        }
    }
};

}  // namespace

std::unique_ptr<Dialog> makePageListDialog(App&, OpenDoc& d) { return std::make_unique<PageListDialog>(d); }
std::unique_ptr<Dialog> makeFloatSizeDialog(App&, OpenDoc& d) { return std::make_unique<FloatSizeDialog>(d); }
std::unique_ptr<Dialog> makeFacsimileDialog(App& a, const std::wstring& path, const std::string& editId) {
    return std::make_unique<FacsimileDialog>(a, path, editId);
}

// ---------------------------------------------------------------- facsimile panel

void App::placeFacsimile(const FacsimileInfo& f) {
    OpenDoc* d = active();
    if (!d) return;
    doc::Media m;
    if (!editor::toMedia(f.png, m)) return;
    int32_t w = (int32_t)std::lround(f.wMm / 25.4 * 1440), h = (int32_t)std::lround(f.hMm / 25.4 * 1440);
    d->view.addFloat(m, 1, toUtf8(f.name), w, h);
    lib.markFacsimileUsed(f.id);
}

void App::drawFacsimilePanel(const Rect& pr, OpenDoc& d) {
    Gfx& g = gfx;
    if (facsimilesDirty_) {
        facsimiles_ = lib.facsimiles();
        faxThumbs_.clear();
        facsimilesDirty_ = false;
    }
    g.fill(pr, night1);
    g.line(pr.x + 0.5f, pr.y, pr.x + 0.5f, pr.b(), hairline);
    g.text(tr(S::PanelFacsimile), {pr.x + 18, pr.y + 12, pr.w - 60, 24}, Font::Subtitle, snow1);
    if (iconButton(ctx, makeId("fax-close"), {pr.r() - 40, pr.y + 10, 28, 28}, Icon::Close, snow2, false, 14)) facsimileOpen = false;
    float y = pr.y + 46;
    float hh = g.wrappedHeight(tr(S::FaxPanelHint), Font::Caption, pr.w - 36);
    g.textWrapped(tr(S::FaxPanelHint), {pr.x + 18, y, pr.w - 36, hh + 2}, Font::Caption, snow3);
    y += hh + 10;
    float aw = buttonWidth(ctx, tr(S::FaxAdd), Icon::Plus);
    if (button(ctx, makeId("fax-add"), {pr.x + 18, y, aw, 32}, tr(S::FaxAdd), Btn::Primary, Icon::Plus)) {
        std::wstring path = pickImage();
        if (!path.empty()) showDialog(makeFacsimileDialog(*this, path, {}));
    }
    y += 44;
    Rect view{pr.x, y, pr.w, pr.b() - y};
    float cardH = 96;
    float contentH = facsimiles_.size() * (cardH + 10) + 10;
    ctx.pushClip(view);
    float off = ctx.scrollBegin(makeId("fax-scroll"), view, contentH);
    float cy = view.y + 4 - off;
    if (facsimiles_.empty()) {
        float eh = g.wrappedHeight(tr(S::FaxEmpty), Font::Body, pr.w - 36);
        g.textWrapped(tr(S::FaxEmpty), {pr.x + 18, cy + 10, pr.w - 36, eh + 4}, Font::Body, snow3);
    }
    std::string removeId;
    for (auto& f : facsimiles_) {
        Rect card{pr.x + 14, cy, pr.w - 28, cardH};
        Id cid = makeId("fax-card", makeId(fromUtf8(f.id)));
        bool over = ctx.mouseOver(card) && ctx.interactive();
        g.fillRound(card, radiusM, over ? night3 : night2);
        g.strokeRound(card, radiusM, hairline);
        Rect th{card.x + 8, card.y + 8, 110, card.h - 16};
        g.fillRound(th, radiusS, rgb(0xFFFFFF));
        auto it = faxThumbs_.find(f.id);
        if (it == faxThumbs_.end()) {
            img::Rgba im;
            ComPtrBitmap bmp;
            if (img::decodePng(f.png, im)) bmp = editor::makeBitmap(g.dc(), im);
            it = faxThumbs_.emplace(f.id, bmp).first;
        }
        if (it->second) {
            D2D1_SIZE_F s = it->second->GetSize();
            float k = std::min((th.w - 8) / std::max(1.0f, s.width), (th.h - 8) / std::max(1.0f, s.height));
            float w = s.width * k, h = s.height * k;
            D2D1_RECT_F rc{th.cx() - w / 2, th.cy() - h / 2, th.cx() + w / 2, th.cy() + h / 2};
            g.dc()->DrawBitmap(it->second.Get(), &rc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        }
        float tx = th.r() + 12;
        g.text(f.name, {tx, card.y + 12, card.r() - tx - 8, 20}, Font::BodyStrong, snow1);
        wchar_t sz[64];
        swprintf(sz, 64, L"%.0f × %.0f %ls", f.wMm, f.hMm, tr(S::UnitMm));
        g.text(sz, {tx, card.y + 34, card.r() - tx - 8, 18}, Font::Caption, snow3);
        Rect put{tx, card.b() - 38, buttonWidth(ctx, tr(S::FaxPlace)), 30};
        bool placeHit = button(ctx, makeId("fax-put", cid), put, tr(S::FaxPlace), Btn::Secondary);
        ctx.tooltip(put, tr(S::FaxPlaceTip));
        Rect eb{card.r() - 70, card.b() - 38, 30, 30}, db{card.r() - 38, card.b() - 38, 30, 30};
        if (iconButton(ctx, makeId("fax-edit", cid), eb, Icon::Pencil, snow2, false, 14)) showDialog(makeFacsimileDialog(*this, {}, f.id));
        ctx.tooltip(eb, tr(S::FaxEdit));
        if (iconButton(ctx, makeId("fax-del", cid), db, Icon::Trash, snow2, false, 14)) removeId = f.id;
        ctx.tooltip(db, tr(S::FaxDelete));
        if (placeHit) placeFacsimile(f);
        cy += cardH + 10;
    }
    ctx.scrollEnd();
    ctx.popClip();
    if (!removeId.empty()) {
        std::string id = removeId;
        later([this, id] {
            lib.deleteFacsimile(id);
            reloadFacsimiles();
        });
    }
    (void)d;
}

}  // namespace sc
