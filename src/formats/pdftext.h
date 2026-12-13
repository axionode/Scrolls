#pragma once
// PDF to an editable document (ADR-0025). Portable: reads the page content streams with the object parser of
// pdfdoc.h, decodes fonts (ToUnicode, encodings, glyph names, the cmap of embedded TrueType fonts), and rebuilds
// lines, paragraphs, headings, lists, simple tables and pictures. Pages without a usable text layer (scans, broken
// fonts) are marked so the app can read them with the OCR built into Windows and pass the words back as PageText.
#include <string>
#include <vector>

#include "core/base.h"
#include "core/u16.h"
#include "formats/formats.h"
#include "formats/pdfdoc.h"

namespace sc::pdf {

// One glyph (or one OCR word) on a page as shown: points from the top-left corner, y is the baseline.
struct TextChar {
    float x0 = 0, x1 = 0, y = 0, size = 0;
    uint32_t color = 0;          // 0xRRGGBB
    bool bold = false, italic = false, mono = false;
    uint16_t font = 0;           // index in PageText::fonts (0 = unknown)
    Text text;                   // usually one character; ligatures and OCR words are longer
};

struct PageImage {
    float x = 0, y = 0, w = 0, h = 0;   // as shown, points
    std::string mime;                   // image/png or image/jpeg
    Bytes data;
    int pxW = 0, pxH = 0;
};

struct PageText {
    float w = 595, h = 842;      // page as shown, points
    std::vector<TextChar> chars;
    std::vector<std::string> fonts{""};   // family names as the PDF gives them, cleaned ("Times New Roman")
    std::vector<PageImage> images;   // data empty: a picture the portable code cannot decode (JBIG2, CCITT, JPX)
    int glyphs = 0, unmapped = 0;
    bool fromOcr = false;
    // no text layer worth keeping: nothing at all, or mostly glyphs without a known character
    bool needsOcr() const;
    // a picture covering most of the page (a scan)
    bool hasPageImage() const;
};

struct ExtractOptions {
    bool images = true;
    size_t maxImageBytes = 24u << 20;   // per picture, decoded
};

// Reads one page (0-based). Never fails hard: a broken stream gives what was read before it.
PageText extractPage(Document& d, int index, const ExtractOptions& opt = {});

// Rebuilds a document from pages (text layers and OCR results mixed). Page size and margins follow the first page.
fmt::ImportResult buildDocument(const std::vector<PageText>& pages);

// Whole file without OCR (tests, and the fallback when Windows has no OCR): pages without text keep their picture.
fmt::ImportResult importPdfText(const Bytes& data);

// Glyph names (Adobe Glyph List subset, uniXXXX, uXXXXX, afii Cyrillic) to a code point, 0 when unknown.
char32_t glyphNameToUnicode(const std::string& name);

}  // namespace sc::pdf
