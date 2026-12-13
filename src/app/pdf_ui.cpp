// PDF mode in the editor (ADR-0024): an existing PDF is shown page by page, facsimiles are placed on it with the same
// tools as in documents, metadata is edited, and a new PDF is written. The PDF text itself is never changed.
#include <windows.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"

namespace sc {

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
    else showToast(tr(S::PdfOpened));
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

}  // namespace sc
