#include "editor/pdf.h"
#include "editor/images.h"
#include "formats/image.h"

#include <windows.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "editor/docview.h"
#include "editor/fonts.h"
#include "miniz.h"

namespace sc::editor {

using Microsoft::WRL::ComPtr;

namespace {

// ---------------------------------------------------------------- small helpers

std::string num(double v) {
    char b[32];
    if (std::fabs(v) < 0.0005) return "0";
    snprintf(b, sizeof(b), "%.3f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string deflate(const std::string& in) {
    mz_ulong n = mz_compressBound((mz_ulong)in.size());
    std::string out(n, '\0');
    if (mz_compress2((unsigned char*)out.data(), &n, (const unsigned char*)in.data(), (mz_ulong)in.size(), 6) != MZ_OK) return {};
    out.resize(n);
    return out;
}

std::string hex4(unsigned v) {
    char b[8];
    snprintf(b, sizeof(b), "%04X", v & 0xFFFF);
    return b;
}

std::string utf16Hex(const Text& t) {
    std::string s = "<FEFF";
    for (char16_t c : t) s += hex4(c);
    return s + ">";
}

uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
void put16(std::string& s, uint16_t v) { s += (char)(v >> 8); s += (char)(v & 0xFF); }
void put32(std::string& s, uint32_t v) { put16(s, (uint16_t)(v >> 16)); put16(s, (uint16_t)(v & 0xFFFF)); }

// ---------------------------------------------------------------- TrueType subsetting
// Unused glyphs are emptied (glyph ids stay the same, so CIDToGIDMap stays Identity); layout tables are dropped.

struct SfntTable { uint32_t tag, offset, length; };

bool readTables(const std::string& f, std::vector<SfntTable>& out) {
    if (f.size() < 12) return false;
    const uint8_t* p = (const uint8_t*)f.data();
    uint16_t n = be16(p + 4);
    if (12 + 16 * (size_t)n > f.size()) return false;
    for (uint16_t i = 0; i < n; ++i) {
        const uint8_t* r = p + 12 + 16 * i;
        SfntTable t{be32(r), be32(r + 8), be32(r + 12)};
        if ((uint64_t)t.offset + t.length > f.size()) return false;
        out.push_back(t);
    }
    return true;
}

uint32_t tagOf(const char* s) { return ((uint32_t)s[0] << 24) | ((uint32_t)s[1] << 16) | ((uint32_t)s[2] << 8) | (uint32_t)s[3]; }

uint32_t checksum(const std::string& d) {
    uint32_t sum = 0;
    for (size_t i = 0; i < d.size(); i += 4) {
        uint32_t v = 0;
        for (size_t k = 0; k < 4; ++k) v = (v << 8) | (i + k < d.size() ? (uint8_t)d[i + k] : 0);
        sum += v;
    }
    return sum;
}

std::string postScriptName(const std::string& f, const std::vector<SfntTable>& tables) {
    for (auto& t : tables) {
        if (t.tag != tagOf("name") || t.length < 6) continue;
        const uint8_t* p = (const uint8_t*)f.data() + t.offset;
        uint16_t count = be16(p + 2), strOff = be16(p + 4);
        std::string best;
        for (uint16_t i = 0; i < count && 6 + 12 * (size_t)i + 12 <= t.length; ++i) {
            const uint8_t* r = p + 6 + 12 * i;
            uint16_t plat = be16(r), nameId = be16(r + 6), len = be16(r + 8), off = be16(r + 10);
            if (nameId != 6 || (size_t)strOff + off + len > t.length) continue;
            const uint8_t* s = p + strOff + off;
            std::string v;
            if (plat == 3 || plat == 0) for (uint16_t k = 0; k + 1 < len; k += 2) { if (s[k] == 0) v += (char)s[k + 1]; }
            else v.assign((const char*)s, len);
            if (!v.empty()) { best = v; if (plat == 3) break; }
        }
        std::string clean;
        for (char c : best) if (isalnum((unsigned char)c) || c == '-') clean += c;
        return clean;
    }
    return {};
}

// Returns an empty string when the font cannot be subset (not plain TrueType).
std::string subsetTrueType(const std::string& f, std::set<uint16_t> keep) {
    std::vector<SfntTable> tables;
    if (!readTables(f, tables)) return {};
    uint32_t ver = be32((const uint8_t*)f.data());
    if (ver != 0x00010000 && ver != tagOf("true")) return {};
    auto find = [&](const char* tag) -> const SfntTable* {
        for (auto& t : tables) if (t.tag == tagOf(tag)) return &t;
        return nullptr;
    };
    const SfntTable *head = find("head"), *maxp = find("maxp"), *loca = find("loca"), *glyf = find("glyf");
    if (!head || !maxp || !loca || !glyf || head->length < 54 || maxp->length < 6) return {};
    const uint8_t* P = (const uint8_t*)f.data();
    int longLoca = be16(P + head->offset + 50);
    uint16_t numGlyphs = be16(P + maxp->offset + 4);
    auto glyphRange = [&](uint16_t g, uint32_t& a, uint32_t& e) {
        if (g >= numGlyphs) { a = e = 0; return; }
        if (longLoca) { a = be32(P + loca->offset + 4 * g); e = be32(P + loca->offset + 4 * (g + 1)); }
        else { a = 2u * be16(P + loca->offset + 2 * g); e = 2u * be16(P + loca->offset + 2 * (g + 1)); }
        if (e < a || e > glyf->length) a = e = 0;
    };
    keep.insert(0);
    // composite glyphs pull in their components
    std::vector<uint16_t> work(keep.begin(), keep.end());
    while (!work.empty()) {
        uint16_t g = work.back();
        work.pop_back();
        uint32_t a, e;
        glyphRange(g, a, e);
        if (e - a < 10) continue;
        const uint8_t* gp = P + glyf->offset + a;
        if ((int16_t)be16(gp) >= 0) continue;
        size_t q = 10;
        for (int guard = 0; guard < 64 && q + 4 <= e - a; ++guard) {
            uint16_t flags = be16(gp + q), comp = be16(gp + q + 2);
            q += 4;
            if (keep.insert(comp).second) work.push_back(comp);
            q += (flags & 1) ? 4 : 2;
            if (flags & 8) q += 2;
            else if (flags & 0x40) q += 4;
            else if (flags & 0x80) q += 8;
            if (!(flags & 0x20)) break;
        }
    }
    std::string newGlyf, newLoca;
    for (uint32_t g = 0; g < numGlyphs; ++g) {
        put32(newLoca, (uint32_t)newGlyf.size());
        if (!keep.count((uint16_t)g)) continue;
        uint32_t a, e;
        glyphRange((uint16_t)g, a, e);
        newGlyf.append(f, glyf->offset + a, e - a);
        while (newGlyf.size() % 4) newGlyf += '\0';
    }
    put32(newLoca, (uint32_t)newGlyf.size());
    static const char* dropTags[] = {"DSIG", "GSUB", "GPOS", "GDEF", "BASE", "JSTF", "kern", "hdmx", "VDMX", "LTSH", "PCLT", "vhea", "vmtx", "morx",
                                     "feat", "EBDT", "EBLC", "EBSC", "CBDT", "CBLC", "COLR", "CPAL", "SVG ", "MATH", "STAT", "HVAR", "MVAR", "gvar", "fvar", "avar", "meta"};
    struct Out { uint32_t tag; std::string data; };
    std::vector<Out> outs;
    for (auto& t : tables) {
        bool drop = false;
        for (auto* d : dropTags) if (t.tag == tagOf(d)) drop = true;
        if (drop) continue;
        Out o{t.tag, {}};
        if (t.tag == tagOf("glyf")) o.data = newGlyf;
        else if (t.tag == tagOf("loca")) o.data = newLoca;
        else o.data = f.substr(t.offset, t.length);
        if (t.tag == tagOf("head")) {
            o.data[50] = 0;
            o.data[51] = 1;                                   // long loca
            for (int k = 8; k < 12; ++k) o.data[(size_t)k] = 0;   // checkSumAdjustment, set below
        }
        if (t.tag == tagOf("post") && o.data.size() >= 32) {
            o.data.resize(32);                                // version 3: no glyph names
            o.data[0] = 0; o.data[1] = 3; o.data[2] = 0; o.data[3] = 0;
        }
        outs.push_back(std::move(o));
    }
    std::sort(outs.begin(), outs.end(), [](const Out& a, const Out& b) { return a.tag < b.tag; });
    uint16_t n = (uint16_t)outs.size();
    uint16_t es = 0;
    while ((1u << (es + 1)) <= n) ++es;
    uint16_t sr = (uint16_t)((1u << es) * 16);
    std::string font;
    put32(font, 0x00010000);
    put16(font, n);
    put16(font, sr);
    put16(font, es);
    put16(font, (uint16_t)(n * 16 - sr));
    uint32_t off = 12 + 16u * n;
    size_t headPos = 0;
    for (auto& o : outs) {
        put32(font, o.tag);
        put32(font, checksum(o.data));
        put32(font, off);
        put32(font, (uint32_t)o.data.size());
        if (o.tag == tagOf("head")) headPos = off;
        off += (uint32_t)((o.data.size() + 3) & ~3u);
    }
    for (auto& o : outs) {
        font += o.data;
        while (font.size() % 4) font += '\0';
    }
    if (headPos) {
        uint32_t adj = 0xB1B0AFBA - checksum(font);
        font[headPos + 8] = (char)(adj >> 24);
        font[headPos + 9] = (char)(adj >> 16);
        font[headPos + 10] = (char)(adj >> 8);
        font[headPos + 11] = (char)adj;
    }
    return font;
}

// ---------------------------------------------------------------- fonts used in the document

struct FontRec {
    ComPtr<IDWriteFontFace> face;
    std::string res;                          // "F1"
    std::set<uint16_t> glyphs;
    std::map<uint16_t, std::u16string> uni;
    bool outline = false;                     // drawn as paths (collections, CFF)
    UINT16 upem = 1000;
};

bool fontFileBytes(IDWriteFontFace* face, std::string& out, bool& collection, bool& cff) {
    collection = face->GetType() == DWRITE_FONT_FACE_TYPE_TRUETYPE_COLLECTION;
    cff = face->GetType() == DWRITE_FONT_FACE_TYPE_CFF;
    UINT32 n = 0;
    if (FAILED(face->GetFiles(&n, nullptr)) || n != 1) return false;
    ComPtr<IDWriteFontFile> file;
    if (FAILED(face->GetFiles(&n, file.GetAddressOf()))) return false;
    const void* key = nullptr;
    UINT32 keySize = 0;
    ComPtr<IDWriteFontFileLoader> loader;
    ComPtr<IDWriteFontFileStream> stream;
    if (FAILED(file->GetReferenceKey(&key, &keySize)) || FAILED(file->GetLoader(&loader)) ||
        FAILED(loader->CreateStreamFromKey(key, keySize, &stream)))
        return false;
    UINT64 size = 0;
    if (FAILED(stream->GetFileSize(&size)) || size == 0 || size > 64ull * 1024 * 1024) return false;
    const void* frag = nullptr;
    void* ctx = nullptr;
    if (FAILED(stream->ReadFileFragment(&frag, 0, size, &ctx))) return false;
    out.assign((const char*)frag, (size_t)size);
    stream->ReleaseFileFragment(ctx);
    return true;
}

// ---------------------------------------------------------------- geometry to PDF path

class PathSink final : public ID2D1SimplifiedGeometrySink {
public:
    std::string ops;
    float pageH = 0;
    D2D1_FILL_MODE mode = D2D1_FILL_MODE_ALTERNATE;
    std::string pt(D2D1_POINT_2F p) const { return num(p.x * 0.75) + " " + num((pageH - p.y) * 0.75); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** o) override {
        if (riid == __uuidof(ID2D1SimplifiedGeometrySink) || riid == __uuidof(IUnknown)) { *o = this; return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE m) override { mode = m; }
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT) override {}
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN) override { ops += pt(p) + " m\n"; }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* p, UINT32 n) override { for (UINT32 i = 0; i < n; ++i) ops += pt(p[i]) + " l\n"; }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* b, UINT32 n) override {
        for (UINT32 i = 0; i < n; ++i) ops += pt(b[i].point1) + " " + pt(b[i].point2) + " " + pt(b[i].point3) + " c\n";
    }
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END e) override { if (e == D2D1_FIGURE_END_CLOSED) ops += "h\n"; }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }
};

// ---------------------------------------------------------------- command list -> PDF content stream

class PdfSink final : public ID2D1CommandSink {
public:
    std::string out;                                  // content stream of the page
    float pageH = 0;                                  // DIP
    ID2D1Factory* factory = nullptr;
    std::vector<FontRec>* fonts = nullptr;
    std::map<int, std::string>* alphas = nullptr;     // alpha*1000 -> "GS1"
    const DocView* view = nullptr;                    // which picture a bitmap shows
    std::map<uint64_t, std::string>* images = nullptr;   // media id -> "Im1"
    D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Identity();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** o) override {
        if (riid == __uuidof(ID2D1CommandSink) || riid == __uuidof(IUnknown)) { *o = this; return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE BeginDraw() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EndDraw() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetAntialiasMode(D2D1_ANTIALIAS_MODE) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTags(D2D1_TAG, D2D1_TAG) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTextRenderingParams(IDWriteRenderingParams*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTransform(const D2D1_MATRIX_3X2_F* t) override { m = *t; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetUnitMode(D2D1_UNIT_MODE) override { return S_OK; }

    D2D1_POINT_2F tx(D2D1_POINT_2F p) const { return {p.x * m._11 + p.y * m._21 + m._31, p.x * m._12 + p.y * m._22 + m._32}; }
    std::string pt(D2D1_POINT_2F p) const { p = tx(p); return num(p.x * 0.75) + " " + num((pageH - p.y) * 0.75); }
    float scale() const { return std::sqrt(std::fabs(m._11 * m._22 - m._12 * m._21)); }

    // colour state; returns false for brushes we cannot express (gradients, bitmaps)
    bool color(ID2D1Brush* b, bool stroke) {
        if (!b) return false;
        ComPtr<ID2D1SolidColorBrush> sb;
        if (FAILED(b->QueryInterface(IID_PPV_ARGS(&sb)))) return false;
        D2D1_COLOR_F c = sb->GetColor();
        float a = c.a * b->GetOpacity();
        if (a <= 0.004f) return false;
        int ak = (int)std::lround(a * 1000);
        if (ak < 1000) {
            auto it = alphas->find(ak);
            if (it == alphas->end()) it = alphas->emplace(ak, "GS" + std::to_string(alphas->size() + 1)).first;
            out += "/" + it->second + " gs\n";
        }
        out += num(c.r) + " " + num(c.g) + " " + num(c.b) + (stroke ? " RG\n" : " rg\n");
        return true;
    }
    void path(const D2D1_POINT_2F* p, int n) {
        out += pt(p[0]) + " m\n";
        for (int i = 1; i < n; ++i) out += pt(p[i]) + " l\n";
        out += "h\n";
    }

    HRESULT STDMETHODCALLTYPE Clear(const D2D1_COLOR_F* c) override {
        if (!c) return S_OK;
        out += "q " + num(c->r) + " " + num(c->g) + " " + num(c->b) + " rg 0 0 10000 10000 re f Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE FillRectangle(const D2D1_RECT_F* r, ID2D1Brush* b) override {
        out += "q\n";
        if (color(b, false)) {
            D2D1_POINT_2F p[4] = {{r->left, r->top}, {r->right, r->top}, {r->right, r->bottom}, {r->left, r->bottom}};
            path(p, 4);
            out += "f\n";
        }
        out += "Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawRectangle(const D2D1_RECT_F* r, ID2D1Brush* b, FLOAT w, ID2D1StrokeStyle*) override {
        out += "q\n";
        if (color(b, true)) {
            D2D1_POINT_2F p[4] = {{r->left, r->top}, {r->right, r->top}, {r->right, r->bottom}, {r->left, r->bottom}};
            out += num(w * scale() * 0.75) + " w\n";
            path(p, 4);
            out += "S\n";
        }
        out += "Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawLine(D2D1_POINT_2F a, D2D1_POINT_2F e, ID2D1Brush* b, FLOAT w, ID2D1StrokeStyle* ss) override {
        out += "q\n";
        if (color(b, true)) {
            out += num(std::max(0.1f, w * scale() * 0.75f)) + " w\n";
            if (ss && ss->GetDashStyle() != D2D1_DASH_STYLE_SOLID) out += "[" + num(w * 2.25) + " " + num(w * 1.5) + "] 0 d\n";
            out += pt(a) + " m " + pt(e) + " l S\n";
        }
        out += "Q\n";
        return S_OK;
    }
    void geometry(ID2D1Geometry* g, bool fill, float width) {
        PathSink ps;
        ps.pageH = pageH;
        if (FAILED(g->Simplify(D2D1_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES, &m, 0.1f, &ps))) return;
        if (fill) out += ps.ops + (ps.mode == D2D1_FILL_MODE_ALTERNATE ? "f*\n" : "f\n");
        else out += num(width * scale() * 0.75) + " w\n" + ps.ops + "S\n";
    }
    HRESULT STDMETHODCALLTYPE FillGeometry(ID2D1Geometry* g, ID2D1Brush* b, ID2D1Brush*) override {
        out += "q\n";
        if (color(b, false)) geometry(g, true, 0);
        out += "Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGeometry(ID2D1Geometry* g, ID2D1Brush* b, FLOAT w, ID2D1StrokeStyle*) override {
        out += "q\n";
        if (color(b, true)) geometry(g, false, w);
        out += "Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PushAxisAlignedClip(const D2D1_RECT_F* r, D2D1_ANTIALIAS_MODE) override {
        D2D1_POINT_2F p[4] = {{r->left, r->top}, {r->right, r->top}, {r->right, r->bottom}, {r->left, r->bottom}};
        out += "q\n";
        path(p, 4);
        out += "W n\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PopAxisAlignedClip() override { out += "Q\n"; return S_OK; }
    HRESULT STDMETHODCALLTYPE PushLayer(const D2D1_LAYER_PARAMETERS1* lp, ID2D1Layer*) override {
        out += "q\n";
        if (lp && lp->contentBounds.right - lp->contentBounds.left < 1e6f) {
            const D2D1_RECT_F& r = lp->contentBounds;
            D2D1_POINT_2F p[4] = {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
            path(p, 4);
            out += "W n\n";
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PopLayer() override { out += "Q\n"; return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawBitmap(ID2D1Bitmap* bmp, const D2D1_RECT_F* dst, FLOAT, D2D1_INTERPOLATION_MODE, const D2D1_RECT_F*, const D2D1_MATRIX_4X4_F*) override {
        // pictures: one image XObject per picture, placed with a matrix that maps the unit square onto the rectangle
        if (!bmp || !view || !images) return S_OK;
        uint64_t mid = view->mediaOfBitmap(bmp);
        if (!mid) return S_OK;
        auto it = images->find(mid);
        if (it == images->end()) it = images->emplace(mid, "Im" + std::to_string(images->size() + 1)).first;
        D2D1_RECT_F r;
        if (dst) r = *dst;
        else { D2D1_SIZE_F s = bmp->GetSize(); r = {0, 0, s.width, s.height}; }
        auto P = [&](float x, float y) { D2D1_POINT_2F q = tx({x, y}); return std::pair<double, double>{q.x * 0.75, (pageH - q.y) * 0.75}; };
        auto [ex, ey] = P(r.left, r.bottom);
        auto [ax, ay] = P(r.right, r.bottom);
        auto [cx, cy] = P(r.left, r.top);
        out += "q " + num(ax - ex) + " " + num(ay - ey) + " " + num(cx - ex) + " " + num(cy - ey) + " " + num(ex) + " " + num(ey) + " cm /" + it->second + " Do Q\n";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawImage(ID2D1Image*, const D2D1_POINT_2F*, const D2D1_RECT_F*, D2D1_INTERPOLATION_MODE, D2D1_COMPOSITE_MODE) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawGdiMetafile(ID2D1GdiMetafile*, const D2D1_POINT_2F*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FillMesh(ID2D1Mesh*, ID2D1Brush*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FillOpacityMask(ID2D1Bitmap*, ID2D1Brush*, const D2D1_RECT_F*, const D2D1_RECT_F*) override { return S_OK; }

    FontRec& fontFor(IDWriteFontFace* face) {
        for (auto& f : *fonts) if (f.face.Get() == face) return f;
        // the same font can arrive as different face objects: compare the file and index
        UINT32 n1 = 1;
        ComPtr<IDWriteFontFile> f1;
        const void* k1 = nullptr;
        UINT32 s1 = 0;
        if (SUCCEEDED(face->GetFiles(&n1, f1.GetAddressOf())) && f1 && SUCCEEDED(f1->GetReferenceKey(&k1, &s1))) {
            for (auto& f : *fonts) {
                UINT32 n2 = 1;
                ComPtr<IDWriteFontFile> f2;
                const void* k2 = nullptr;
                UINT32 s2 = 0;
                if (f.face->GetIndex() == face->GetIndex() && f.face->GetSimulations() == face->GetSimulations() &&
                    SUCCEEDED(f.face->GetFiles(&n2, f2.GetAddressOf())) && f2 && SUCCEEDED(f2->GetReferenceKey(&k2, &s2)) && s1 == s2 &&
                    memcmp(k1, k2, s1) == 0)
                    return f;
            }
        }
        FontRec r;
        r.face = face;
        r.res = "F" + std::to_string(fonts->size() + 1);
        DWRITE_FONT_METRICS fm{};
        face->GetMetrics(&fm);
        r.upem = fm.designUnitsPerEm ? fm.designUnitsPerEm : 1000;
        r.outline = face->GetType() != DWRITE_FONT_FACE_TYPE_TRUETYPE;
        fonts->push_back(r);
        return fonts->back();
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(D2D1_POINT_2F origin, const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION* desc, ID2D1Brush* b,
                                           DWRITE_MEASURING_MODE) override {
        if (!run || !run->fontFace || run->glyphCount == 0) return S_OK;
        FontRec& f = fontFor(run->fontFace);
        out += "q\n";
        if (!color(b, false)) { out += "Q\n"; return S_OK; }
        if (f.outline) {
            // fonts we cannot embed are drawn as outlines: the page looks right, the text is not selectable
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> gs;
            if (SUCCEEDED(factory->CreatePathGeometry(&pg)) && SUCCEEDED(pg->Open(&gs))) {
                run->fontFace->GetGlyphRunOutline(run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets, run->glyphCount,
                                                  run->isSideways, run->bidiLevel % 2, gs.Get());
                gs->Close();
                D2D1_MATRIX_3X2_F keep = m;
                m = D2D1::Matrix3x2F::Translation(origin.x, origin.y) * m;
                geometry(pg.Get(), true, 0);
                m = keep;
            }
            out += "Q\n";
            return S_OK;
        }
        // Unicode for copy and search: each cluster's text goes to its first glyph
        if (desc && desc->string && desc->clusterMap) {
            UINT32 len = desc->stringLength;
            for (UINT32 i = 0; i < len;) {
                UINT16 g0 = desc->clusterMap[i];
                UINT32 j = i + 1;
                while (j < len && desc->clusterMap[j] == g0) ++j;
                if (g0 < run->glyphCount) {
                    uint16_t gid = run->glyphIndices[g0];
                    std::u16string txt((const char16_t*)desc->string + i, j - i);
                    if (txt != u"￼" && !f.uni.count(gid)) f.uni[gid] = txt;
                }
                i = j;
            }
        }
        std::vector<DWRITE_GLYPH_METRICS> gm(run->glyphCount);
        run->fontFace->GetDesignGlyphMetrics(run->glyphIndices, run->glyphCount, gm.data(), run->isSideways);
        float s = scale();
        double sizePt = run->fontEmSize * s * 0.75;
        D2D1_POINT_2F o = tx(origin);
        DWRITE_FONT_SIMULATIONS sim = run->fontFace->GetSimulations();
        out += "BT\n/" + f.res + " " + num(sizePt) + " Tf\n";
        if (sim & DWRITE_FONT_SIMULATIONS_BOLD) out += "2 Tr " + num(sizePt * 0.03) + " w\n";
        std::string skew = (sim & DWRITE_FONT_SIMULATIONS_OBLIQUE) ? "0.2" : "0";
        out += "1 0 " + skew + " 1 " + num(o.x * 0.75) + " " + num((pageH - o.y) * 0.75) + " Tm\n[";
        for (UINT32 i = 0; i < run->glyphCount; ++i) {
            uint16_t gid = run->glyphIndices[i];
            f.glyphs.insert(gid);
            out += "<" + hex4(gid) + ">";
            double natural = (double)gm[i].advanceWidth / f.upem * sizePt;
            double wanted = (run->glyphAdvances ? run->glyphAdvances[i] : (double)gm[i].advanceWidth / f.upem * run->fontEmSize) * s * 0.75;
            double adj = (natural - wanted) * 1000.0 / sizePt;
            if (std::fabs(adj) > 0.05) out += num(adj);
        }
        out += "] TJ\nET\nQ\n";
        return S_OK;
    }
};

// ---------------------------------------------------------------- the file

struct Writer {
    std::vector<std::string> objs;
    int add(const std::string& s) { objs.push_back(s); return (int)objs.size(); }
    int reserve() { objs.emplace_back(); return (int)objs.size(); }
    void set(int id, const std::string& s) { objs[(size_t)id - 1] = s; }
    static std::string ref(int id) { return std::to_string(id) + " 0 R"; }
    int stream(const std::string& dict, const std::string& data, bool compress = true) {
        std::string body = compress ? deflate(data) : data;
        std::string d = "<< " + dict + (compress ? " /Filter /FlateDecode" : "") + " /Length " + std::to_string(body.size()) + " >>\nstream\n";
        return add(d + body + "\nendstream");
    }
    Bytes finish(int root, int info, const std::string& idHex) {
        std::string f = "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n";
        std::vector<size_t> offs;
        for (size_t i = 0; i < objs.size(); ++i) {
            offs.push_back(f.size());
            f += std::to_string(i + 1) + " 0 obj\n" + objs[i] + "\nendobj\n";
        }
        size_t xref = f.size();
        f += "xref\n0 " + std::to_string(objs.size() + 1) + "\n0000000000 65535 f \n";
        char b[32];
        for (size_t o : offs) { snprintf(b, sizeof(b), "%010zu 00000 n \n", o); f += b; }
        f += "trailer\n<< /Size " + std::to_string(objs.size() + 1) + " /Root " + ref(root);
        if (info) f += " /Info " + ref(info);
        if (!idHex.empty()) f += " /ID [<" + idHex + "> <" + idHex + ">]";
        f += " >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
        return Bytes(f.begin(), f.end());
    }
};

std::string pdfDate(const std::string& iso) {
    // 2024-03-01T09:30:00Z -> D:20240301093000Z
    std::string d;
    for (char c : iso) if (isdigit((unsigned char)c)) d += c;
    if (d.size() < 8) return {};
    while (d.size() < 14) d += '0';
    return "(D:" + d.substr(0, 14) + "Z)";
}

}  // namespace

doc::Profile printProfile(const doc::Profile& p) {
    // ADR-0006: a dark theme comes out on white paper with readable colours
    doc::Profile q = p;
    if (!p.darkPaper()) return q;
    q.paper = 0xFFFFFF;
    q.text = 0x000000;
    q.link = doc::printColor(p, p.link);
    q.heading = doc::printColor(p, p.heading);
    q.separator = doc::printColor(p, p.separator);
    for (auto& s : q.styles) {
        if (s.color >= 0) s.color = doc::printColor(p, (uint32_t)s.color);
        if (s.shade >= 0) s.shade = 0xF2F2F2;
    }
    return q;
}

bool exportPdf(const doc::Document& src, const doc::Profile& profile, bool printColors, ui::Gfx& g, Bytes& out) {
    ID2D1DeviceContext* dc = g.dc();
    if (!dc) return false;
    doc::Document d = src;
    doc::History hist;
    DocView view;
    view.attach(&d, &hist);
    view.setProfile(printColors ? printProfile(profile) : profile);
    if (!view.layoutForExport(g)) return false;
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    std::vector<FontRec> fonts;
    std::map<int, std::string> alphas;
    std::map<uint64_t, std::string> images;
    struct PageOut { float w, h; std::string content; };
    std::vector<PageOut> pages;
    ComPtr<ID2D1Image> oldTarget;
    dc->GetTarget(&oldTarget);
    D2D1_MATRIX_3X2_F oldTransform;
    dc->GetTransform(&oldTransform);
    for (int i = 0; i < view.pageCount(); ++i) {
        ComPtr<ID2D1CommandList> cl;
        if (FAILED(dc->CreateCommandList(&cl))) break;
        dc->SetTarget(cl.Get());
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        view.drawPageForExport(g, i);
        dc->EndDraw();
        dc->SetTarget(oldTarget.Get());
        if (FAILED(cl->Close())) break;
        PdfSink sink;
        sink.pageH = view.pageH(i);
        sink.factory = factory.Get();
        sink.fonts = &fonts;
        sink.alphas = &alphas;
        sink.view = &view;
        sink.images = &images;
        if (FAILED(cl->Stream(&sink))) break;
        pages.push_back({view.pageW(i), view.pageH(i), std::move(sink.out)});
    }
    dc->SetTarget(oldTarget.Get());
    dc->SetTransform(oldTransform);
    if (pages.empty()) return false;

    Writer w;
    int pagesId = w.reserve();
    // fonts: subset TrueType, Identity-H, widths and ToUnicode
    std::string fontRes;
    int tagN = 0;
    for (auto& f : fonts) {
        if (f.outline || f.glyphs.empty()) continue;
        std::string file;
        bool coll = false, cff = false;
        if (!fontFileBytes(f.face.Get(), file, coll, cff) || coll || cff) continue;
        std::vector<SfntTable> tables;
        readTables(file, tables);
        std::string ps = postScriptName(file, tables);
        if (ps.empty()) ps = "Font" + std::to_string(tagN + 1);
        std::string sub = subsetTrueType(file, f.glyphs);
        if (sub.empty()) sub = file;
        char tag[8];
        int k = ++tagN;
        for (int t = 5; t >= 0; --t) { tag[t] = (char)('A' + k % 26); k /= 26; }
        tag[6] = 0;
        std::string base = std::string(tag) + "+" + ps;
        int fileId = w.stream("/Length1 " + std::to_string(sub.size()), sub);
        DWRITE_FONT_METRICS fm{};
        f.face->GetMetrics(&fm);
        double sc = 1000.0 / f.upem;
        int italic = f.face->GetSimulations() & DWRITE_FONT_SIMULATIONS_OBLIQUE ? -12 : 0;
        int descId = w.add("<< /Type /FontDescriptor /FontName /" + base + " /Flags 32 /FontBBox [" + num(-0.2 * 1000) + " " + num(-fm.descent * sc) +
                           " " + num(1.2 * 1000) + " " + num(fm.ascent * sc) + "] /ItalicAngle " + std::to_string(italic) + " /Ascent " + num(fm.ascent * sc) +
                           " /Descent " + num(-fm.descent * sc) + " /CapHeight " + num(fm.capHeight * sc) + " /StemV 80 /FontFile2 " + Writer::ref(fileId) + " >>");
        std::vector<uint16_t> gl(f.glyphs.begin(), f.glyphs.end());
        std::vector<DWRITE_GLYPH_METRICS> gm(gl.size());
        f.face->GetDesignGlyphMetrics(gl.data(), (UINT32)gl.size(), gm.data(), FALSE);
        std::string W = "[";
        for (size_t i = 0; i < gl.size(); ++i) W += std::to_string(gl[i]) + " [" + num(gm[i].advanceWidth * sc) + "] ";
        W += "]";
        int cidId = w.add("<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" + base +
                          " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor " + Writer::ref(descId) +
                          " /DW 1000 /W " + W + " /CIDToGIDMap /Identity >>");
        std::string cmap = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                           "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
        std::vector<std::pair<uint16_t, std::u16string>> maps(f.uni.begin(), f.uni.end());
        for (size_t i = 0; i < maps.size(); i += 100) {
            size_t n = std::min<size_t>(100, maps.size() - i);
            cmap += std::to_string(n) + " beginbfchar\n";
            for (size_t j = i; j < i + n; ++j) {
                cmap += "<" + hex4(maps[j].first) + "> <";
                for (char16_t c : maps[j].second) cmap += hex4(c);
                cmap += ">\n";
            }
            cmap += "endbfchar\n";
        }
        cmap += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
        int toUni = w.stream("", cmap);
        int fontId = w.add("<< /Type /Font /Subtype /Type0 /BaseFont /" + base + " /Encoding /Identity-H /DescendantFonts [" + Writer::ref(cidId) +
                           "] /ToUnicode " + Writer::ref(toUni) + " >>");
        fontRes += "/" + f.res + " " + Writer::ref(fontId) + " ";
    }
    std::string gsRes;
    for (auto& [a, name] : alphas) gsRes += "/" + name + " << /Type /ExtGState /ca " + num(a / 1000.0) + " /CA " + num(a / 1000.0) + " >> ";
    // pictures (ADR-0012, ADR-0023): JPEG goes in as it is, PNG as raw samples with a soft mask for transparency
    std::string xoRes;
    for (auto& [mid, name] : images) {
        auto m = d.media.find(mid);
        if (m == d.media.end()) continue;
        const doc::Media& md = m->second;
        img::Info info;
        img::probe(md.data, info);
        int id = 0;
        if (info.mime == "image/jpeg" && info.components > 0) {
            const char* cs = info.components == 1 ? "/DeviceGray" : info.components == 4 ? "/DeviceCMYK" : "/DeviceRGB";
            std::string dict = "/Type /XObject /Subtype /Image /Width " + std::to_string(info.w) + " /Height " + std::to_string(info.h) +
                               " /ColorSpace " + cs + " /BitsPerComponent 8 /Filter /DCTDecode";
            if (info.components == 4 && info.adobeInverted) dict += " /Decode [1 0 1 0 1 0 1 0]";
            id = w.stream(dict, std::string(md.data.begin(), md.data.end()), false);
        } else {
            img::Rgba im;
            if (!decodeImage(md.data, im)) continue;
            std::string rgb((size_t)im.w * im.h * 3, '\0'), alpha;
            bool hasA = img::hasTransparency(im);
            if (hasA) alpha.resize((size_t)im.w * im.h);
            for (size_t i = 0, j = 0; i < im.px.size(); i += 4, ++j) {
                rgb[j * 3] = (char)im.px[i];
                rgb[j * 3 + 1] = (char)im.px[i + 1];
                rgb[j * 3 + 2] = (char)im.px[i + 2];
                if (hasA) alpha[j] = (char)im.px[i + 3];
            }
            std::string size = " /Width " + std::to_string(im.w) + " /Height " + std::to_string(im.h);
            int smask = hasA ? w.stream("/Type /XObject /Subtype /Image" + size + " /ColorSpace /DeviceGray /BitsPerComponent 8", alpha) : 0;
            id = w.stream("/Type /XObject /Subtype /Image" + size + " /ColorSpace /DeviceRGB /BitsPerComponent 8" +
                          (smask ? " /SMask " + Writer::ref(smask) : std::string()), rgb);
        }
        // the stream helper prefixes the dictionary with "<<" itself
        xoRes += "/" + name + " " + Writer::ref(id) + " ";
    }
    std::string resources = "<< /Font << " + fontRes + ">> /ExtGState << " + gsRes + ">> /XObject << " + xoRes + ">> >>";
    int resId = w.add(resources);
    std::string kids;
    for (auto& p : pages) {
        int cId = w.stream("", p.content);
        int pId = w.add("<< /Type /Page /Parent " + Writer::ref(pagesId) + " /MediaBox [0 0 " + num(p.w * 0.75) + " " + num(p.h * 0.75) + "] /Resources " +
                        Writer::ref(resId) + " /Contents " + Writer::ref(cId) + " >>");
        kids += Writer::ref(pId) + " ";
    }
    w.set(pagesId, "<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(pages.size()) + " >>");
    // metadata (ADR-0010): only what the user filled in
    const doc::Meta& m = src.meta;
    std::string info;
    auto str = [&](const char* key, const char* field) {
        std::string v = m.get(field);
        if (!v.empty()) info += std::string("/") + key + " " + utf16Hex(textOf(v)) + " ";
    };
    str("Title", "title");
    str("Author", "author");
    str("Subject", "subject");
    str("Keywords", "keywords");
    str("Creator", "application");
    str("Producer", "producer");
    str("Company", "company");
    str("Description", "description");
    if (!pdfDate(m.get("created")).empty()) info += "/CreationDate " + pdfDate(m.get("created")) + " ";
    if (!pdfDate(m.get("modified")).empty()) info += "/ModDate " + pdfDate(m.get("modified")) + " ";
    for (auto& c : m.custom)
        if (!c.name.empty()) {
            std::string key;
            for (char ch : c.name) if (isalnum((unsigned char)ch)) key += ch;
            if (!key.empty()) info += "/" + key + " " + utf16Hex(textOf(c.value)) + " ";
        }
    int infoId = info.empty() ? 0 : w.add("<< " + info + ">>");
    std::string cat = "<< /Type /Catalog /Pages " + Writer::ref(pagesId);
    if (!m.get("language").empty()) cat += " /Lang " + utf16Hex(textOf(m.get("language")));
    if (!m.get("title").empty()) cat += " /ViewerPreferences << /DisplayDocTitle true >>";
    int catId = w.add(cat + " >>");
    std::string idHex;
    for (unsigned char c : m.get("identifier")) { char b[4]; snprintf(b, sizeof(b), "%02X", c); idHex += b; }
    out = w.finish(catId, infoId, idHex);
    return true;
}

}  // namespace sc::editor
