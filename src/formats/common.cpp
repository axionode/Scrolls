#include <algorithm>
#include <cstring>

#include "doc/profile.h"
#include "formats/formats.h"
#include "miniz.h"

namespace sc::fmt {

using namespace doc;

const char* formatKey(Format f) {
    switch (f) {
        case Format::Docx: return "docx";
        case Format::Doc: return "doc";
        case Format::Odt: return "odt";
        case Format::Rtf: return "rtf";
        case Format::Pdf: return "pdf";
        case Format::Markdown: return "md";
        case Format::Txt: return "txt";
        case Format::Html: return "html";
        case Format::Scroll: return "scroll";
        case Format::Xlsx: return "xlsx";
        case Format::Csv: return "csv";
        default: return "";
    }
}

Format formatFromKey(const std::string& k) {
    for (Format f : {Format::Docx, Format::Doc, Format::Odt, Format::Rtf, Format::Pdf, Format::Markdown, Format::Txt, Format::Html, Format::Scroll, Format::Xlsx, Format::Csv})
        if (k == formatKey(f)) return f;
    return Format::Unknown;
}

Format sniff(const Bytes& d, const std::string& ext) {
    auto starts = [&](const char* s) { size_t n = strlen(s); return d.size() >= n && memcmp(d.data(), s, n) == 0; };
    if (d.size() >= 4 && d[0] == 'P' && d[1] == 'K' && d[2] == 3 && d[3] == 4) {
        std::string mime;
        if (zipRead(d, "mimetype", mime)) {
            if (mime.rfind("application/vnd.oasis.opendocument.text", 0) == 0) return Format::Odt;
            if (mime.rfind("application/x-scrolls", 0) == 0) return Format::Scroll;
        }
        if (zipHas(d, "xl/workbook.xml")) return Format::Xlsx;
        if (zipHas(d, "[Content_Types].xml")) return Format::Docx;
        return Format::Unknown;
    }
    if (starts("{\\rtf")) return Format::Rtf;
    if (d.size() >= 8 && d[0] == 0xD0 && d[1] == 0xCF && d[2] == 0x11 && d[3] == 0xE0) {
        // a password-protected XLSX is an OLE file too; old XLS is not supported
        if (ext == "xlsx" || ext == "xlsm" || ext == "xls") return Format::Xlsx;
        return Format::Doc;
    }
    if (starts("%PDF-")) return Format::Pdf;
    // HTML: look at the first non-space bytes
    size_t i = 0;
    if (starts("\xEF\xBB\xBF")) i = 3;
    while (i < d.size() && (d[i] == ' ' || d[i] == '\r' || d[i] == '\n' || d[i] == '\t')) ++i;
    std::string head;
    for (size_t k = i; k < d.size() && head.size() < 15; ++k) head.push_back((char)tolower(d[k]));
    if (head.rfind("<!doctype html", 0) == 0 || head.rfind("<html", 0) == 0) return Format::Html;
    if (ext == "htm" || ext == "html") return Format::Html;
    if (ext == "md" || ext == "markdown") return Format::Markdown;
    if (ext == "csv" || ext == "tsv") return Format::Csv;
    return Format::Txt;
}

doc::Profile exportProfile(const Document& d, const ExportStyle& st) {
    if (st.hasProfile) return st.profile;
    return d.profile == ProfileMode::Custom ? nordicProfile() : classicProfile();
}

TableOut collectTable(const Document& d, size_t start, int32_t contentW) {
    TableOut t;
    uint32_t tid = d.blocks[start].cell.table;
    size_t e = start;
    while (e < d.blocks.size() && d.blocks[e].cell.table == tid && d.blocks[e].isText()) ++e;
    t.end = e;
    for (size_t k = start; k < e; ++k) t.cols = std::max(t.cols, (int)d.blocks[k].cell.col + std::max(1, (int)d.blocks[k].cell.span));
    t.grid.assign((size_t)t.cols, 0);
    std::vector<bool> known((size_t)t.cols, false);
    for (size_t k = start; k < e; ++k) {
        const CellRef& c = d.blocks[k].cell;
        if (c.span <= 1 && c.width > 0 && c.col < t.cols && !known[c.col]) { t.grid[c.col] = c.width; known[c.col] = true; }
    }
    int32_t sum = 0;
    int unknown = 0;
    for (int c = 0; c < t.cols; ++c) { sum += t.grid[(size_t)c]; unknown += !known[(size_t)c]; }
    if (unknown) {
        int32_t rest = contentW - sum;
        if (rest >= 360 * unknown) { for (int c = 0; c < t.cols; ++c) if (!known[(size_t)c]) t.grid[(size_t)c] = rest / unknown; }
        else for (auto& w : t.grid) w = contentW / t.cols;
    }
    for (size_t k = start; k < e;) {
        TableRowOut row;
        uint16_t r = d.blocks[k].cell.row;
        row.header = d.blocks[k].cell.header;
        while (k < e && d.blocks[k].cell.row == r) {
            TableCellOut c;
            const CellRef& cr = d.blocks[k].cell;
            c.col = cr.col;
            c.span = std::max(1, (int)cr.span);
            c.vmerge = cr.vmerge;
            c.shade = cr.shade;
            c.ref = cr;
            while (k < e && d.blocks[k].cell.row == r && d.blocks[k].cell.col == cr.col) c.blocks.push_back(k++);
            row.cells.push_back(std::move(c));
        }
        t.rows.push_back(std::move(row));
    }
    // rowspan for writers that need it (HTML): a restart cell spans the continuing cells below it
    for (size_t r = 0; r < t.rows.size(); ++r)
        for (auto& c : t.rows[r].cells) {
            if (c.vmerge != 1) continue;
            for (size_t r2 = r + 1; r2 < t.rows.size(); ++r2) {
                bool cont = false;
                for (auto& c2 : t.rows[r2].cells) if (c2.col == c.col && c2.vmerge == 2) cont = true;
                if (!cont) break;
                c.rowspan++;
            }
        }
    return t;
}

void ImportReport::add(const std::string& key, int n) {
    for (auto& s : notes) {
        size_t c = s.find(':');
        if (s.substr(0, c) == key) { s = key + ":" + std::to_string(std::stoi(s.substr(c + 1)) + n); return; }
    }
    notes.push_back(key + ":" + std::to_string(n));
}

int ImportReport::count(const std::string& key) const {
    for (auto& s : notes) {
        size_t c = s.find(':');
        if (s.substr(0, c) == key) return std::stoi(s.substr(c + 1));
    }
    return 0;
}

bool zipRead(const Bytes& zip, const std::string& name, std::string& out) {
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) return false;
    size_t n = 0;
    void* p = mz_zip_reader_extract_file_to_heap(&z, name.c_str(), &n, 0);
    bool ok = p != nullptr;
    if (ok) out.assign(static_cast<char*>(p), n);
    mz_free(p);
    mz_zip_reader_end(&z);
    return ok;
}

bool zipHas(const Bytes& zip, const std::string& name) {
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) return false;
    bool ok = mz_zip_reader_locate_file(&z, name.c_str(), nullptr, 0) >= 0;
    mz_zip_reader_end(&z);
    return ok;
}

std::vector<std::string> zipNames(const Bytes& zip) {
    std::vector<std::string> out;
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) return out;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); ++i) {
        char name[512];
        mz_zip_reader_get_filename(&z, i, name, sizeof(name));
        out.push_back(name);
    }
    mz_zip_reader_end(&z);
    return out;
}

// Own small writer: sizes in every local header and no data descriptors, so stream readers (LibreOffice, ODF's
// stored "mimetype" first) read it; entry times are fixed at 1980-01-01 like Word does, they would only leak when
// the file was made (ADR-0010).
Bytes zipWrite(const std::vector<ZipEntry>& entries) {
    Bytes out, central;
    auto le16 = [](Bytes& b, uint32_t v) { b.push_back((u8)(v & 0xFF)); b.push_back((u8)((v >> 8) & 0xFF)); };
    auto le32 = [&](Bytes& b, uint32_t v) { le16(b, v & 0xFFFF); le16(b, v >> 16); };
    const uint16_t dosTime = 0, dosDate = (0 << 9) | (1 << 5) | 1;   // 1980-01-01 00:00
    uint16_t count = 0;
    for (auto& e : entries) {
        uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const u8*>(e.data.data()), e.data.size());
        std::string comp;
        bool stored = e.store || e.data.empty();
        if (!stored) {
            size_t n = 0;
            void* p = tdefl_compress_mem_to_heap(e.data.data(), e.data.size(), &n, TDEFL_DEFAULT_MAX_PROBES | TDEFL_GREEDY_PARSING_FLAG * 0);
            if (p && n < e.data.size()) comp.assign(static_cast<const char*>(p), n);
            else stored = true;
            mz_free(p);
        }
        const std::string& body = stored ? e.data : comp;
        uint32_t offset = (uint32_t)out.size();
        uint16_t method = stored ? 0 : 8;
        bool utf8 = false;
        for (unsigned char ch : e.name) if (ch >= 0x80) utf8 = true;
        uint16_t flags = utf8 ? 0x0800 : 0;
        le32(out, 0x04034B50);
        le16(out, stored ? 10 : 20);
        le16(out, flags);
        le16(out, method);
        le16(out, dosTime);
        le16(out, dosDate);
        le32(out, crc);
        le32(out, (uint32_t)body.size());
        le32(out, (uint32_t)e.data.size());
        le16(out, (uint32_t)e.name.size());
        le16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), body.begin(), body.end());
        le32(central, 0x02014B50);
        le16(central, 20);
        le16(central, stored ? 10 : 20);
        le16(central, flags);
        le16(central, method);
        le16(central, dosTime);
        le16(central, dosDate);
        le32(central, crc);
        le32(central, (uint32_t)body.size());
        le32(central, (uint32_t)e.data.size());
        le16(central, (uint32_t)e.name.size());
        le16(central, 0);
        le16(central, 0);
        le16(central, 0);
        le16(central, 0);
        le32(central, 0);
        le32(central, offset);
        central.insert(central.end(), e.name.begin(), e.name.end());
        ++count;
    }
    uint32_t cdOffset = (uint32_t)out.size();
    out.insert(out.end(), central.begin(), central.end());
    le32(out, 0x06054B50);
    le16(out, 0);
    le16(out, 0);
    le16(out, count);
    le16(out, count);
    le32(out, (uint32_t)central.size());
    le32(out, cdOffset);
    le16(out, 0);
    return out;
}

std::string xmlEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default:
                if ((unsigned char)c < 0x20 && c != '\t' && c != '\n' && c != '\r') break;   // invalid in XML 1.0
                o += c;
        }
    }
    return o;
}

int pageFieldKind(const std::string& ins) {
    size_t i = ins.find_first_not_of(" \t\r\n");
    if (i == std::string::npos) return 0;
    size_t e = ins.find_first_of(" \t\r\n\\", i);
    std::string w = ins.substr(i, e == std::string::npos ? std::string::npos : e - i);
    for (auto& c : w) c = (char)toupper((unsigned char)c);
    if (w == "PAGE") return 1;
    if (w == "NUMPAGES" || w == "SECTIONPAGES") return 2;
    return 0;
}

void applyHeaderFooter(SectionProps& sp, bool header, const std::vector<HfPara>& paras) {
    Text text;
    int8_t align = -1;
    bool page = false, pageRight = false;
    for (auto& p : paras) {
        size_t s = p.text.find_first_not_of(u" \n"), e = p.text.find_last_not_of(u" \n");
        if (s == Text::npos) continue;
        Text t = p.text.substr(s, e - s + 1);
        // the page number in a paragraph of its own, where the section's own number can stand
        bool slot = header ? p.align == Align::Right : (p.align == Align::Center || p.align == Align::Right);
        if (t == kPageField && slot && !page && sp.pageNumbers == 0) {
            page = true;
            pageRight = p.align == Align::Right;
            continue;
        }
        if (!text.empty()) text += u'\n';
        text += t;
        if (align < 0) align = p.align == Align::Center ? 1 : p.align == Align::Right ? 2 : 0;
    }
    if (header) {
        if (!text.empty()) { sp.header = text; sp.headerAlign = align; }
        if (page) sp.pageNumbers = 3;
    } else {
        if (!text.empty()) { sp.footer = text; sp.footerAlign = align; }
        if (page) sp.pageNumbers = pageRight ? 2 : 1;
    }
}

static bool fieldChar(char16_t c) { return isWordChar(c) || c == u' ' || c == u'-' || c == u'.'; }

std::vector<std::string> findFields(const Document& d) {
    std::vector<std::string> out;
    for (auto& b : d.blocks) {
        if (!b.isText()) continue;
        size_t i = 0;
        while ((i = b.text.find(u'{', i)) != Text::npos) {
            size_t e = b.text.find(u'}', i);
            if (e == Text::npos) break;
            Text name = b.text.substr(i + 1, e - i - 1);
            bool ok = !name.empty() && name.size() <= 40 && name.front() != u' ' && name.back() != u' ' &&
                      std::all_of(name.begin(), name.end(), fieldChar);
            if (ok) {
                std::string n = utf8Of(name);
                if (std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
                i = e + 1;
            } else {
                i = i + 1;
            }
        }
    }
    return out;
}

Document fillFields(const Document& src, const std::map<std::string, std::string>& values) {
    Document d = src;
    for (auto& [name, value] : values) {
        if (value.empty()) continue;
        Text key = u"{" + textOf(name) + u"}";
        Text val = textOf(value);
        for (auto& b : d.blocks) {
            if (!b.isText()) continue;
            size_t i = 0;
            while ((i = b.text.find(key, i)) != Text::npos) {
                CharFmt f = fmtAt(b, (int)i + 1);
                eraseText(b, (int)i, (int)(i + key.size()));
                insertText(b, (int)i, val, f);
                i += val.size();
            }
        }
    }
    return d;
}

}  // namespace sc::fmt
