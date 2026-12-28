// DOC (Word 97-2003) import, read only (ADR-0009, question 4). Portable: own Compound File reader and piece table.
// Goal: open an old contract, clean it and save it as DOCX or PDF. Text, basic character and paragraph formatting,
// simple tables, page and section breaks, headers, footers and properties come in; pictures are reported.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include "formats/formats.h"

namespace sc::fmt {

using namespace doc;

namespace {

uint16_t u16(const Bytes& b, size_t o) { return o + 2 <= b.size() ? (uint16_t)(b[o] | (b[o + 1] << 8)) : 0; }
uint32_t u32(const Bytes& b, size_t o) {
    return o + 4 <= b.size() ? (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) | ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24) : 0;
}
int16_t s16(const Bytes& b, size_t o) { return (int16_t)u16(b, o); }

// ---------------------------------------------------------------- Compound File Binary

class Cfb {
public:
    bool open(const Bytes& d) {
        d_ = &d;
        if (d.size() < 512 || memcmp(d.data(), "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) != 0) return false;
        sectorSize_ = 1u << u16(d, 0x1E);
        miniSize_ = 1u << u16(d, 0x20);
        if (sectorSize_ != 512 && sectorSize_ != 4096) return false;
        uint32_t nFat = u32(d, 0x2C), dirStart = u32(d, 0x30), miniStart = u32(d, 0x3C), nMini = u32(d, 0x40);
        uint32_t difat = u32(d, 0x44), nDifat = u32(d, 0x48);
        cutoff_ = u32(d, 0x38);
        std::vector<uint32_t> fatSectors;
        for (int i = 0; i < 109 && fatSectors.size() < nFat; ++i) fatSectors.push_back(u32(d, 0x4C + (size_t)i * 4));
        for (uint32_t k = 0; k < nDifat && difat < 0xFFFFFFFA && fatSectors.size() < nFat; ++k) {
            size_t off = offsetOf(difat);
            uint32_t per = sectorSize_ / 4 - 1;
            for (uint32_t i = 0; i < per && fatSectors.size() < nFat; ++i) fatSectors.push_back(u32(d, off + (size_t)i * 4));
            difat = u32(d, off + (size_t)per * 4);
        }
        for (uint32_t s : fatSectors) {
            size_t off = offsetOf(s);
            for (uint32_t i = 0; i < sectorSize_ / 4; ++i) fat_.push_back(u32(d, off + (size_t)i * 4));
        }
        Bytes mf = chain(miniStart, (size_t)nMini * sectorSize_, false);
        for (size_t i = 0; i + 4 <= mf.size(); i += 4) miniFat_.push_back(u32(mf, i));
        Bytes dir = chain(dirStart, SIZE_MAX, false);
        for (size_t o = 0; o + 128 <= dir.size(); o += 128) {
            Entry e;
            uint16_t nl = u16(dir, o + 64);
            for (size_t k = 0; k + 2 <= nl && k < 64; k += 2) {
                char16_t c = (char16_t)u16(dir, o + k);
                if (c) e.name += c;
            }
            e.type = dir[o + 66];
            e.start = u32(dir, o + 116);
            e.size = u32(dir, o + 120);
            entries_.push_back(e);
        }
        if (entries_.empty() || entries_[0].type != 5) return false;
        miniStream_ = chain(entries_[0].start, entries_[0].size, false);
        return true;
    }
    bool stream(const std::u16string& name, Bytes& out) {
        for (auto& e : entries_) {
            if (e.type != 2 || e.name != name) continue;
            out = chain(e.start, e.size, e.size < cutoff_);
            return true;
        }
        return false;
    }

private:
    struct Entry { std::u16string name; uint8_t type = 0; uint32_t start = 0, size = 0; };
    const Bytes* d_ = nullptr;
    uint32_t sectorSize_ = 512, miniSize_ = 64, cutoff_ = 4096;
    std::vector<uint32_t> fat_, miniFat_;
    std::vector<Entry> entries_;
    Bytes miniStream_;

    size_t offsetOf(uint32_t sector) const { return (size_t)(sector + 1) * sectorSize_; }
    Bytes chain(uint32_t start, size_t size, bool mini) {
        Bytes out;
        const Bytes& d = *d_;
        uint32_t s = start;
        size_t guard = 0;
        uint32_t unit = mini ? miniSize_ : sectorSize_;
        const std::vector<uint32_t>& table = mini ? miniFat_ : fat_;
        while (s < 0xFFFFFFFA && out.size() < size && guard++ < 2000000) {
            size_t off = mini ? (size_t)s * unit : offsetOf(s);
            const Bytes& src = mini ? miniStream_ : d;
            if (off >= src.size()) break;
            size_t n = std::min<size_t>(unit, src.size() - off);
            out.insert(out.end(), src.begin() + (long)off, src.begin() + (long)(off + n));
            if (s >= table.size()) break;
            s = table[s];
        }
        if (size != SIZE_MAX && out.size() > size) out.resize(size);
        return out;
    }
};

// ---------------------------------------------------------------- property sets (SummaryInformation)

void propertySet(const Bytes& b, std::map<uint32_t, std::string>& strings, std::map<uint32_t, uint64_t>& times) {
    if (b.size() < 48) return;
    uint32_t secOff = u32(b, 44);
    if (secOff + 8 > b.size()) return;
    uint32_t count = u32(b, secOff + 4);
    int codepage = 1252;
    for (uint32_t i = 0; i < count && i < 200; ++i) {
        uint32_t id = u32(b, secOff + 8 + (size_t)i * 8), off = u32(b, secOff + 12 + (size_t)i * 8);
        size_t p = secOff + off;
        if (p + 8 > b.size()) continue;
        uint32_t type = u32(b, p);
        if (id == 1 && type == 2) codepage = u16(b, p + 4);
        if (type == 30) {
            uint32_t len = u32(b, p + 4);
            if (p + 8 + len > b.size()) continue;
            Bytes raw(b.begin() + (long)(p + 8), b.begin() + (long)(p + 8 + len));
            while (!raw.empty() && raw.back() == 0) raw.pop_back();
            Text t = codepage == 65001 ? textOf(std::string(raw.begin(), raw.end())) : decode(raw, codepage == 1251 ? Encoding::Cp1251 : Encoding::Cp1252);
            strings[id] = utf8Of(t);
        } else if (type == 31) {
            uint32_t len = u32(b, p + 4);
            Text t;
            for (uint32_t k = 0; k < len && p + 8 + k * 2 + 2 <= b.size(); ++k) { char16_t c = (char16_t)u16(b, p + 8 + k * 2); if (c) t += c; }
            strings[id] = utf8Of(t);
        } else if (type == 64) {
            times[id] = (uint64_t)u32(b, p + 4) | ((uint64_t)u32(b, p + 8) << 32);
        }
    }
}

std::string isoOfFiletime(uint64_t ft) {
    if (ft < 116444736000000000ULL) return {};
    int64_t secs = (int64_t)((ft - 116444736000000000ULL) / 10000000ULL);
    int64_t days = secs / 86400, rem = secs % 86400;
    // civil from days (Howard Hinnant)
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, dd = doy - (153 * mp + 2) / 5 + 1, mm = mp < 10 ? mp + 3 : mp - 9;
    y += mm <= 2;
    char buf[32];
    snprintf(buf, sizeof(buf), "%04lld-%02u-%02uT%02lld:%02lld:%02lldZ", (long long)y, mm, dd, (long long)(rem / 3600), (long long)(rem / 60 % 60), (long long)(rem % 60));
    return buf;
}

// ---------------------------------------------------------------- Word document

struct Piece { uint32_t cp0, cp1, fc; bool compressed; };
struct Fkp { uint32_t fc0, fc1; Bytes grpprl; uint16_t istd = 0; };

class Reader {
public:
    Reader(const Bytes& data, ImportResult& r) : data_(data), res_(r), d_(r.doc) {}

    bool run() {
        Cfb cfb;
        if (!cfb.open(data_) || !cfb.stream(u"WordDocument", wd_)) { res_.error = "corrupt"; return false; }
        if (u16(wd_, 0) != 0xA5EC) { res_.error = "unsupported"; return false; }
        uint16_t flags = u16(wd_, 0x0A);
        if (flags & 0x0100) { res_.error = "encrypted"; return false; }
        bool table1 = (flags & 0x0200) != 0;
        if (!cfb.stream(table1 ? u"1Table" : u"0Table", tbl_)) { res_.error = "corrupt"; return false; }
        // FIB: base, then csw shorts, cslw longs, cbRgFcLcb pairs
        size_t p = 32;
        uint16_t csw = u16(wd_, p);
        p += 2 + (size_t)csw * 2;
        uint16_t cslw = u16(wd_, p);
        size_t lw = p + 2;
        ccpText_ = u32(wd_, lw + 3 * 4);
        ccpFtn_ = u32(wd_, lw + 4 * 4);
        ccpHdd_ = u32(wd_, lw + 5 * 4);
        p = lw + (size_t)cslw * 4;
        fcl_ = p + 2;
        auto fc = [&](size_t off) { return u32(wd_, fcl_ + off); };
        if (!pieces(fc(0x108), fc(0x10C))) { res_.error = "corrupt"; return false; }
        fonts(fc(0x78), fc(0x7C));
        styles(fc(0x08), fc(0x0C));
        listTables(fc(0x248), fc(0x24C), fc(0x250), fc(0x254));
        bte(fc(0x68), fc(0x6C), true);
        bte(fc(0x60), fc(0x64), false);
        sections(fc(0x30), fc(0x34));
        headers(fc(0x58), fc(0x5C));
        body();
        properties(cfb);
        if (pictures_) res_.report.add("images", pictures_);
        if (lists_) res_.report.add("word_lists", lists_);
        for (auto& b : d_.blocks) normalizeRuns(b);
        d_.ensureNotEmpty();
        uint64_t id = 1;
        for (auto& b : d_.blocks) { b.id = id++; b.version = ++d_.verSeq; }
        d_.nextId = id;
        d_.profile = ProfileMode::Classic;
        return true;
    }

private:
    const Bytes& data_;
    ImportResult& res_;
    Document& d_;
    Bytes wd_, tbl_;
    size_t fcl_ = 0;
    uint32_t ccpText_ = 0, ccpFtn_ = 0, ccpHdd_ = 0;
    std::vector<Piece> pieces_;
    std::vector<std::string> fontNames_;
    std::vector<Fkp> papx_, chpx_;
    std::map<uint16_t, StyleId> styleOf_;              // istd -> our style, from the built-in style id (sti)
    std::map<uint32_t, std::vector<std::pair<int, int>>> lstLevels_;   // lsid -> (nfc, start) per level
    std::vector<uint32_t> lfoLsid_;                    // ilfo - 1 -> lsid

    void styles(uint32_t fc, uint32_t lcb) {
        if (!lcb || (size_t)fc + lcb > tbl_.size()) return;
        uint16_t cbStshi = u16(tbl_, fc);
        uint16_t cstd = u16(tbl_, fc + 2);
        size_t p = fc + 2 + cbStshi;
        for (uint16_t istd = 0; istd < cstd && p + 2 <= (size_t)fc + lcb; ++istd) {
            uint16_t cb = u16(tbl_, p);
            if (cb >= 2) {
                uint16_t sti = u16(tbl_, p + 2) & 0x0FFF;
                if (sti >= 1 && sti <= 6) styleOf_[istd] = (StyleId)((int)StyleId::H1 + sti - 1);
                else if (sti == 62) styleOf_[istd] = StyleId::Title;
                else if (sti == 0) styleOf_[istd] = StyleId::Normal;
            }
            p += 2 + cb;
        }
    }

    void listTables(uint32_t fcLst, uint32_t lcbLst, uint32_t fcLfo, uint32_t lcbLfo) {
        if (lcbLst >= 2 && (size_t)fcLst + lcbLst <= tbl_.size()) {
            uint16_t n = u16(tbl_, fcLst);
            size_t lvl = fcLst + lcbLst;   // the levels follow the list headers
            for (uint16_t i = 0; i < n; ++i) {
                size_t h = fcLst + 2 + (size_t)i * 28;
                uint32_t lsid = u32(tbl_, h);
                bool simple = (tbl_[h + 26] & 1) != 0;
                int levels = simple ? 1 : 9;
                auto& v = lstLevels_[lsid];
                for (int k = 0; k < levels && lvl + 28 <= tbl_.size(); ++k) {
                    int start = (int)u32(tbl_, lvl);
                    int nfc = tbl_[lvl + 4];
                    uint8_t cbChpx = tbl_[lvl + 24], cbPapx = tbl_[lvl + 25];
                    lvl += 28 + cbPapx + cbChpx;
                    uint16_t cch = u16(tbl_, lvl);
                    lvl += 2 + (size_t)cch * 2;
                    v.push_back({nfc, std::max(0, start)});
                }
            }
        }
        if (lcbLfo >= 4 && (size_t)fcLfo + lcbLfo <= tbl_.size()) {
            uint32_t n = u32(tbl_, fcLfo);
            for (uint32_t i = 0; i < n && fcLfo + 4 + (size_t)(i + 1) * 16 <= tbl_.size(); ++i) lfoLsid_.push_back(u32(tbl_, fcLfo + 4 + (size_t)i * 16));
        }
    }

    ListKind listKind(int ilfo, int ilvl, int& start) {
        start = 1;
        if (ilfo > 0 && (size_t)ilfo <= lfoLsid_.size()) {
            auto it = lstLevels_.find(lfoLsid_[(size_t)ilfo - 1]);
            if (it != lstLevels_.end() && !it->second.empty() && it->second[(size_t)std::clamp(ilvl, 0, (int)it->second.size() - 1)].first == 255)
                return ListKind::None;   // outline numbering without a number (headings)
        }
        if (ilfo <= 0 || (size_t)ilfo > lfoLsid_.size()) return ListKind::Bullet;
        auto it = lstLevels_.find(lfoLsid_[(size_t)ilfo - 1]);
        if (it == lstLevels_.end() || it->second.empty()) return ListKind::Bullet;
        auto [nfc, st] = it->second[(size_t)std::clamp(ilvl, 0, (int)it->second.size() - 1)];
        start = std::max(1, st);
        switch (nfc) {
            case 0: return ListKind::Decimal;
            case 1: return ListKind::UpperRoman;
            case 2: return ListKind::LowerRoman;
            case 3: return ListKind::UpperLetter;
            case 4: return ListKind::LowerLetter;
            default: return ListKind::Bullet;
        }
    }

    struct Sect { uint32_t cpEnd; SectionProps sp; };
    std::vector<Sect> sects_;
    int pictures_ = 0, lists_ = 0;

    bool pieces(uint32_t fcClx, uint32_t lcb) {
        size_t p = fcClx, e = (size_t)fcClx + lcb;
        if (e > tbl_.size() || lcb == 0) return false;
        while (p < e && tbl_[p] == 0x01) p += 3 + u16(tbl_, p + 1);
        if (p >= e || tbl_[p] != 0x02) return false;
        uint32_t lcbPcd = u32(tbl_, p + 1);
        size_t plc = p + 5;
        uint32_t n = (lcbPcd - 4) / 12;
        for (uint32_t i = 0; i < n; ++i) {
            Piece pc;
            pc.cp0 = u32(tbl_, plc + (size_t)i * 4);
            pc.cp1 = u32(tbl_, plc + (size_t)(i + 1) * 4);
            uint32_t fcv = u32(tbl_, plc + (size_t)(n + 1) * 4 + (size_t)i * 8 + 2);
            pc.compressed = (fcv & 0x40000000) != 0;
            pc.fc = pc.compressed ? (fcv & 0x3FFFFFFF) / 2 : fcv;
            pieces_.push_back(pc);
        }
        return !pieces_.empty();
    }

    // CP -> character and its file offset
    bool charAt(uint32_t cp, char16_t& ch, uint32_t& fcOut) const {
        for (auto& pc : pieces_) {
            if (cp < pc.cp0 || cp >= pc.cp1) continue;
            uint32_t k = cp - pc.cp0;
            if (pc.compressed) {
                uint32_t off = pc.fc + k;
                if (off >= wd_.size()) return false;
                uint8_t b = wd_[off];
                ch = cp1252(b);
                fcOut = off;
            } else {
                uint32_t off = pc.fc + k * 2;
                if (off + 1 >= wd_.size()) return false;
                ch = (char16_t)u16(wd_, off);
                fcOut = off;
            }
            return true;
        }
        return false;
    }
    static char16_t cp1252(uint8_t b) {
        if (b < 0x80 || b >= 0xA0) return b;
        Text t = decode(Bytes{b}, Encoding::Cp1252);
        return t.empty() ? u'?' : t[0];
    }

    void fonts(uint32_t fc, uint32_t lcb) {
        if (!lcb || (size_t)fc + lcb > tbl_.size()) return;
        uint16_t n = u16(tbl_, fc);
        size_t p = fc + 4;
        for (uint16_t i = 0; i < n && p < (size_t)fc + lcb; ++i) {
            uint8_t len = tbl_[p];
            std::string name;
            for (size_t k = p + 40; k + 1 < p + 1 + len; k += 2) {
                char16_t c = (char16_t)u16(tbl_, k);
                if (!c) break;
                name += utf8Of(Text(1, c));
            }
            fontNames_.push_back(name);
            p += 1 + (size_t)len;
        }
    }

    void bte(uint32_t fc, uint32_t lcb, bool para) {
        if (!lcb || (size_t)fc + lcb > tbl_.size()) return;
        uint32_t n = (lcb - 4) / 8;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t pn = u32(tbl_, fc + (size_t)(n + 1) * 4 + (size_t)i * 4) & 0x3FFFFF;
            size_t page = (size_t)pn * 512;
            if (page + 512 > wd_.size()) continue;
            uint8_t crun = wd_[page + 511];
            for (uint8_t r = 0; r < crun; ++r) {
                Fkp f;
                f.fc0 = u32(wd_, page + (size_t)r * 4);
                f.fc1 = u32(wd_, page + (size_t)(r + 1) * 4);
                if (para) {
                    uint8_t bOff = wd_[page + (size_t)(crun + 1) * 4 + (size_t)r * 13];
                    if (bOff) {
                        size_t q = page + (size_t)bOff * 2;
                        uint8_t cb = wd_[q];
                        size_t len;
                        if (cb == 0) { len = 2 * (size_t)wd_[q + 1]; q += 2; }
                        else { len = 2 * (size_t)cb - 1; q += 1; }
                        if (q + len <= page + 512 && len >= 2) {
                            f.istd = u16(wd_, q);
                            f.grpprl.assign(wd_.begin() + (long)(q + 2), wd_.begin() + (long)(q + len));
                        }
                    }
                    papx_.push_back(std::move(f));
                } else {
                    uint8_t bOff = wd_[page + (size_t)(crun + 1) * 4 + r];
                    if (bOff) {
                        size_t q = page + (size_t)bOff * 2;
                        uint8_t cb = wd_[q];
                        if (q + 1 + cb <= page + 512) f.grpprl.assign(wd_.begin() + (long)(q + 1), wd_.begin() + (long)(q + 1 + cb));
                    }
                    chpx_.push_back(std::move(f));
                }
            }
        }
    }

    static const Fkp* find(const std::vector<Fkp>& v, uint32_t fc) {
        for (auto& f : v) if (fc >= f.fc0 && fc < f.fc1) return &f;
        return nullptr;
    }

    // sprm iteration: operand size from the spra bits (Word 97 sprms)
    template <class F> static void sprms(const Bytes& g, F fn) {
        size_t p = 0;
        while (p + 2 <= g.size()) {
            uint16_t op = u16(g, p);
            p += 2;
            int spra = op >> 13;
            size_t len;
            switch (spra) {
                case 0: case 1: len = 1; break;
                case 2: case 4: case 5: len = 2; break;
                case 3: len = 4; break;
                case 7: len = 3; break;
                default:
                    if (op == 0xD608) len = p + 2 <= g.size() ? (size_t)u16(g, p) + 1 : 0;
                    else len = p < g.size() ? (size_t)g[p] + 1 : 0;
                    break;
            }
            if (p + len > g.size()) break;
            fn(op, p, len, g);
            p += len;
        }
    }

    void sections(uint32_t fc, uint32_t lcb) {
        if (!lcb || (size_t)fc + lcb > tbl_.size()) return;
        uint32_t n = (lcb - 4) / 16;
        for (uint32_t i = 0; i < n; ++i) {
            Sect s;
            s.cpEnd = u32(tbl_, fc + (size_t)(i + 1) * 4);
            uint32_t fcSepx = u32(tbl_, fc + (size_t)(n + 1) * 4 + (size_t)i * 12 + 2);
            if (fcSepx != 0xFFFFFFFF && fcSepx + 2 <= wd_.size()) {
                uint16_t cb = u16(wd_, fcSepx);
                if (fcSepx + 2 + cb <= wd_.size()) {
                    Bytes g(wd_.begin() + fcSepx + 2, wd_.begin() + fcSepx + 2 + cb);
                    int orient = 1;
                    sprms(g, [&](uint16_t op, size_t q, size_t, const Bytes& gg) {
                        switch (op) {
                            case 0xB01F: s.sp.pageW = u16(gg, q); break;
                            case 0xB020: s.sp.pageH = u16(gg, q); break;
                            case 0xB021: s.sp.marginL = u16(gg, q); break;
                            case 0xB022: s.sp.marginR = u16(gg, q); break;
                            case 0x9023: s.sp.marginT = std::abs(s16(gg, q)); break;
                            case 0x9024: s.sp.marginB = std::abs(s16(gg, q)); break;
                            case 0xB017: s.sp.headerDist = u16(gg, q); break;
                            case 0xB018: s.sp.footerDist = u16(gg, q); break;
                            case 0x301D: orient = gg[q]; break;
                            case 0x300A: s.sp.firstDifferent = gg[q] != 0; break;
                        }
                    });
                    if (orient == 2 || s.sp.pageW > s.sp.pageH) {
                        s.sp.landscape = true;
                        if (s.sp.pageW > s.sp.pageH) std::swap(s.sp.pageW, s.sp.pageH);
                    }
                }
            }
            sects_.push_back(s);
        }
    }

    // The text of a header or footer story; page number and page count fields become "{PAGE}" and "{PAGES}".
    Text storyText(uint32_t a, uint32_t e) {
        Text t;
        struct Field { std::string code; bool result = false, skip = false; };
        std::vector<Field> fs;
        auto shown = [&](size_t upTo) {
            for (size_t i = 0; i < upTo; ++i) if (!fs[i].result || fs[i].skip) return false;
            return true;
        };
        auto token = [&](Field& f) {
            int k = pageFieldKind(f.code);
            f.code.clear();
            if (!k || !shown(fs.size() - 1)) return false;
            t += k == 1 ? kPageField : kPagesField;
            return true;
        };
        for (uint32_t cp = a; cp < e; ++cp) {
            char16_t c;
            uint32_t f;
            if (!charAt(cp, c, f)) break;
            if (c == 0x13) { fs.push_back({}); continue; }
            if (c == 0x14) { if (!fs.empty()) { bool tk = token(fs.back()); fs.back().result = true; fs.back().skip = tk; } continue; }
            if (c == 0x15) { if (!fs.empty()) { if (!fs.back().result) token(fs.back()); fs.pop_back(); } continue; }
            if (!fs.empty() && !fs.back().result) { fs.back().code += (char)c; continue; }
            if (!shown(fs.size())) continue;   // the cached page number
            if (c == 0x0D) { t += u'\n'; continue; }
            if (c == 0x0B) { t += u' '; continue; }
            if (c < 0x20 && c != 0x09) continue;
            t += c == 0x09 ? u' ' : c;
        }
        while (!t.empty() && (t.back() == u'\n' || t.back() == u' ')) t.pop_back();
        size_t s = t.find_first_not_of(u"\n ");
        return s == Text::npos ? Text() : t.substr(s);
    }

    void headers(uint32_t fc, uint32_t lcb) {
        if (!lcb || !ccpHdd_ || (size_t)fc + lcb > tbl_.size()) return;
        uint32_t n = lcb / 4;
        std::vector<uint32_t> cps;
        for (uint32_t i = 0; i < n; ++i) cps.push_back(u32(tbl_, fc + (size_t)i * 4));
        uint32_t base = ccpText_ + ccpFtn_;
        // stories: 6 separators, then per section: even header, odd header, even footer, odd footer, first header, first footer
        auto story = [&](size_t k) -> Text {
            if (k + 1 >= cps.size()) return {};
            return storyText(base + cps[k], base + cps[k + 1]);
        };
        // paragraph alignment of the old format is not read: text is centred, a page number that stands alone
        // goes to the top right or the bottom centre, as before
        auto fold = [&](SectionProps& sp, bool header, const Text& t) {
            std::vector<HfPara> ps;
            size_t i = 0;
            while (i <= t.size()) {
                size_t e = t.find(u'\n', i);
                if (e == Text::npos) e = t.size();
                ps.push_back({t.substr(i, e - i), header ? Align::Right : Align::Center});
                i = e + 1;
            }
            applyHeaderFooter(sp, header, ps);
        };
        for (size_t s = 0; s < std::max<size_t>(1, sects_.size()); ++s) {
            size_t k = 6 + s * 6;
            Text h = story(k + 1), f = story(k + 3);
            if (s >= sects_.size()) sects_.push_back({ccpText_, SectionProps{}});
            SectionProps& sp = sects_[s].sp;
            fold(sp, true, h);
            fold(sp, false, f);
            sp.headerAlign = sp.footerAlign = 1;
            // an empty story in a later section inherits the previous one, as in Word
            if (s > 0 && h.empty()) { sp.header = sects_[s - 1].sp.header; if (sects_[s - 1].sp.pageNumbers == 3) sp.pageNumbers = 3; }
            if (s > 0 && f.empty()) { sp.footer = sects_[s - 1].sp.footer; if (!sp.pageNumbers) sp.pageNumbers = sects_[s - 1].sp.pageNumbers; }
        }
    }

    void charFmt(const Fkp* f, CharFmt& cf) {
        if (!f) return;
        sprms(f->grpprl, [&](uint16_t op, size_t q, size_t, const Bytes& g) {
            auto toggle = [&](int8_t& field) { uint8_t v = g[q]; field = v == 0 ? 0 : v == 1 ? 1 : v == 0x81 ? 1 : field; };
            switch (op) {
                case 0x0835: toggle(cf.bold); break;
                case 0x0836: toggle(cf.italic); break;
                case 0x0837: toggle(cf.strike); break;
                case 0x2A3E: cf.underline = g[q] ? 1 : 0; break;
                case 0x4A43: cf.size = u16(g, q) * 10; break;
                case 0x2A48: cf.vert = g[q] == 1 ? 1 : g[q] == 2 ? 2 : 0; break;
                case 0x4A4F: { uint16_t ftc = u16(g, q); if (ftc < fontNames_.size()) cf.font = fontNames_[ftc]; break; }
                case 0x6870: { uint32_t c = u32(g, q); if (!(c & 0xFF000000)) { uint32_t rgb = ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); if (rgb) cf.color = rgb; } break; }
                case 0x2A42: {
                    static const uint32_t ico[] = {0, 0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0};
                    uint8_t k = g[q];
                    if (k > 1 && k < 17 && cf.color < 0) cf.color = ico[k];
                    break;
                }
                case 0x2A0C: {
                    static const uint32_t hl[] = {0, 0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0};
                    uint8_t k = g[q];
                    if (k > 0 && k < 17) cf.highlight = hl[k];
                    break;
                }
            }
        });
    }

    struct Para { ParaFmt pf; StyleId style = StyleId::Normal; bool inTable = false, rowEnd = false; int ilfo = 0, ilvl = 0; std::vector<int32_t> cellx; int border = -1; };

    Para paraFmt(const Fkp* f) {
        Para p;
        if (!f) return p;
        auto st = styleOf_.find(f->istd);
        if (st != styleOf_.end()) p.style = st->second;
        else if (styleOf_.empty() && f->istd >= 1 && f->istd <= 6) p.style = (StyleId)((int)StyleId::H1 + f->istd - 1);
        sprms(f->grpprl, [&](uint16_t op, size_t q, size_t len, const Bytes& g) {
            switch (op) {
                case 0x2403: case 0x2461: { uint8_t j = g[q]; p.pf.align = j == 1 ? Align::Center : j == 2 ? Align::Right : (j == 3 || j >= 4) ? Align::Justify : Align::Left; break; }
                case 0x840F: case 0x845E: p.pf.indentL = s16(g, q); break;
                case 0x840E: case 0x845D: p.pf.indentR = s16(g, q); break;
                case 0x8411: case 0x8460: p.pf.firstLine = s16(g, q); break;
                case 0xA413: p.pf.spaceBefore = u16(g, q); break;
                case 0xA414: p.pf.spaceAfter = u16(g, q); break;
                case 0x6412: { int16_t dya = s16(g, q); uint16_t mult = u16(g, q + 2); if (mult && dya > 0) p.pf.lineSpacing = std::clamp((int)std::lround(dya * 100.0 / 240), 50, 400); break; }
                case 0x2406: p.pf.keepNext = g[q] ? 1 : -1; break;
                case 0x2407: p.pf.pageBreakBefore = g[q] ? 1 : -1; break;
                case 0x2416: p.inTable = g[q] != 0; break;
                case 0x2417: p.rowEnd = g[q] != 0; break;
                case 0x6649: if (u32(g, q) > 0) p.inTable = true; break;
                case 0x460B: p.ilfo = u16(g, q); break;
                case 0x260A: p.ilvl = g[q]; break;
                case 0x2640: { uint8_t lv = g[q]; if (lv < 6 && p.style == StyleId::Normal) p.style = (StyleId)((int)StyleId::H1 + lv); break; }
                case 0x6426: { uint8_t w = g[q], type = g[q + 1]; if (type) p.border = type == 3 ? 2 : w >= 12 ? 1 : 0; break; }
                case 0xC64F: { if (len >= 9) { uint8_t w = g[q + 5], type = g[q + 6]; if (type && type != 0xFF) p.border = type == 3 ? 2 : w >= 12 ? 1 : 0; } break; }
                case 0xD608: {
                    // table row definition: cell count, then boundaries
                    if (len < 3) break;
                    uint8_t itc = g[q + 2];
                    for (int k = 0; k <= itc && q + 3 + (size_t)k * 2 + 2 <= g.size(); ++k) p.cellx.push_back(s16(g, q + 3 + (size_t)k * 2));
                    break;
                }
            }
        });
        return p;
    }

    void body() {
        Block cur;
        cur.kind = BlockKind::Paragraph;
        std::vector<Block> cells;      // paragraphs of the row being read, with their column
        std::vector<int> cellOfPara;
        int col = 0;
        uint32_t tableId = 0, nextTable = 1;
        int row = 0;
        bool lastRow = false;
        int field = 0;
        std::string code, link;
        std::vector<bool> fieldResult;
        size_t sectIdx = 0;
        auto pushPara = [&](uint32_t fcEnd, bool cellEnd) {
            Para pp = paraFmt(find(papx_, fcEnd));
            cur.pf = pp.pf;
            cur.style = pp.style;
            if (pp.ilfo > 0) {
                int start = 1;
                ListKind k = listKind(pp.ilfo, pp.ilvl, start);
                if (lstLevels_.empty()) ++lists_;
                if (k != ListKind::None) {
                    cur.list = {k, (uint8_t)std::clamp(pp.ilvl, 0, 8), (uint32_t)(5000 + pp.ilfo), start};
                    cur.pf.indentL = cur.pf.firstLine = kUnset;
                }
            }
            if (pp.border >= 0 && cur.length() == 0 && !pp.inTable && !pp.rowEnd) {
                Block s;
                s.kind = BlockKind::Separator;
                s.sepKind = (int8_t)pp.border;
                if (lastRow) { tableId = 0; lastRow = false; }
                d_.blocks.push_back(s);
                cur = Block{};
                return;
            }
            if (pp.rowEnd) {
                // end of a table row: the collected cells get their widths
                if (!tableId || !lastRow) { if (!tableId) { tableId = nextTable++; row = 0; } }
                for (size_t k = 0; k < cells.size(); ++k) {
                    int c = cellOfPara[k];
                    int32_t w = (size_t)c + 1 < pp.cellx.size() ? pp.cellx[(size_t)c + 1] - pp.cellx[(size_t)c] : 0;
                    cells[k].cell = {tableId, (uint16_t)row, (uint16_t)c, 1, 0, std::max(0, w), -1, false};
                    d_.blocks.push_back(std::move(cells[k]));
                }
                cells.clear();
                cellOfPara.clear();
                ++row;
                col = 0;
                lastRow = true;
                cur = Block{};
                return;
            }
            if (pp.inTable) {
                cells.push_back(std::move(cur));
                cellOfPara.push_back(col);
                if (cellEnd) ++col;
                cur = Block{};
                return;
            }
            if (lastRow) { tableId = 0; lastRow = false; }
            d_.blocks.push_back(std::move(cur));
            cur = Block{};
        };
        for (uint32_t cp = 0; cp < ccpText_; ++cp) {
            char16_t c;
            uint32_t fc;
            if (!charAt(cp, c, fc)) break;
            // fields: the code is hidden, the result shows; HYPERLINK results become links
            if (c == 0x13) { ++field; code.clear(); fieldResult.push_back(false); continue; }
            if (c == 0x14) {
                if (!fieldResult.empty()) fieldResult.back() = true;
                size_t h = code.find("HYPERLINK");
                if (h != std::string::npos) {
                    size_t q1 = code.find('"', h), q2 = q1 == std::string::npos ? q1 : code.find('"', q1 + 1);
                    if (q2 != std::string::npos) link = code.substr(q1 + 1, q2 - q1 - 1);
                }
                continue;
            }
            if (c == 0x15) { if (field) --field; if (!fieldResult.empty()) fieldResult.pop_back(); link.clear(); continue; }
            if (!fieldResult.empty() && !fieldResult.back()) { code += c < 0x80 ? (char)c : ' '; continue; }
            CharFmt cf;
            charFmt(find(chpx_, fc), cf);
            if (!link.empty()) cf.link = link;
            switch (c) {
                case 0x0D: pushPara(fc, false); continue;
                case 0x07: pushPara(fc, true); continue;
                case 0x0B: insertText(cur, cur.length(), Text(1, kLineBreak), cf); continue;
                case 0x09: insertText(cur, cur.length(), u"\t", cf); continue;
                case 0x1E: insertText(cur, cur.length(), Text(1, (char16_t)0x2011), cf); continue;
                case 0x1F: insertText(cur, cur.length(), Text(1, (char16_t)0x00AD), cf); continue;
                case 0x0C: {
                    // page break, or the end of a section
                    bool sectionEnd = sectIdx < sects_.size() && cp + 1 == sects_[sectIdx].cpEnd;
                    if (cur.length()) pushPara(fc, false);
                    Block b;
                    if (sectionEnd && sectIdx + 1 < sects_.size()) {
                        b.kind = BlockKind::SectionBreak;
                        b.sect = sects_[sectIdx + 1].sp;
                        ++sectIdx;
                    } else {
                        b.kind = BlockKind::PageBreak;
                    }
                    d_.blocks.push_back(b);
                    continue;
                }
                case 0x01: case 0x08: ++pictures_; continue;
                default: break;
            }
            if (c < 0x20) continue;
            insertText(cur, cur.length(), Text(1, c), cf);
        }
        if (cur.length()) d_.blocks.push_back(std::move(cur));
        if (!sects_.empty()) d_.firstSection = sects_[0].sp;
        // a trailing empty paragraph is noise
        while (d_.blocks.size() > 1 && d_.blocks.back().isText() && d_.blocks.back().length() == 0 && !d_.blocks.back().cell.in()) d_.blocks.pop_back();
    }

    void properties(Cfb& cfb) {
        Bytes si;
        std::map<uint32_t, std::string> s;
        std::map<uint32_t, uint64_t> t;
        if (cfb.stream(u"\x05SummaryInformation", si)) propertySet(si, s, t);
        static const std::pair<uint32_t, const char*> keys[] = {{2, "title"}, {3, "subject"}, {4, "author"}, {5, "keywords"}, {6, "description"},
                                                                 {8, "lastModifiedBy"}, {9, "revision"}, {18, "application"}};
        for (auto& [id, k] : keys) if (!s[id].empty()) res_.sourceProps[k] = s[id];
        if (!s[7].empty()) res_.traces.push_back("template:" + s[7]);
        if (!s[18].empty()) res_.origin.push_back({"app", s[18]});
        if (t.count(12)) res_.sourceProps["created"] = isoOfFiletime(t[12]);
        if (t.count(13)) res_.sourceProps["modified"] = isoOfFiletime(t[13]);
        if (t.count(11)) res_.sourceProps["printed"] = isoOfFiletime(t[11]);
        Bytes dsi;
        std::map<uint32_t, std::string> s2;
        std::map<uint32_t, uint64_t> t2;
        if (cfb.stream(u"\x05" u"DocumentSummaryInformation", dsi)) propertySet(dsi, s2, t2);
        if (!s2[15].empty()) res_.sourceProps["company"] = s2[15];
        if (!s2[14].empty()) res_.sourceProps["manager"] = s2[14];
        if (!s2[2].empty()) res_.sourceProps["category"] = s2[2];
        for (auto it = res_.sourceProps.begin(); it != res_.sourceProps.end();) it = it->second.empty() ? res_.sourceProps.erase(it) : std::next(it);
    }
};

}  // namespace

ImportResult importDoc(const Bytes& data) {
    ImportResult res;
    Reader r(data, res);
    res.ok = r.run();
    return res;
}

}  // namespace sc::fmt
