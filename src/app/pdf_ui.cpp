// PDF mode in the editor (ADR-0024): an existing PDF is shown page by page, facsimiles are placed on it with the same
// tools as in documents, metadata is edited, and a new PDF is written. The PDF text itself is never changed.
#include <windows.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"
#include "editor/ocr.h"
#include "formats/image.h"
#include "formats/pdftext.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

// a page of the PDF as a section of the editor's document: same size, no margins, one empty paragraph
doc::SectionProps sectionOf(const pdf::PageInfo& p) {
    doc::SectionProps sp;
    int32_t w = (int32_t)std::lround(p.viewW() * 20), h = (int32_t)std::lround(p.viewH() * 20);
    sp.landscape = w > h;
    sp.pageW = std::min(w, h);
    sp.pageH = std::max(w, h);
    sp.marginL = sp.marginR = sp.marginT = sp.marginB = 0;
    sp.headerDist = sp.footerDist = 0;
    return sp;
}

}  // namespace

bool App::setupPdfMode(OpenDoc& d, const Bytes& data, bool buildPages) {
    auto pd = std::make_shared<pdf::Document>();
    std::string err;
    if (!pd->load(data, err)) {
        showToast(err == "encrypted" ? tr(S::PdfEncrypted) : tr(S::OpenFailed), true);
        return false;
    }
    auto render = std::make_shared<editor::PdfRender>();
    if (!render->load(data)) showToast(tr(S::PdfNoRender), true);
    if (buildPages) {
        doc::Document doc;
        const auto& pages = pd->pages();
        for (size_t i = 0; i < pages.size(); ++i) {
            if (i == 0) doc.firstSection = sectionOf(pages[0]);
            else {
                doc::Block sb;
                sb.kind = doc::BlockKind::SectionBreak;
                sb.id = doc.newId();
                sb.sect = sectionOf(pages[i]);
                doc.blocks.push_back(sb);
            }
            doc::Block p = doc.makeParagraph();
            p.id = doc.newId();
            doc.blocks.push_back(p);
        }
        for (auto& b : doc.blocks) b.version = ++doc.verSeq;
        doc.profile = doc::ProfileMode::Classic;
        d.doc = std::move(doc);
    }
    d.pdfMode = true;
    d.pdfBytes = data;
    d.pdfDoc = pd;
    d.pdfRender = render;
    d.view.readOnly = true;
    std::weak_ptr<editor::PdfRender> wr = render;
    d.view.pageBackground = [wr](ui::Gfx& g, int page, float w, float h, float zoom) {
        auto r = wr.lock();
        if (!r) return;
        if (ID2D1Bitmap1* bmp = r->page(g, page, w, h, zoom * g.scale())) {
            D2D1_RECT_F rc{0, 0, w, h};
            g.dc()->DrawBitmap(bmp, &rc, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
        }
    };
    // properties found in the file: shown, taken into the document only on request (ADR-0010)
    d.sourceProps.clear();
    static const std::pair<const char*, const char*> keys[] = {{"Title", "title"}, {"Author", "author"}, {"Subject", "subject"}, {"Keywords", "keywords"},
                                                                {"Creator", "application"}, {"Producer", "producer"}, {"CreationDate", "created"},
                                                                {"ModDate", "modified"}};
    for (auto& [k, v] : pd->info()) {
        std::string key = k;
        for (auto& [pk, mk] : keys) if (k == pk) key = mk;
        if (k != "xmp") d.sourceProps[key] = v;
    }
    d.traces = pd->traces();
    d.origin.clear();
    if (pd->info().count("Creator")) d.origin.push_back({"app", pd->info().at("Creator")});
    if (pd->info().count("Producer")) d.origin.push_back({"app", pd->info().at("Producer")});
    return true;
}

void App::openPdf(const std::wstring& path, const Bytes& data) {
    auto od = std::make_unique<OpenDoc>();
    od->id = newUuid();
    od->title = fileNameOf(path);
    od->path = path;
    od->format = fmt::Format::Pdf;
    if (!setupPdfMode(*od, data, true)) return;
    OpenDoc* p = od.get();
    docs_.push_back(std::move(od));
    wireDoc(*p);
    p->view.readOnly = true;
    activate((int)docs_.size() - 1);
    p->view.zoomToWidth();
    session.snapshot(p->id, p->doc, infoOf(*p));
    p->lastSnapshot = GetTickCount64() / 1000.0;
    lib.addRecent(path);
    recentDirty_ = true;
    if (p->pdfDoc->isSigned()) showToast(tr(S::PdfSigned));
    else showToastAction(tr(S::PdfOpened), tr(S::PdfEditAsDoc), [this] { runCommand(CmdPdfToDoc); });
}

bool App::savePdf(OpenDoc& d, const std::wstring& path, const doc::Meta& meta, bool fileDates) {
    if (!d.pdfDoc) return false;
    // pictures where they are on screen: page coordinates in DIP -> points
    std::vector<pdf::Stamp> stamps;
    for (auto& pl : d.view.floatPlacements()) {
        const doc::Float& f = d.doc.floats[(size_t)pl.idx];
        stamps.push_back({pl.page, pl.x * 0.75, pl.y * 0.75, pl.w * 0.75, pl.h * 0.75, f.media});
    }
    bool incremental = d.pdfDoc->isSigned();
    Bytes out = d.pdfDoc->save(stamps, meta, d.doc.media, incremental);
    if (out.empty() || !writeFile(path, out)) return false;
    (void)fileDates;
    return true;
}

// ---------------------------------------------------------------- PDF to an editable document (ADR-0025)

namespace {

struct PdfConvertDialog : Dialog {
    std::shared_ptr<pdf::Document> pd;
    std::shared_ptr<editor::PdfRender> render;
    std::wstring title;
    std::vector<pdf::PageText> pages;
    std::vector<int> ocrQueue;
    size_t qi = 0;
    int stage = 0, next = 0;
    editor::Ocr ocr;
    bool ocrBusy = false;
    float ocrScale = 1;
    std::vector<uint8_t> px;
    int pw = 0, ph = 0;
    int ocrDone = 0, kept = 0;
    std::wstring status;

    float width() const override { return 520; }
    float height(App&) const override { return 196; }

    // the rendered page as a picture: nothing is lost when Windows cannot read it
    void keepAsPicture(int i) {
        if (px.empty()) return;
        img::Rgba im;
        im.w = pw;
        im.h = ph;
        im.px.resize((size_t)pw * ph * 4);
        for (size_t k = 0; k < (size_t)pw * ph; ++k) {
            im.px[k * 4] = px[k * 4 + 2];
            im.px[k * 4 + 1] = px[k * 4 + 1];
            im.px[k * 4 + 2] = px[k * 4];
            im.px[k * 4 + 3] = 255;
        }
        img::limitSize(im, 1700);
        pdf::PageImage pi;
        pi.w = pages[(size_t)i].w;
        pi.h = pages[(size_t)i].h;
        pi.mime = "image/png";
        pi.data = img::encodePng(im);
        pi.pxW = im.w;
        pi.pxH = im.h;
        pages[(size_t)i].chars.clear();
        pages[(size_t)i].images = {std::move(pi)};
        ++kept;
    }

    void takeOcr(int i) {
        pdf::PageText& pg = pages[(size_t)i];
        pg.chars.clear();
        pg.fromOcr = true;
        // word boxes are as tall as the letters in them: a line of small letters only ("принять и оплатить") comes out
        // lower than its neighbours. Lines close to the usual height take the usual size, so the text keeps one size.
        std::vector<float> heights;
        for (auto& line : ocr.lines) {
            float h = 0;
            for (auto& w : line.words) h = std::max(h, w.h);
            if (h > 0) heights.push_back(h);
        }
        float usual = 0;
        if (!heights.empty()) {
            std::vector<float> s = heights;
            std::nth_element(s.begin(), s.begin() + (long)(s.size() * 3 / 4), s.end());
            usual = s[s.size() * 3 / 4];
        }
        for (auto& line : ocr.lines) {
            float top = 1e9f, maxH = 0;
            for (auto& w : line.words) { top = std::min(top, w.y); maxH = std::max(maxH, w.h); }
            float base = (top + maxH * 0.8f) / ocrScale;
            if (usual > 0 && maxH >= usual * 0.55f && maxH < usual * 1.2f) maxH = usual;
            float size = std::max(4.0f, maxH / ocrScale * 0.95f);
            for (auto& w : line.words) {
                pdf::TextChar c;
                c.x0 = w.x / ocrScale;
                c.x1 = (w.x + w.w) / ocrScale;
                c.y = base;
                c.size = size;
                c.text = textOfWide(w.text);
                pg.chars.push_back(std::move(c));
            }
        }
        ++ocrDone;
    }

    void step(App& a) {
        ULONGLONG t0 = GetTickCount64();
        int n = (int)pd->pages().size();
        if (stage == 0) {
            while (next < n && GetTickCount64() - t0 < 40) {
                pages.push_back(pdf::extractPage(*pd, next));
                if (pages.back().needsOcr()) ocrQueue.push_back(next);
                ++next;
            }
            status = trf(S::PdfConvReading, std::to_wstring(std::min(next + 1, n)) + L" / " + std::to_wstring(n));
            if (next >= n) stage = 1;
            return;
        }
        if (stage == 1) {
            if (qi >= ocrQueue.size()) { stage = 2; status = tr(S::PdfConvBuilding); return; }
            int i = ocrQueue[qi];
            status = trf(S::PdfConvOcr, std::to_wstring(i + 1));
            if (!ocrBusy) {
                const pdf::PageInfo& info = pd->pages()[(size_t)i];
                float wPt = (float)info.viewW(), hPt = (float)info.viewH();
                bool ocrOk = ocr.ready();
                int maxSide = ocrOk ? std::min(ocr.maxDimension(), 4200) : 2200;
                if (!render || !render->pixels(a.gfx, i, wPt, hPt, 2.8f, maxSide, px, pw, ph)) { px.clear(); ++qi; return; }
                ocrScale = (float)pw / wPt;
                if (ocrOk && ocr.start(px.data(), pw, ph)) { ocrBusy = true; return; }
                keepAsPicture(i);
                ++qi;
                return;
            }
            int st = ocr.poll();
            if (st == 0) return;
            ocrBusy = false;
            if (st == 1 && !ocr.lines.empty()) takeOcr(i);
            else if (st != 1) keepAsPicture(i);
            ++qi;
            return;
        }
        if (stage == 2) {
            fmt::ImportResult r = pdf::buildDocument(pages);
            done = true;
            if (!r.ok) { a.showToast(tr(S::PdfConvFailed), true); return; }
            a.normalizeMedia(r.doc);
            for (auto& b : r.doc.blocks) b.version = ++r.doc.verSeq;
            OpenDoc* d = a.newDocument(std::move(r.doc), title);
            d->format = fmt::Format::Unknown;
            d->dirtyFile = true;
            d->view.zoomToWidth();
            if (kept) a.showToast(trf(S::PdfConvNoOcr, std::to_wstring(kept)));
            else if (ocrDone) a.showToast(trf(S::PdfConvOcrUsed, std::to_wstring(ocrDone)));
            else a.showToast(tr(S::PdfConvDone));
        }
    }

    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        if (!done) step(a);
        if (done) return;
        c.repaint = true;
        g.text(tr(S::PdfConvTitle), {r.x + 28, r.y + 22, r.w - 56, 28}, Font::Subtitle, snow1);
        g.text(status, {r.x + 28, r.y + 62, r.w - 56, 22}, Font::Body, snow2);
        int n = std::max<int>(1, (int)pd->pages().size());
        float frac = stage == 0 ? 0.5f * next / n : stage == 1 ? 0.5f + 0.5f * (float)qi / std::max<size_t>(1, ocrQueue.size()) : 1.0f;
        Rect bar{r.x + 28, r.y + 100, r.w - 56, 6};
        g.fillRound(bar, 3, night3);
        g.fillRound({bar.x, bar.y, std::max(6.0f, bar.w * frac), bar.h}, 3, frost);
        float bw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("pdfconv-cancel"), {r.r() - 28 - bw, r.b() - 24 - theme::buttonH, bw, theme::buttonH}, tr(S::Cancel), Btn::Secondary))
            done = true;
    }
};

}  // namespace

std::unique_ptr<Dialog> makePdfConvertDialog(App& a, OpenDoc& d) {
    (void)a;
    auto dlg = std::make_unique<PdfConvertDialog>();
    dlg->pd = d.pdfDoc;
    dlg->render = d.pdfRender;
    std::wstring t = d.title;
    if (t.size() > 4 && _wcsicmp(t.c_str() + t.size() - 4, L".pdf") == 0) t.resize(t.size() - 4);
    dlg->title = t + L" (" + tr(S::PdfConvSuffix) + L")";
    return dlg;
}

}  // namespace sc
