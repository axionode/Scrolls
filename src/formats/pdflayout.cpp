// Positioned glyphs to an editable document (ADR-0025): lines, columns, paragraphs, headings, lists, tables, pictures.
// Heuristics only: a PDF has no paragraphs, so they are guessed from positions, sizes and gaps.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <cstdio>
#include <cstdlib>

#include "formats/image.h"
#include "formats/pdftext.h"

namespace sc::pdf {

namespace {

using doc::Block;
using doc::CharFmt;

struct F {   // formatting of one code unit
    float size = 0;
    uint32_t color = 0;
    bool bold = false, italic = false, mono = false;
    uint16_t font = 0;
};

struct Seg {
    float x0 = 0, x1 = 0, y = 0, size = 0;
    Text text;
    std::vector<F> fmt;
};

struct Row {
    int page = 0;
    float y = 0, x0 = 0, x1 = 0, size = 0;
    float colL = 0, colR = 0;      // bounds of the text column the row is in
    std::vector<Seg> segs;
    bool image = false;
    const PageImage* im = nullptr;
};

bool isSpace(char16_t c) { return c == u' ' || c == u'\t' || c == 0xA0 || c == 0x2002 || c == 0x2003 || c == 0x2009; }

void appendFmt(Seg& s, const Text& t, const F& f) {
    for (char16_t c : t) {
        char16_t out = c;
        if (c == 0xA0 || c == 0x2002 || c == 0x2003 || c == 0x2009) out = u' ';
        if (c == 0xAD) continue;
        // ligatures spelled out so the text can be searched and edited
        const char16_t* lig = nullptr;
        switch (c) {
            case 0xFB00: lig = u"ff"; break;
            case 0xFB01: lig = u"fi"; break;
            case 0xFB02: lig = u"fl"; break;
            case 0xFB03: lig = u"ffi"; break;
            case 0xFB04: lig = u"ffl"; break;
            default: break;
        }
        if (lig) {
            for (const char16_t* p = lig; *p; ++p) { s.text += *p; s.fmt.push_back(f); }
            continue;
        }
        s.text += out;
        s.fmt.push_back(f);
    }
}

void trimSeg(Seg& s) {
    size_t a = 0, e = s.text.size();
    while (a < e && isSpace(s.text[a])) ++a;
    while (e > a && isSpace(s.text[e - 1])) --e;
    s.text = s.text.substr(a, e - a);
    s.fmt = std::vector<F>(s.fmt.begin() + (long)a, s.fmt.begin() + (long)e);
}

float median(std::vector<float> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + (long)(v.size() / 2), v.end());
    return v[v.size() / 2];
}

// glyphs of one page to lines of segments (a segment ends at a gap wider than about two letters)
std::vector<std::vector<Seg>> pageLines(const PageText& pg) {
    std::vector<const TextChar*> cs;
    cs.reserve(pg.chars.size());
    for (auto& c : pg.chars) if (!c.text.empty()) cs.push_back(&c);
    std::stable_sort(cs.begin(), cs.end(), [](const TextChar* a, const TextChar* b) { return a->y < b->y; });
    std::vector<std::vector<const TextChar*>> groups;
    float gy = 0, gsize = 0;
    for (auto* c : cs) {
        float tol = 0.45f * std::max(c->size, gsize);
        if (groups.empty() || std::fabs(c->y - gy) > tol) {
            groups.push_back({c});
            gy = c->y;
            gsize = c->size;
        } else {
            groups.back().push_back(c);
            if (c->size > gsize) { gsize = c->size; gy = c->y; }
        }
    }
    std::vector<std::vector<Seg>> lines;
    for (auto& g : groups) {
        std::stable_sort(g.begin(), g.end(), [](const TextChar* a, const TextChar* b) { return a->x0 < b->x0; });
        std::vector<Seg> segs;
        Seg cur;
        const TextChar* prev = nullptr;
        for (auto* c : g) {
            bool space = c->text.size() == 1 && isSpace(c->text[0]);
            // the same glyph drawn twice (fake bold, shadows)
            if (prev && !space && c->text == prev->text && std::fabs(c->x0 - prev->x0) < 0.15f * c->size) continue;
            F f{c->size, c->color, c->bold, c->italic, c->mono, c->font};
            if (prev) {
                float gap = c->x0 - prev->x1;
                float sz = std::max(c->size, prev->size);
                if (gap > 1.8f * sz && !cur.text.empty()) {
                    trimSeg(cur);
                    if (!cur.text.empty()) segs.push_back(std::move(cur));
                    cur = Seg{};
                } else if (!space && gap > 0.15f * sz && !cur.text.empty() && !isSpace(cur.text.back())) {
                    appendFmt(cur, u" ", cur.fmt.empty() ? f : cur.fmt.back());
                }
            }
            if (cur.text.empty() && space) { prev = c; continue; }
            if (cur.text.empty()) { cur.x0 = c->x0; cur.y = c->y; cur.size = c->size; }
            if (space) {
                if (!isSpace(cur.text.back())) appendFmt(cur, u" ", f);
            } else {
                appendFmt(cur, c->text, f);
                cur.x1 = std::max(cur.x1, c->x1);
                cur.size = std::max(cur.size, c->size);
            }
            prev = c;
        }
        trimSeg(cur);
        if (!cur.text.empty()) segs.push_back(std::move(cur));
        if (!segs.empty()) lines.push_back(std::move(segs));
    }
    // baseline of a line: the most common one among its segments (superscripts do not move it)
    for (auto& l : lines) {
        float y = l[0].y;
        for (auto& s : l) y = std::max(y, s.y);
        for (auto& s : l) if (std::fabs(s.y - y) < 0.45f * s.size) s.y = y;
    }
    return lines;
}

// one page to rows in reading order; two text columns are read one after the other
std::vector<Row> pageRows(const PageText& pg, int page) {
    auto lines = pageLines(pg);
    std::vector<Seg> all;
    for (auto& l : lines) for (auto& s : l) all.push_back(s);
    float gutter = -1;
    if (all.size() >= 12) {
        int bestLen = 0;
        float bestX = -1;
        int run = 0;
        float runStart = 0;
        for (float x = pg.w * 0.3f; x <= pg.w * 0.7f; x += 2) {
            int cross = 0, left = 0, right = 0;
            for (auto& s : all) {
                if (s.x0 < x && s.x1 > x) ++cross;
                else if (s.x1 <= x) ++left;
                else ++right;
            }
            bool ok = cross <= (int)all.size() / 20 && left >= (int)all.size() * 3 / 10 && right >= (int)all.size() * 3 / 10;
            if (ok) {
                if (!run) runStart = x;
                ++run;
                if (run > bestLen) { bestLen = run; bestX = (runStart + x) / 2; }
            } else {
                run = 0;
            }
        }
        if (bestLen >= 3) gutter = bestX;
    }
    float minX = pg.w, maxX = 0;
    for (auto& s : all) { minX = std::min(minX, s.x0); maxX = std::max(maxX, s.x1); }
    std::vector<Row> rows;
    auto makeRow = [&](std::vector<Seg> segs, float cl, float cr) {
        Row r;
        r.page = page;
        r.segs = std::move(segs);
        std::sort(r.segs.begin(), r.segs.end(), [](const Seg& a, const Seg& b) { return a.x0 < b.x0; });
        r.y = r.segs[0].y;
        r.x0 = r.segs.front().x0;
        r.x1 = r.segs.back().x1;
        for (auto& s : r.segs) r.size = std::max(r.size, s.size);
        r.colL = cl;
        r.colR = cr;
        rows.push_back(std::move(r));
    };
    if (gutter < 0) {
        for (auto& l : lines) makeRow(l, minX, maxX);
    } else {
        // bands between lines that cross the gutter; inside a band the left column comes first
        std::vector<Seg> left, right;
        auto flush = [&] {
            for (auto* col : {&left, &right}) {
                std::stable_sort(col->begin(), col->end(), [](const Seg& a, const Seg& b) { return a.y < b.y; });
                size_t k = 0;
                while (k < col->size()) {
                    std::vector<Seg> same{(*col)[k]};
                    size_t j = k + 1;
                    while (j < col->size() && std::fabs((*col)[j].y - (*col)[k].y) < 0.3f * (*col)[k].size) same.push_back((*col)[j++]);
                    makeRow(std::move(same), col == &left ? minX : gutter, col == &left ? gutter : maxX);
                    k = j;
                }
                col->clear();
            }
        };
        for (auto& l : lines) {
            bool crosses = false;
            for (auto& s : l) if (s.x0 < gutter && s.x1 > gutter) crosses = true;
            if (crosses) { flush(); makeRow(l, minX, maxX); continue; }
            for (auto& s : l) (s.x1 <= gutter ? left : right).push_back(s);
        }
        flush();
    }
    return rows;
}

Text rowText(const Row& r) {
    Text t;
    for (auto& s : r.segs) { if (!t.empty()) t += u' '; t += s.text; }
    return t;
}

bool isPageNumber(const Text& t) {
    std::string s = utf8Of(t);
    int digits = 0, letters = 0;
    for (unsigned char c : s) { if (isdigit(c)) ++digits; else if (isalpha(c) || c >= 0x80) ++letters; }
    if (!digits) return false;
    return s.size() <= 24 && letters <= 10;
}

std::string normKey(const Text& t) {
    std::string s = utf8Of(t), out;
    for (unsigned char c : s) out += isdigit(c) ? '#' : (char)c;
    return out;
}

// ---------------------------------------------------------------- building blocks

struct Builder {
    doc::Document d;
    float body = 11;
    fmt::ImportResult res;
    int tables = 0, images = 0;
    uint32_t tableId = 0;

    CharFmt charFmt(const F& f, bool heading) const {
        CharFmt c;
        if (!heading) {
            if (f.bold) c.bold = 1;
            c.size = (int32_t)std::lround(f.size * 2) * 10;
        }
        if (f.italic) c.italic = 1;
        if (f.color && f.color != 0x000000 && f.color != 0x231F20) c.color = f.color;
        return c;
    }

    void setRuns(Block& b, const Text& text, const std::vector<F>& fmt, bool heading, const std::vector<std::string>& fonts) {
        b.text = text;
        b.runs.clear();
        for (size_t k = 0; k < text.size(); ++k) {
            CharFmt c = charFmt(fmt[k], heading);
            if (fmt[k].font && fmt[k].font < fonts.size()) c.font = fonts[fmt[k].font];
            if (c.font.empty() && fmt[k].mono) c.font = "Courier New";
            if (!b.runs.empty() && b.runs.back().fmt == c) ++b.runs.back().len;
            else b.runs.push_back({1, c});
        }
        doc::normalizeRuns(b);
    }

    void addImage(const PageImage& im, float contentW, float colL, float colR) {
        if (im.data.empty()) return;
        doc::Media m;
        m.mime = im.mime;
        m.data = im.data;
        img::Info info;
        if (img::probe(m.data, info)) { m.pxW = info.w; m.pxH = info.h; }
        else { m.pxW = im.pxW; m.pxH = im.pxH; }
        if (m.mime == "image/jpeg") m.data = img::stripJpeg(m.data);
        uint64_t mid = d.addMedia(std::move(m));
        float w = im.w, h = im.h;
        if (w > contentW) { h *= contentW / w; w = contentW; }
        Block b = d.makeParagraph();
        CharFmt f;
        f.img = mid;
        f.imgW = (int32_t)std::lround(w * 20);
        f.imgH = (int32_t)std::lround(h * 20);
        doc::insertText(b, 0, Text(1, doc::kObject), f);
        float cx = im.x + im.w / 2, ccx = (colL + colR) / 2;
        if (std::fabs(cx - ccx) < 0.1f * (colR - colL) && im.w < 0.8f * (colR - colL)) b.pf.align = doc::Align::Center;
        else if (im.x > ccx) b.pf.align = doc::Align::Right;
        d.blocks.push_back(std::move(b));
        ++images;
    }
};

struct ListInfo { doc::ListKind kind = doc::ListKind::None; int start = 1; size_t markerLen = 0; };

ListInfo listMarker(const Text& t) {
    ListInfo li;
    if (t.size() < 2) return li;
    char16_t c = t[0];
    static const char16_t bullets[] = u"•●▪■◦○‣⁃–—-*·➢✓❖❑";
    for (const char16_t* b = bullets; *b; ++b)
        if (c == *b && t[1] == u' ') { li.kind = doc::ListKind::Bullet; li.markerLen = 2; return li; }
    size_t k = 0;
    int n = 0;
    while (k < t.size() && k < 3 && t[k] >= u'0' && t[k] <= u'9') { n = n * 10 + (t[k] - u'0'); ++k; }
    if (k > 0 && k + 1 < t.size() && (t[k] == u'.' || t[k] == u')') && t[k + 1] == u' ' && !(k + 2 < t.size() && t[k + 2] >= u'0' && t[k + 2] <= u'9')) {
        li.kind = doc::ListKind::Decimal;
        li.start = n;
        li.markerLen = k + 2;
        return li;
    }
    if (((c >= u'a' && c <= u'z') || (c >= 0x430 && c <= 0x44F)) && t.size() > 3 && t[1] == u')' && t[2] == u' ') {
        li.kind = doc::ListKind::LowerLetter;
        li.markerLen = 3;
    }
    return li;
}

bool endsSentence(const Text& t) {
    if (t.empty()) return true;
    char16_t c = t.back();
    return c == u'.' || c == u'!' || c == u'?' || c == u':' || c == u';' || c == 0x2026;
}

bool startsLower(const Text& t) {
    if (t.empty()) return false;
    char16_t c = t[0];
    return (c >= u'a' && c <= u'z') || (c >= 0x430 && c <= 0x44F) || c == 0x451 || (c >= 0xDF && c <= 0xFF);
}

}  // namespace

fmt::ImportResult buildDocument(const std::vector<PageText>& pages) {
    Builder B;
    B.res.ok = true;
    doc::Document& d = B.d;
    d.profile = doc::ProfileMode::AsFile;
    if (pages.empty()) { d.ensureNotEmpty(); B.res.doc = std::move(d); return B.res; }

    // the body size: the size most of the text has
    std::map<int, size_t> sizes;
    for (auto& pg : pages) for (auto& c : pg.chars) sizes[(int)std::lround(c.size * 2)] += c.text.size();
    size_t best = 0;
    for (auto& [s, n] : sizes) if (n > best) { best = n; B.body = s / 2.0f; }
    if (B.body < 4) B.body = 11;

    // rows of every page
    std::vector<Row> rows;
    for (size_t p = 0; p < pages.size(); ++p) {
        auto pr = pageRows(pages[p], (int)p);
        rows.insert(rows.end(), pr.begin(), pr.end());
    }

    // running headers and footers: the same text near the top or bottom of most pages, and bare page numbers
    if (pages.size() >= 2) {
        std::map<std::string, std::set<int>> seen;
        auto inMargin = [&](const Row& r) { float h = pages[(size_t)r.page].h; return r.y < h * 0.08f || r.y > h * 0.92f; };
        for (auto& r : rows) if (inMargin(r)) seen[normKey(rowText(r))].insert(r.page);
        std::vector<Row> kept;
        for (auto& r : rows) {
            if (inMargin(r)) {
                Text t = rowText(r);
                if (isPageNumber(t)) continue;
                if (seen[normKey(t)].size() * 2 >= pages.size()) continue;
            }
            kept.push_back(std::move(r));
        }
        rows = std::move(kept);
    }

    // pictures as rows, in place by their top edge
    for (size_t p = 0; p < pages.size(); ++p) {
        const PageText& pg = pages[p];
        bool scanned = pg.fromOcr || pg.chars.empty();
        for (auto& im : pg.images) {
            if (im.data.empty() || im.w < 16 || im.h < 16) continue;
            bool pageSized = im.w * im.h > pg.w * pg.h * 0.6f;
            if (pageSized && !(scanned && !pg.fromOcr)) continue;   // a scan read by OCR, or a background
            Row r;
            r.page = (int)p;
            r.image = true;
            r.im = &im;
            r.y = im.y;
            r.x0 = im.x;
            r.x1 = im.x + im.w;
            r.colL = 0;
            r.colR = pg.w;
            auto at = std::find_if(rows.begin(), rows.end(), [&](const Row& o) { return o.page > (int)p || (o.page == (int)p && o.y - o.size > im.y); });
            rows.insert(at, std::move(r));
        }
    }

    // page and margins from the first page
    const PageText& first = pages[0];
    auto sectionOf = [&](const PageText& pg) {
        doc::SectionProps sp;
        int32_t w = (int32_t)std::lround(pg.w * 20), h = (int32_t)std::lround(pg.h * 20);
        sp.landscape = w > h;
        sp.pageW = std::min(w, h);
        sp.pageH = std::max(w, h);
        return sp;
    };
    {
        doc::SectionProps sp = sectionOf(first);
        std::vector<float> lefts, rights, tops, bottoms;
        for (auto& r : rows) {
            if (r.image) continue;
            const PageText& pg = pages[(size_t)r.page];
            if (std::fabs(pg.w - first.w) > 2) continue;
            lefts.push_back(r.x0);
            rights.push_back(pg.w - r.x1);
            tops.push_back(r.y - r.size);
            bottoms.push_back(pg.h - r.y);
        }
        auto pct = [](std::vector<float> v, float q) {
            if (v.empty()) return 56.7f;
            std::sort(v.begin(), v.end());
            return v[(size_t)std::min(v.size() - 1, (size_t)(v.size() * q))];
        };
        auto clampM = [](float pt) { return (int32_t)std::lround(std::clamp(pt, 28.35f, 113.4f) * 20); };   // 10..40 mm
        sp.marginL = clampM(pct(lefts, 0.05f) - 2);
        sp.marginR = clampM(pct(rights, 0.05f) - 2);
        sp.marginT = clampM(pct(tops, 0.05f) - 4);
        sp.marginB = clampM(pct(bottoms, 0.05f) - 4);
        d.firstSection = sp;
    }
    float contentW = (d.firstSection.width() - d.firstSection.marginL - d.firstSection.marginR) / 20.0f;

    // line height of body text: the usual distance between baselines
    std::vector<float> gaps;
    for (size_t k = 1; k < rows.size(); ++k)
        if (!rows[k].image && !rows[k - 1].image && rows[k].page == rows[k - 1].page && std::fabs(rows[k].size - B.body) < 0.6f) {
            float g = rows[k].y - rows[k - 1].y;
            if (g > 0 && g < B.body * 3) gaps.push_back(g);
        }
    float lineH = gaps.empty() ? B.body * 1.2f : median(gaps);

    // ---- walk the rows: tables, paragraphs, pictures
    int curPage = 0;
    float lastBottom = 0;
    bool firstBlock = true;
    size_t k = 0;
    uint32_t listId = 0;
    doc::ListKind lastListKind = doc::ListKind::None;
    bool lastWasList = false;
    while (k < rows.size()) {
        const Row& r = rows[k];
        const PageText& pg = pages[(size_t)r.page];
        // a new page: keep deliberate page breaks (the previous page ended early) and orientation changes
        if (r.page != curPage) {
            const PageText& prev = pages[(size_t)curPage];
            bool orient = (pg.w > pg.h) != (prev.w > prev.h);
            if (orient) {
                Block sb;
                sb.id = d.newId();
                sb.kind = doc::BlockKind::SectionBreak;
                sb.sect = sectionOf(pg);
                sb.sect.marginL = d.firstSection.marginL;
                sb.sect.marginR = d.firstSection.marginR;
                sb.sect.marginT = d.firstSection.marginT;
                sb.sect.marginB = d.firstSection.marginB;
                d.blocks.push_back(std::move(sb));
            } else if (!firstBlock && lastBottom < prev.h * 0.6f) {
                Block pb;
                pb.id = d.newId();
                pb.kind = doc::BlockKind::PageBreak;
                d.blocks.push_back(std::move(pb));
            }
            curPage = r.page;
        }
        if (r.image) {
            B.addImage(*r.im, contentW, r.colL, r.colR);
            lastBottom = r.im->y + r.im->h;
            firstBlock = false;
            lastWasList = false;
            ++k;
            continue;
        }

        // ---- table: two or more rows of two or more aligned segments
        if (r.segs.size() >= 2) {
            size_t e = k;
            int multi = 0;
            while (e < rows.size() && !rows[e].image && rows[e].page == r.page) {
                const Row& x = rows[e];
                if (e > k) {
                    float gap = x.y - rows[e - 1].y;
                    if (gap > std::max(x.size, rows[e - 1].size) * 3.2f) break;
                    if (x.segs.size() < 2 && !(gap < x.size * 1.6f && x.x0 > r.x0 + x.size * 2)) break;
                }
                if (x.segs.size() >= 2) ++multi;
                ++e;
            }
            // column ranges: the union of segment extents
            std::vector<std::pair<float, float>> cols;
            if (multi >= 2) {
                std::vector<std::pair<float, float>> iv;
                for (size_t j = k; j < e; ++j) if (rows[j].segs.size() >= 2) for (auto& s : rows[j].segs) iv.push_back({s.x0, s.x1});
                std::sort(iv.begin(), iv.end());
                for (auto& [a, b] : iv) {
                    if (!cols.empty() && a <= cols.back().second + 3) cols.back().second = std::max(cols.back().second, b);
                    else cols.push_back({a, b});
                }
            }
            if (multi >= 2 && cols.size() >= 2 && cols.size() <= 24) {
                ++B.tables;
                uint32_t tid = ++B.tableId;
                int ncol = (int)cols.size();
                auto colOf = [&](const Seg& s) {
                    float c = (s.x0 + s.x1) / 2;
                    for (int j = 0; j < ncol; ++j) if (c >= cols[(size_t)j].first - 3 && c <= cols[(size_t)j].second + 3) return j;
                    int bestJ = 0;
                    float bd = 1e9f;
                    for (int j = 0; j < ncol; ++j) {
                        float dd = std::fabs(c - (cols[(size_t)j].first + cols[(size_t)j].second) / 2);
                        if (dd < bd) { bd = dd; bestJ = j; }
                    }
                    return bestJ;
                };
                // cells: text and formatting per (row, col)
                std::vector<std::vector<Seg>> grid;
                for (size_t j = k; j < e; ++j) {
                    const Row& x = rows[j];
                    bool cont = x.segs.size() < 2 && !grid.empty();
                    if (!cont) grid.push_back(std::vector<Seg>((size_t)ncol));
                    for (auto& s : x.segs) {
                        Seg& cell = grid.back()[(size_t)colOf(s)];
                        if (!cell.text.empty()) appendFmt(cell, u" ", s.fmt.empty() ? F{} : s.fmt[0]);
                        for (size_t q = 0; q < s.text.size(); ++q) { cell.text += s.text[q]; cell.fmt.push_back(s.fmt[q]); }
                    }
                }
                float tw = cols.back().second - cols.front().first;
                std::vector<int32_t> widths;
                for (int j = 0; j < ncol; ++j) {
                    float a = j == 0 ? cols[0].first : (cols[(size_t)j - 1].second + cols[(size_t)j].first) / 2;
                    float b = j == ncol - 1 ? cols[(size_t)j].second : (cols[(size_t)j].second + cols[(size_t)j + 1].first) / 2;
                    widths.push_back((int32_t)std::lround(std::max(20.0f, (b - a) / std::max(tw, 1.0f) * contentW) * 20));
                }
                for (size_t ri = 0; ri < grid.size(); ++ri) {
                    for (int ci = 0; ci < ncol; ++ci) {
                        Block b = d.makeParagraph();
                        Seg& cell = grid[ri][(size_t)ci];
                        B.setRuns(b, cell.text, cell.fmt, false, pg.fonts);
                        b.cell.table = tid;
                        b.cell.row = (uint16_t)ri;
                        b.cell.col = (uint16_t)ci;
                        b.cell.width = widths[(size_t)ci];
                        b.pf.spaceAfter = 0;
                        b.pf.spaceBefore = 0;
                        d.blocks.push_back(std::move(b));
                    }
                }
                lastBottom = rows[e - 1].y;
                firstBlock = false;
                lastWasList = false;
                k = e;
                continue;
            }
        }

        // ---- paragraph: lines that continue each other
        Seg para;
        auto addRow = [&](const Row& x, bool joinHyphen) {
            for (size_t s = 0; s < x.segs.size(); ++s) {
                const Seg& sg = x.segs[s];
                if (!para.text.empty()) {
                    if (s > 0) appendFmt(para, u"\t", sg.fmt.empty() ? F{} : sg.fmt[0]);
                    else if (joinHyphen) { para.text.pop_back(); para.fmt.pop_back(); }
                    else appendFmt(para, u" ", sg.fmt.empty() ? F{} : sg.fmt[0]);
                }
                for (size_t q = 0; q < sg.text.size(); ++q) { para.text += sg.text[q]; para.fmt.push_back(sg.fmt[q]); }
            }
        };
        Text t0 = rowText(r);
        ListInfo li = listMarker(t0);
        float firstX = r.x0, contX = -1, textX = r.x0;
        if (li.kind != doc::ListKind::None && !r.segs[0].text.empty()) {
            // the text after the marker starts where continuation lines start
            float per = (r.segs[0].x1 - r.segs[0].x0) / std::max<size_t>(1, r.segs[0].text.size());
            textX = r.x0 + per * li.markerLen;
        }
        float lineBottom = r.y;
        float top = r.y - r.size;
        float x1max = r.x1;
        bool centered = std::fabs((r.x0 + r.x1) / 2 - (r.colL + r.colR) / 2) < 1.5f * r.size && (r.x1 - r.x0) < 0.85f * (r.colR - r.colL);
        bool allCentered = centered;
        bool rightAl = r.x0 > r.colL + (r.colR - r.colL) * 0.35f && std::fabs(r.x1 - r.colR) < r.size;
        int lines = 1;
        bool flushNumber = false;   // "1.1. Text" whose next lines start under the number: a clause of a contract, not a list item
        std::vector<float> lineEnds{r.x1};
        addRow(r, false);
        size_t j = k + 1;
        while (j < rows.size()) {
            const Row& a = rows[j - 1];
            const Row& b = rows[j];
            if (b.image || b.segs.size() >= 2 || a.segs.size() >= 2) break;
            bool samePage = b.page == a.page;
            Text bt = rowText(b), at = rowText(a);
            if (!samePage) {
                // a sentence that runs over to the next page
                if (b.page != a.page + 1 || endsSentence(at) || !startsLower(bt)) break;
            } else {
                float gap = b.y - a.y;
                float expect = std::max(lineH, a.size * 1.1f);
                if (gap <= 0 || gap > expect * 1.45f) break;
            }
            if (std::fabs(b.size - a.size) > 0.6f) break;
            if (listMarker(bt).kind != doc::ListKind::None) break;
            bool aBold = !a.segs[0].fmt.empty() && a.segs[0].fmt[0].bold, bBold = !b.segs[0].fmt.empty() && b.segs[0].fmt[0].bold;
            if (aBold != bBold && a.size > B.body * 1.05f) break;
            bool bCentered = std::fabs((b.x0 + b.x1) / 2 - (b.colL + b.colR) / 2) < 1.5f * b.size && (b.x1 - b.x0) < 0.85f * (b.colR - b.colL);
            if (samePage) {
                if (allCentered && bCentered) {
                    if (a.size < B.body * 1.12f) break;   // centred body lines (addresses, signatures) stay lines
                } else {
                    float ref = contX >= 0 ? contX : (li.kind != doc::ListKind::None ? textX : firstX);
                    if (contX < 0) {
                        if (li.kind == doc::ListKind::None) { if (b.x0 > ref + 0.8f * b.size || b.x0 < ref - 4.5f * b.size) break; }
                        else if (std::fabs(b.x0 - ref) > 1.0f * b.size) {
                            if (li.kind == doc::ListKind::Bullet || b.x0 > firstX + 0.5f * b.size || b.x0 < firstX - 4.5f * b.size) break;
                            flushNumber = true;
                        }
                    } else if (std::fabs(b.x0 - contX) > 0.8f * b.size) {
                        break;
                    }
                    // the line above ended early: the first word of this line would have fitted there
                    size_t sp = bt.find(u' ');
                    float per = (b.x1 - b.x0) / std::max<size_t>(1, bt.size());
                    float word = per * (float)(sp == Text::npos ? bt.size() : sp);
                    if (a.x1 + per + word < a.colR - 0.5f * a.size && !allCentered) break;
                }
            }
            bool hyph = !at.empty() && (at.back() == u'-' || at.back() == 0xAD) && at.size() > 1 && startsLower(bt) &&
                        !isSpace(at[at.size() - 2]);
            if (contX < 0) contX = b.x0;
            if (!samePage) curPage = b.page;
            allCentered = allCentered && bCentered;
            addRow(b, hyph);
            lineBottom = b.y;
            x1max = std::max(x1max, b.x1);
            lineEnds.push_back(b.x1);
            ++lines;
            ++j;
        }

        // style from size and weight
        std::map<int, size_t> ps;
        size_t boldN = 0;
        for (auto& f : para.fmt) { ps[(int)std::lround(f.size * 2)]++; if (f.bold) ++boldN; }
        float dom = B.body;
        size_t bn = 0;
        for (auto& [s, n] : ps) if (n > bn) { bn = n; dom = s / 2.0f; }
        bool allBold = !para.fmt.empty() && boldN * 10 >= para.fmt.size() * 9;
        float ratio = dom / B.body;
        doc::StyleId style = doc::StyleId::Normal;
        size_t monoN = 0;
        for (auto& f : para.fmt) if (f.mono) ++monoN;
        bool mono = monoN * 2 > para.fmt.size();
        if (para.text.size() < 200 && li.kind != doc::ListKind::Bullet) {
            if (ratio >= 1.6f) style = doc::StyleId::H1;
            else if (ratio >= 1.3f) style = doc::StyleId::H2;
            else if (ratio >= 1.12f || (allBold && !mono && lines == 1 && para.text.size() < 90 && !endsSentence(para.text))) style = doc::StyleId::H3;
        }
        if (style != doc::StyleId::Normal || flushNumber) li = ListInfo{};   // "1. Introduction": a numbered heading keeps its number as text
        bool heading = style != doc::StyleId::Normal;
        Block b = d.makeParagraph({}, style);
        Text text = para.text;
        std::vector<F> fm = para.fmt;
        if (li.kind != doc::ListKind::None) {
            text = text.substr(li.markerLen);
            fm.erase(fm.begin(), fm.begin() + (long)li.markerLen);
            if (!lastWasList || lastListKind != li.kind || (li.kind == doc::ListKind::Decimal && li.start == 1)) ++listId;
            b.list.kind = li.kind;
            b.list.id = listId;
            b.list.start = li.start;
            b.list.level = (uint8_t)std::clamp((int)((firstX - r.colL) / 22.0f), 0, 3);
            lastListKind = li.kind;
        }
        B.setRuns(b, text, fm, heading, pg.fonts);
        if (heading) {
            // a heading keeps its own size when it differs a lot from the style
            for (auto& run : b.runs) run.fmt.size = (int32_t)std::lround(dom * 2) * 10;
            doc::normalizeRuns(b);
        }
        // alignment and indents
        float colW = r.colR - r.colL;
        if (allCentered && colW > 0) b.pf.align = doc::Align::Center;
        else if (rightAl && lines == 1) b.pf.align = doc::Align::Right;
        else if (lines >= 3) {
            int full = 0;
            for (size_t q = 0; q + 1 < lineEnds.size(); ++q) if (lineEnds[q] > r.colR - 1.2f * r.size) ++full;
            if (full == (int)lineEnds.size() - 1) b.pf.align = doc::Align::Justify;
        }
        if (li.kind == doc::ListKind::None && b.pf.align != doc::Align::Center && b.pf.align != doc::Align::Right) {
            float baseX = contX >= 0 ? contX : firstX;
            float indL = baseX - r.colL;
            if (indL > r.size) b.pf.indentL = (int32_t)std::lround(indL * 20);
            if (contX >= 0 && firstX - contX > 0.5f * r.size) b.pf.firstLine = (int32_t)std::lround((firstX - contX) * 20);
        }
        // spacing: the extra gap above this paragraph
        if (!firstBlock && r.page == curPage) {
            float gapAbove = top - lastBottom;
            float extra = gapAbove - (lineH - r.size);
            if (extra > 2) b.pf.spaceBefore = (int32_t)std::lround(std::min(extra, 36.0f) * 20);
            else b.pf.spaceBefore = 0;
        }
        b.pf.spaceAfter = 0;
        if (std::fabs(lineH / std::max(B.body, 1.0f) - 1.15f) > 0.12f && !heading)
            b.pf.lineSpacing = (int32_t)std::clamp((int)std::lround(lineH / B.body / 1.15f * 100 / 5) * 5, 80, 250);
        lastWasList = li.kind != doc::ListKind::None;
        d.blocks.push_back(std::move(b));
        lastBottom = lineBottom;
        firstBlock = false;
        k = j;
    }
    d.ensureNotEmpty();
    B.res.doc = std::move(d);
    if (B.tables) B.res.report.add("pdf_tables", B.tables);
    if (B.images) B.res.report.add("pdf_images", B.images);
    return B.res;
}

fmt::ImportResult importPdfText(const Bytes& data) {
    fmt::ImportResult r;
    Document d;
    std::string err;
    if (!d.load(data, err)) { r.error = err; return r; }
    std::vector<PageText> pages;
    int n = std::min<int>((int)d.pages().size(), 3000);
    for (int k = 0; k < n; ++k) pages.push_back(extractPage(d, k));
    r = buildDocument(pages);
    for (auto& [k, v] : d.info()) r.sourceProps[k] = v;
    return r;
}

}  // namespace sc::pdf
