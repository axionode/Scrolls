// TXT: encoding detection and conversion with built-in code page tables (portable), import and export.
#include <algorithm>
#include <cstring>

#include "doc/lists.h"
#include "formats/formats.h"

namespace sc::fmt {

using namespace doc;

namespace {

const char16_t kCp1251[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
    0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
    0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
    0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, 0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F};

// KOI8-R: only the letters and a few symbols matter for documents; box drawing maps to U+FFFD
char16_t koi8(unsigned char c) {
    static const char16_t low[32] = {0x044E, 0x0430, 0x0431, 0x0446, 0x0434, 0x0435, 0x0444, 0x0433, 0x0445, 0x0438, 0x0439,
                                     0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F, 0x044F, 0x0440, 0x0441, 0x0442, 0x0443,
                                     0x0436, 0x0432, 0x044C, 0x044B, 0x0437, 0x0448, 0x044D, 0x0449, 0x0447, 0x044A};
    if (c >= 0xC0 && c < 0xE0) return low[c - 0xC0];
    if (c >= 0xE0) return (char16_t)(low[c - 0xE0] - 0x20);
    if (c == 0xA3) return 0x0451;
    if (c == 0xB3) return 0x0401;
    if (c == 0x9A) return 0x00A0;
    if (c == 0x9C) return 0x00B0;
    if (c == 0xBF) return 0x00A9;
    return 0xFFFD;
}

char16_t cp866(unsigned char c) {
    if (c >= 0x80 && c < 0xB0) return (char16_t)(0x0410 + (c - 0x80));
    if (c >= 0xE0 && c < 0xF0) return (char16_t)(0x0440 + (c - 0xE0));
    if (c == 0xF0) return 0x0401;
    if (c == 0xF1) return 0x0451;
    if (c == 0xFC) return 0x2116;
    if (c == 0xFF) return 0x00A0;
    return 0xFFFD;
}

char16_t cp1252(unsigned char c) {
    static const char16_t hi[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    if (c >= 0x80 && c < 0xA0) return hi[c - 0x80];
    return c;
}

char16_t single(Encoding e, unsigned char c) {
    if (c < 0x80) return c;
    switch (e) {
        case Encoding::Cp1251: return kCp1251[c - 0x80];
        case Encoding::Koi8r: return koi8(c);
        case Encoding::Cp866: return cp866(c);
        default: return cp1252(c);
    }
}

bool validUtf8(const Bytes& d, size_t start, bool* nonAscii) {
    *nonAscii = false;
    for (size_t i = start; i < d.size();) {
        unsigned char c = d[i];
        if (c < 0x80) { ++i; continue; }
        *nonAscii = true;
        size_t n = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > d.size()) return false;
        for (size_t k = 1; k < n; ++k) if ((d[i + k] & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

double score(const Text& t) {
    double s = 0;
    static const Text common = u"оеаинтсрвлкмдпуяыьгзбчйхжшюцщэфъё";
    int lat = 0, cyr = 0;
    auto endWord = [&]() {
        if (lat && cyr) s -= 6;   // "Cafй": a Latin word decoded with a Cyrillic code page
        lat = cyr = 0;
    };
    for (char16_t c : t) {
        bool isCyr = c >= 0x0400 && c <= 0x04FF, isLat = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= 0xC0 && c <= 0xFF);
        if (isCyr) ++cyr;
        else if (isLat) ++lat;
        else endWord();
        if (c >= 0x0430 && c <= 0x044F) { size_t k = common.find(c); s += k == Text::npos ? 1 : 3.0 - k / 16.0; }
        else if (c >= 0x0410 && c <= 0x042F) s += 0.4;
        else if (c == 0xFFFD) s -= 4;
        else if (c >= 0x00C0 && c <= 0x00FF) s += 0.6;
    }
    endWord();
    return s;
}

}  // namespace

const char* encodingKey(Encoding e) {
    switch (e) {
        case Encoding::Utf8: return "utf-8";
        case Encoding::Utf8Bom: return "utf-8-bom";
        case Encoding::Utf16Le: return "utf-16le";
        case Encoding::Utf16Be: return "utf-16be";
        case Encoding::Cp1251: return "windows-1251";
        case Encoding::Koi8r: return "koi8-r";
        case Encoding::Cp866: return "cp866";
        case Encoding::Cp1252: return "windows-1252";
    }
    return "utf-8";
}

Encoding detectEncoding(const Bytes& d) {
    if (d.size() >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) return Encoding::Utf8Bom;
    if (d.size() >= 2 && d[0] == 0xFF && d[1] == 0xFE) return Encoding::Utf16Le;
    if (d.size() >= 2 && d[0] == 0xFE && d[1] == 0xFF) return Encoding::Utf16Be;
    // UTF-16 without BOM: many zero bytes on one side
    size_t zEven = 0, zOdd = 0, n = std::min<size_t>(d.size(), 4096);
    for (size_t i = 0; i < n; ++i) if (!d[i]) (i % 2 ? zOdd : zEven)++;
    if (n >= 8 && zOdd > n / 5 && zEven < n / 50) return Encoding::Utf16Le;
    if (n >= 8 && zEven > n / 5 && zOdd < n / 50) return Encoding::Utf16Be;
    bool nonAscii = false;
    if (validUtf8(d, 0, &nonAscii)) return Encoding::Utf8;
    Encoding best = Encoding::Cp1252;
    double bestS = -1e18;
    for (Encoding e : {Encoding::Cp1251, Encoding::Koi8r, Encoding::Cp866, Encoding::Cp1252}) {
        double s = score(decode(d, e));
        if (s > bestS) { bestS = s; best = e; }
    }
    return best;
}

Text decode(const Bytes& d, Encoding e) {
    Text out;
    switch (e) {
        case Encoding::Utf8:
        case Encoding::Utf8Bom: {
            size_t s = (d.size() >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) ? 3 : 0;
            return textOf(std::string_view(reinterpret_cast<const char*>(d.data()) + s, d.size() - s));
        }
        case Encoding::Utf16Le:
        case Encoding::Utf16Be: {
            bool le = e == Encoding::Utf16Le;
            size_t s = (d.size() >= 2 && ((le && d[0] == 0xFF && d[1] == 0xFE) || (!le && d[0] == 0xFE && d[1] == 0xFF))) ? 2 : 0;
            for (size_t i = s; i + 1 < d.size(); i += 2) out.push_back(le ? (char16_t)(d[i] | (d[i + 1] << 8)) : (char16_t)((d[i] << 8) | d[i + 1]));
            return out;
        }
        default:
            out.reserve(d.size());
            for (unsigned char c : d) out.push_back(single(e, c));
            return out;
    }
}

bool encode(const Text& t, Encoding e, Bytes& out, std::vector<char32_t>* bad) {
    out.clear();
    bool ok = true;
    switch (e) {
        case Encoding::Utf8Bom: out = {0xEF, 0xBB, 0xBF}; [[fallthrough]];
        case Encoding::Utf8: {
            std::string s = utf8Of(t);
            out.insert(out.end(), s.begin(), s.end());
            return true;
        }
        case Encoding::Utf16Le:
        case Encoding::Utf16Be: {
            bool le = e == Encoding::Utf16Le;
            out = le ? Bytes{0xFF, 0xFE} : Bytes{0xFE, 0xFF};
            for (char16_t c : t) {
                if (le) { out.push_back((u8)(c & 0xFF)); out.push_back((u8)(c >> 8)); }
                else { out.push_back((u8)(c >> 8)); out.push_back((u8)(c & 0xFF)); }
            }
            return true;
        }
        default:
            for (size_t i = 0; i < t.size();) {
                int len = 1;
                char32_t cp = codePointAt(t, i, &len);
                i += (size_t)len;
                if (cp < 0x80) { out.push_back((u8)cp); continue; }
                int found = -1;
                for (int b = 0x80; b < 0x100; ++b) if (single(e, (unsigned char)b) == cp) { found = b; break; }
                if (found < 0) { ok = false; if (bad) bad->push_back(cp); out.push_back('?'); }
                else out.push_back((u8)found);
            }
            return ok;
    }
}

ImportResult importText(const Bytes& data, Encoding* forced) {
    ImportResult r;
    Encoding e = forced ? *forced : detectEncoding(data);
    r.encoding = encodingKey(e);
    Text t = decode(data, e);
    Document& d = r.doc;
    size_t s = 0;
    while (s <= t.size()) {
        size_t nl = t.find_first_of(u"\r\n", s);
        Text line = t.substr(s, nl == Text::npos ? Text::npos : nl - s);
        d.blocks.push_back(d.makeParagraph(line));
        if (nl == Text::npos) break;
        s = nl + 1;
        if (t[nl] == u'\r' && s < t.size() && t[s] == u'\n') ++s;
    }
    // a final newline does not make an extra empty paragraph
    if (d.blocks.size() > 1 && d.blocks.back().text.empty()) d.blocks.pop_back();
    for (auto& b : d.blocks) {
        Text clean;
        for (char16_t c : b.text) clean.push_back(c == u'\f' ? u' ' : c);
        b.text = clean;
        normalizeRuns(b);
    }
    d.ensureNotEmpty();
    for (auto& b : d.blocks) b.version = ++d.verSeq;
    r.ok = true;
    return r;
}

Bytes exportText(const Document& d, Encoding e, bool crlf) {
    Text t;
    std::vector<Text> labels = listLabels(d.blocks);
    for (size_t i = 0; i < d.blocks.size(); ++i) {
        const Block& b = d.blocks[i];
        if (i) t += crlf ? u"\r\n" : u"\n";
        if (b.kind == BlockKind::Separator) { t += Text(40, u'-'); continue; }
        if (!b.isText()) continue;
        if (b.cell.in()) {
            // a table row per line, cells separated by tabs
            TableOut tb = collectTable(d, i, 9000);
            for (size_t r = 0; r < tb.rows.size(); ++r) {
                if (r) t += crlf ? u"\r\n" : u"\n";
                bool firstCell = true;
                for (auto& c : tb.rows[r].cells) {
                    if (!firstCell) t += u"\t";
                    firstCell = false;
                    for (size_t k = 0; k < c.blocks.size(); ++k) {
                        if (k) t += u" ";
                        Text x = d.blocks[c.blocks[k]].text;
                        for (auto& ch : x) if (ch == kLineBreak || ch == u'\t') ch = u' ';
                        t += x;
                    }
                }
            }
            i = tb.end - 1;
            continue;
        }
        Text line = b.text;
        for (auto& c : line) if (c == kLineBreak) c = u'\n';
        if (b.list.kind != ListKind::None) {
            Text indent((size_t)b.list.level * 2, u' ');
            line = indent + (b.list.kind == ListKind::Bullet ? Text(u"\u2013 ") : labels[i] + u" ") + line;
        }
        t += line;
    }
    if (!t.empty()) t += crlf ? u"\r\n" : u"\n";
    t.erase(std::remove(t.begin(), t.end(), kObject), t.end());   // pictures have no text form
    Bytes out;
    encode(t, e, out);
    return out;
}

}  // namespace sc::fmt
