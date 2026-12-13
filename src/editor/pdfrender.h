#pragma once
// Pages of an existing PDF on screen (ADR-0024): Windows.Data.Pdf renders them into Direct2D bitmaps of the same
// device, so the editor draws them as page backgrounds. Nothing of the PDF runs (no scripts, links, attachments).
#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <vector>

#include "core/base.h"
#include "ui/gfx.h"

namespace sc::editor {

class PdfRender {
public:
    PdfRender();
    ~PdfRender();
    bool load(const Bytes& pdf);                 // false when Windows cannot open it
    int pageCount() const { return pages_; }
    // the page as shown, rendered for scale pixels per DIP; cached, re-rendered when the zoom changes a lot
    ID2D1Bitmap1* page(ui::Gfx& g, int index, float wDip, float hDip, float scale);
    void clear();
    // the page drawn on white into CPU memory (premultiplied BGRA, stride w*4) for OCR or a picture; pixels per
    // point, limited so the longer side stays within maxSide
    bool pixels(ui::Gfx& g, int index, float wPt, float hPt, float pxPerPt, int maxSide, std::vector<uint8_t>& out, int& w, int& h);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int pages_ = 0;
};

}  // namespace sc::editor
