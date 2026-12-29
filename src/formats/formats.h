#pragma once
// File formats (ADR-0009). Portable: no Windows headers; everything works on byte buffers.
#include <functional>
#include <string>
#include <vector>

#include "core/base.h"
#include "doc/model.h"
#include "doc/profile.h"

namespace sc::fmt {

enum class Format { Unknown = 0, Docx, Doc, Odt, Rtf, Pdf, Markdown, Txt, Html, Scroll, Xlsx, Csv };
const char* formatKey(Format f);            // "docx", "md"...
Format formatFromKey(const std::string& k);
Format sniff(const Bytes& data, const std::string& extLower);   // by content, extension as a hint

struct ImportReport {
    std::vector<std::string> notes;   // English keys + counts, mapped to UI strings by the app ("footnotes:3")
    void add(const std::string& key, int n = 1);
    int count(const std::string& key) const;
};

struct ImportResult {
    bool ok = false;
    std::string error;                // "encrypted", "corrupt", "unsupported"
    doc::Document doc;
    std::string encoding;             // TXT: utf-8, utf-8-bom, utf-16le, windows-1251...
    ImportReport report;
    std::map<std::string, std::string> sourceProps;   // every property found in the file (ADR-0010)
    std::vector<std::string> traces;  // hidden traces found ("rsid:418")
    // where and with what the file was made, as far as the file itself tells (key, value): "app", "os", "user",
    // "path", "machine", "lang", "ui_lang", "decimal", "tz", "printer", "gps", "camera", "photo_date", "fonts"
    std::vector<std::pair<std::string, std::string>> origin;
};

// EXIF from a JPEG: GPS position, camera and the moment the photo was taken (ADR-0010, origin of a document)
struct ExifInfo {
    bool gps = false;
    double lat = 0, lon = 0;
    std::string make, model, date;
};
bool readExif(const std::string& jpeg, ExifInfo& out);

// ---- text and encodings
enum class Encoding { Utf8 = 0, Utf8Bom, Utf16Le, Utf16Be, Cp1251, Koi8r, Cp866, Cp1252 };
const char* encodingKey(Encoding e);
Encoding detectEncoding(const Bytes& data);
Text decode(const Bytes& data, Encoding e);
bool encode(const Text& t, Encoding e, Bytes& out, std::vector<char32_t>* unmappable = nullptr);

ImportResult importText(const Bytes& data, Encoding* forced = nullptr);
Bytes exportText(const doc::Document& d, Encoding e, bool crlf);

// ---- Markdown
ImportResult importMarkdown(const Bytes& data);
std::string exportMarkdown(const doc::Document& d, bool frontMatter);

// ---- HTML (files and clipboard "HTML Format")
ImportResult importHtml(const std::string& utf8);
std::string htmlFromClipboard(const std::string& cfHtml);   // strips the CF_HTML header and fragment markers
std::string exportHtml(const doc::Document& d, const struct ExportStyle& st);

// ---- .scroll (native, lossless)
ImportResult importScroll(const Bytes& data);
Bytes exportScroll(const doc::Document& d);

// ---- DOCX
ImportResult importDocx(const Bytes& data);
struct ExportStyle;
Bytes exportDocx(const doc::Document& d, const ExportStyle& st);

// ---- RTF (files and clipboard "Rich Text Format")
ImportResult importRtf(const Bytes& data);
std::string exportRtf(const doc::Document& d, const ExportStyle& st, bool fragment = false);

// ---- ODT
ImportResult importOdt(const Bytes& data);
Bytes exportOdt(const doc::Document& d, const ExportStyle& st);

// ---- DOC (Word 97-2003, read only)
ImportResult importDoc(const Bytes& data);

// Styles used by writers: resolved profile plus export options (ADR-0006, ADR-0010)
struct ExportStyle {
    bool themeColors = false;       // keep dark theme colours (otherwise print colours)
    bool embedFonts = true;
    bool writeStats = false;        // ADR-0010: statistics only when asked
    std::map<std::string, std::string> fields;   // template fields {Name} -> value
    bool hasProfile = false;        // the app passes the resolved profile (custom themes come from settings)
    doc::Profile profile;
    // built-in font files for embedding (ADR-0014); null when the family is not one of ours
    std::function<const Bytes*(const std::string& family, bool bold, bool italic)> fontData;
    // floats by page number (ADR-0012): the app's own pagination says on which pages they land and which paragraph
    // starts each of those pages; writers without pages anchor them there
    struct FloatPlacement { uint64_t floatId = 0; int page = 1; size_t anchorBlock = 0; };
    std::vector<FloatPlacement> placements;
    int pageCount = 0;
};
doc::Profile exportProfile(const doc::Document& d, const ExportStyle& st);

// zip helpers (miniz)
bool zipRead(const Bytes& zip, const std::string& name, std::string& out);
bool zipHas(const Bytes& zip, const std::string& name);
std::vector<std::string> zipNames(const Bytes& zip);
struct ZipEntry { std::string name; std::string data; bool store = false; };
Bytes zipWrite(const std::vector<ZipEntry>& entries);

std::string xmlEscape(const std::string& s);

// Tables for writers (ADR-0004): rows of cells, each cell with its paragraph block indices.
struct TableCellOut { int col = 0, span = 1; int8_t vmerge = 0; int64_t shade = -1; std::vector<size_t> blocks; int rowspan = 1; doc::CellRef ref; };
struct TableRowOut { bool header = false; std::vector<TableCellOut> cells; };
struct TableOut { size_t end = 0; int cols = 1; std::vector<int32_t> grid; std::vector<TableRowOut> rows; };
TableOut collectTable(const doc::Document& d, size_t start, int32_t contentW);   // start: first block of a table

// A header or footer as a reader found it: its paragraphs, page fields written as "{PAGE}" and "{PAGES}".
struct HfPara { Text text; doc::Align align = doc::Align::Left; };
// Puts them into the section. A page number alone in a centred or right paragraph becomes the section's own
// page number (pageNumbers); everything else stays text, with the alignment of its first paragraph.
void applyHeaderFooter(doc::SectionProps& sp, bool header, const std::vector<HfPara>& paras);
// The field a Word field instruction names: 1 PAGE, 2 NUMPAGES or SECTIONPAGES, 0 anything else.
int pageFieldKind(const std::string& instruction);

// Fills template fields {Name} in a copy of the document (ADR-0011).
doc::Document fillFields(const doc::Document& d, const std::map<std::string, std::string>& values);
std::vector<std::string> findFields(const doc::Document& d);

}  // namespace sc::fmt
