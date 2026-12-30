#include "editor/docview.h"
#include "doc/hyphen.h"

#include <map>

#include <d2d1helper.h>
#include <imm.h>

#include <algorithm>
#include <cmath>

#include "doc/lists.h"
#include "doc/serialize.h"
#include "editor/fonts.h"
#include "editor/images.h"
#include "editor/spell.h"

namespace sc::editor {

using namespace doc;
using ui::Color;
using ui::Rect;

namespace {

constexpr float kPageGap = 24;
constexpr float kTabStop = 47.244f;   // 12.5 mm
inline float tw(int32_t twips) { return twips / 15.0f; }        // twips -> DIP
inline float pt20(int32_t v) { return v / 15.0f; }               // 1/20 pt -> DIP (96/72/20)

Color rgbColor(uint32_t c, float a = 1.0f) { return ui::rgb(c, a); }

// A line above or below a paragraph (ADR-0028): a point of air, the line, a little air after it.
constexpr float kRuleGap = 1.333f;
inline float ruleThick(const BorderLine& r) { return r.w / 6.0f * (r.kind == 1 ? 3 : 1); }   // eighths of a point -> DIP
inline float ruleRoom(const BorderLine& r) { return kRuleGap + ruleThick(r) + 1.0f; }

// First-line indent as an invisible inline object (DirectWrite has no first-line indent).
class Spacer final : public IDWriteInlineObject {
public:
    explicit Spacer(float w) : w_(w) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** obj) override {
        if (riid == __uuidof(IDWriteInlineObject) || riid == __uuidof(IUnknown)) { *obj = this; AddRef(); return S_OK; }
        *obj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT, FLOAT, BOOL, BOOL, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        m->width = w_;
        m->height = 0;
        m->baseline = 0;
        m->supportsSideways = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* o) override { *o = {}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = DWRITE_BREAK_CONDITION_NEUTRAL;
        *after = DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
        return S_OK;
    }

private:
    LONG ref_ = 1;
    float w_;
};

// An inline picture: a character-sized box in the line, drawn by the view that owns the layout (ADR-0012).
class ImageObject final : public IDWriteInlineObject {
public:
    ImageObject(DocView* v, uint64_t media, float w, float h) : v_(v), media_(media), w_(w), h_(h) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** obj) override {
        if (riid == __uuidof(IDWriteInlineObject) || riid == __uuidof(IUnknown)) { *obj = this; AddRef(); return S_OK; }
        *obj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown*) override {
        v_->drawInlineImage(media_, x, y, w_, h_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        m->width = w_;
        m->height = h_;
        m->baseline = h_;   // sits on the baseline like a letter
        m->supportsSideways = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* o) override { *o = {}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = DWRITE_BREAK_CONDITION_CAN_BREAK;
        *after = DWRITE_BREAK_CONDITION_CAN_BREAK;
        return S_OK;
    }

private:
    LONG ref_ = 1;
    DocView* v_;
    uint64_t media_;
    float w_, h_;
};

std::unordered_map<std::wstring, ComPtr<IDWriteTextFormat>>& formatCache() {
    static std::unordered_map<std::wstring, ComPtr<IDWriteTextFormat>> m;
    return m;
}

// Fonts a file asks for but this computer lacks: metric-compatible substitutes first, then the style font (ADR-0014).
std::wstring familyFor(const std::string& requested, const std::string& styleFont) {
    std::wstring fam = wideOf(textOf(requested));
    static std::unordered_map<std::wstring, std::wstring> cache;
    auto it = cache.find(fam + L"|" + wideOf(textOf(styleFont)));
    if (it != cache.end()) return it->second;
    std::wstring out = fam;
    if (!editor::fonts().hasFamily(fam)) {
        static const std::pair<const wchar_t*, const wchar_t*> subs[] = {
            {L"Liberation Serif", L"Times New Roman"}, {L"Tinos", L"Times New Roman"}, {L"Times", L"Times New Roman"},
            {L"Liberation Sans", L"Arial"},            {L"Arimo", L"Arial"},           {L"Helvetica", L"Arial"},
            {L"Liberation Mono", L"Courier New"},      {L"Cousine", L"Courier New"},   {L"Courier", L"Courier New"},
            {L"Carlito", L"Calibri"},                  {L"Caladea", L"Cambria"},       {L"DejaVu Sans", L"Verdana"},
            {L"Noto Sans", L"Segoe UI"},               {L"Noto Serif", L"Georgia"},    {L"PT Astra Serif", L"Times New Roman"}};
        out.clear();
        for (auto& [from, to] : subs)
            if (fam == from && editor::fonts().hasFamily(to)) out = to;
        if (out.empty()) out = wideOf(textOf(styleFont));
    }
    cache[fam + L"|" + wideOf(textOf(styleFont))] = out;
    return out;
}

IDWriteTextFormat* formatFor(const std::wstring& family, float sizeDip, bool bold, bool italic) {
    std::wstring key = family + L"|" + std::to_wstring((int)(sizeDip * 100)) + (bold ? L"b" : L"") + (italic ? L"i" : L"");
    auto& m = formatCache();
    auto it = m.find(key);
    if (it != m.end()) return it->second.Get();
    ComPtr<IDWriteTextFormat> f;
    Fonts& F = fonts();
    if (!F.factory()) return nullptr;
    std::wstring fam = F.hasFamily(family) ? family : std::wstring(L"Times New Roman");
    F.factory()->CreateTextFormat(fam.c_str(), F.collection(), bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                  italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  std::max(1.0f, sizeDip), L"en-us", &f);
    if (!f) return nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    f->SetIncrementalTabStop(kTabStop);
    IDWriteTextFormat* raw = f.Get();
    m.emplace(key, std::move(f));
    return raw;
}

void clipboardSetAll(HWND hwnd, const std::wstring& text, const std::string& fragmentJson, const std::string& html, const std::string& rtf) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    auto put = [](UINT fmt, const void* data, size_t bytes) {
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!h) return;
        memcpy(GlobalLock(h), data, bytes);
        GlobalUnlock(h);
        SetClipboardData(fmt, h);
    };
    std::wstring crlf;
    for (wchar_t c : text) { if (c == L'\n') crlf += L"\r\n"; else crlf += c; }
    put(CF_UNICODETEXT, crlf.c_str(), (crlf.size() + 1) * sizeof(wchar_t));
    UINT frag = RegisterClipboardFormatW(L"Scrolls.Fragment");
    if (frag) put(frag, fragmentJson.c_str(), fragmentJson.size() + 1);
    if (!html.empty()) {
        // CF_HTML: a header with byte offsets of the whole HTML and of the fragment
        std::string pre = "<html><body>\r\n<!--StartFragment-->", post = "<!--EndFragment-->\r\n</body></html>";
        char head[200];
        const char* fmt = "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
        size_t hl = (size_t)snprintf(head, sizeof(head), fmt, (size_t)0, (size_t)0, (size_t)0, (size_t)0);
        size_t sh = hl, sf = hl + pre.size(), ef = sf + html.size(), eh = ef + post.size();
        snprintf(head, sizeof(head), fmt, sh, eh, sf, ef);
        std::string all = std::string(head) + pre + html + post;
        if (UINT f = RegisterClipboardFormatW(L"HTML Format")) put(f, all.c_str(), all.size() + 1);
    }
    if (!rtf.empty())
        if (UINT f = RegisterClipboardFormatW(L"Rich Text Format")) put(f, rtf.c_str(), rtf.size() + 1);
    CloseClipboard();
}

std::string clipboardBytes(HWND hwnd, UINT fmt) {
    std::string out;
    if (!fmt || !IsClipboardFormatAvailable(fmt) || !OpenClipboard(hwnd)) return out;
    HANDLE h = GetClipboardData(fmt);
    if (h) {
        const char* p = static_cast<const char*>(GlobalLock(h));
        size_t n = GlobalSize(h);
        if (p) out.assign(p, strnlen(p, n));
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

std::wstring clipboardText(HWND hwnd) {
    std::wstring out;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(hwnd)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) out = p;
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

double nowSec() { return GetTickCount64() / 1000.0; }

}  // namespace

DocView::DocView() : profile_(classicProfile()) {}
DocView::~DocView() = default;

void DocView::attach(Document* d, History* h) {
    doc_ = d;
    hist_ = h;
    cache_.clear();
    sel = Sel(docStart(*d));
    rev_++;
}

void DocView::setProfile(const Profile& p) {
    profile_ = p;
    profileRev_++;
    rev_++;
}

void DocView::setZoom(float z) {
    fitWidth_ = false;
    zoom_ = std::clamp(z, 0.5f, 3.0f);
    scrollToCaret_ = true;
}

ID2D1SolidColorBrush* DocView::brushFor(ui::Gfx& g, uint32_t c, float a) {
    uint64_t key = ((uint64_t)c << 8) | (uint64_t)std::lround(a * 255);
    auto it = brushes_.find(key);
    if (it != brushes_.end()) return it->second.Get();
    ComPtr<ID2D1SolidColorBrush> b;
    g.dc()->CreateSolidColorBrush({((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f, a}, &b);
    ID2D1SolidColorBrush* raw = b.Get();
    brushes_.emplace(key, std::move(b));
    return raw;
}

// ---------------------------------------------------------------- layout

namespace {

// Justified text the way word processors set it: only the spaces of a line stretch. DirectWrite's own
// justification also pulls apart the letters of a line that has few spaces ("э л е к т р о"), which no
// document should show. `reserve` is the room a line keeps at its right end for the hyphen drawn there.
// Returns false when the lines came out differently: the caller then falls back to DirectWrite.
bool justifyLines(IDWriteTextLayout* lay, const std::wstring& text, std::vector<DWRITE_LINE_METRICS>& lm, float width,
                  const std::vector<float>& reserve) {
    ComPtr<IDWriteTextLayout1> l1;
    if (FAILED(lay->QueryInterface(IID_PPV_ARGS(&l1)))) return false;
    UINT32 nc = 0;
    lay->GetClusterMetrics(nullptr, 0, &nc);
    std::vector<DWRITE_CLUSTER_METRICS> cm(nc);
    if (nc && FAILED(lay->GetClusterMetrics(cm.data(), nc, &nc))) return false;
    std::vector<float> adv(text.size(), 0);   // the advance of a cluster sits on its first position
    {
        size_t p = 0;
        for (auto& c : cm) {
            if (p < adv.size()) adv[p] = c.width;
            p += c.length;
        }
    }
    bool any = false;
    uint32_t pos = 0;
    for (size_t k = 0; k + 1 < lm.size(); ++k) {   // the last line of a paragraph stays as typed
        uint32_t a = pos, e = std::min<uint32_t>(pos + lm[k].length, (uint32_t)text.size());
        pos = e;
        uint32_t ce = e;
        while (ce > a && text[ce - 1] == L' ') --ce;
        if (ce <= a) continue;
        wchar_t last = text[ce - 1];
        if (last == 0x2028 || last == L'\n' || last == L'\r' || last == 0x000B) continue;   // a manual line break ends the line as it is
        uint32_t from = a;
        for (uint32_t q = a; q < ce; ++q)
            if (text[q] == L'\t') from = q + 1;                                             // only what follows the last tab stretches
        float lw = 0;
        for (uint32_t q = a; q < ce; ++q) lw += adv[q];
        std::vector<uint32_t> gaps;
        bool word = false;
        for (uint32_t q = from; q < ce; ++q) {
            wchar_t c = text[q];
            if (c == L' ' || c == 0x00A0) { if (word) gaps.push_back(q); }
            else word = true;
        }
        if (gaps.empty()) continue;
        float per = (width - lw - (k < reserve.size() ? reserve[k] : 0) - 0.5f) / (float)gaps.size();
        per = std::max(per, -0.25f * adv[gaps.front()]);    // a little tighter when the hyphen needs the room, never glued
        if (std::fabs(per) < 0.01f) continue;
        for (uint32_t q : gaps) l1->SetCharacterSpacing(0, per, 0, {q, 1});
        any = true;
    }
    if (!any) return true;
    // stretching must not move a word to another line
    UINT32 n = 0;
    lay->GetLineMetrics(nullptr, 0, &n);
    std::vector<DWRITE_LINE_METRICS> now(n);
    if (n) lay->GetLineMetrics(now.data(), n, &n);
    bool same = now.size() == lm.size();
    for (size_t k = 0; same && k < now.size(); ++k) same = now[k].length == lm[k].length;
    if (!same) {
        l1->SetCharacterSpacing(0, 0, 0, {0, (UINT32)text.size()});
        return false;
    }
    lm = now;
    return true;
}

}  // namespace

ParaLayout& DocView::layoutOf(int i, ui::Gfx& g) {
    const Block& b = doc_->blocks[(size_t)i];
    ParaLayout& L = cache_[b.id];
    float width = 0;
    // the content width comes from the page the block is laid out on; paginate() stores it beforehand
    width = L.width;
    if (L.layout && L.version == b.version && L.profileRev == profileRev_ && L.devGen == devGen_ && L.hyph == doc_->autoHyphen) return L;
    L.hyph = doc_->autoHyphen;
    L.version = b.version;
    L.profileRev = profileRev_;
    L.devGen = devGen_;
    L.layout.Reset();
    L.lineTop.clear();
    L.lineH.clear();
    L.lineBase.clear();
    L.lineStart.clear();
    L.lineLen.clear();
    L.label = (size_t)i < labels_.size() ? labels_[(size_t)i] : Text();
    L.fixedH = 0;
    if (b.kind == BlockKind::Separator) { L.fixedH = 18; L.before = L.after = 0; return L; }
    if (!b.isText()) { L.fixedH = 0; return L; }
    ResolvedPara rp = resolvePara(profile_, b);
    L.indentL = tw(rp.indentL);
    L.indentR = tw(rp.indentR);
    L.hang = rp.firstLine < 0 ? tw(-rp.firstLine) : tw(profile_.listIndent);
    L.before = tw(rp.spaceBefore);
    L.after = tw(rp.spaceAfter);
    // a line above or below the paragraph takes its own room: a gap of a point, the line, a little air
    L.ruleT = b.pf.ruleTop.on() ? ruleRoom(b.pf.ruleTop) : 0;
    L.ruleB = b.pf.ruleBottom.on() ? ruleRoom(b.pf.ruleBottom) : 0;
    L.before += L.ruleT;
    L.after += L.ruleB;
    L.keepNext = rp.keepNext;
    L.keepLines = rp.keepLines;
    L.pageBreakBefore = rp.pageBreakBefore;
    L.shade = rp.shade;
    L.hyphens.clear();
    float w = std::max(24.0f, width - L.indentL - L.indentR);
    ResolvedChar base = resolveChar(profile_, b.style, CharFmt{});
    std::wstring text = wideOf(b.text);
    L.pre = 0;
    // Automatic hyphenation: soft hyphens go into the text of the layout only, the document keeps its words whole.
    // Headings and code are not broken.
    L.ins.clear();
    if (doc_->autoHyphen && (b.style == StyleId::Normal || b.style == StyleId::Quote)) {
        hyphenPoints(b.text, L.ins);
        for (size_t k = L.ins.size(); k-- > 0;) text.insert(text.begin() + L.ins[k], L'\x00AD');
    }
    // First line: an indent is a spacer in front of the text. A hanging first line (negative) of a plain paragraph is
    // the same spacer with a negative width: the line starts to the left of the others and gets that much more room.
    float firstX = tw(rp.firstLine);
    if (b.list.kind != ListKind::None && firstX < 0) firstX = 0;
    firstX = std::max(firstX, -L.indentL);
    if (std::fabs(firstX) > 0.01f && !text.empty()) { text.insert(text.begin(), L'\xFFFC'); L.pre = 1; }
    IDWriteTextFormat* fmt = formatFor(wideOf(textOf(base.font)), pt20(base.size), base.bold, base.italic);
    Fonts& F = fonts();
    if (!fmt || !F.factory()) return L;
    if (FAILED(F.factory()->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt, w, 1e6f, &L.layout))) return L;
    IDWriteTextLayout* lay = L.layout.Get();
    DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING;
    if (rp.align == Align::Center) al = DWRITE_TEXT_ALIGNMENT_CENTER;
    else if (rp.align == Align::Right) al = DWRITE_TEXT_ALIGNMENT_TRAILING;
    lay->SetTextAlignment(al);   // justified text starts left aligned: justifyLines() below stretches its spaces
    if (rp.lineSpacing > 0 && rp.lineSpacing != 100) {
        ComPtr<IDWriteTextLayout3> l3;
        if (SUCCEEDED(L.layout.As(&l3))) {
            float m = rp.lineSpacing / 100.0f;
            DWRITE_LINE_SPACING ls{};
            ls.method = DWRITE_LINE_SPACING_METHOD_PROPORTIONAL;
            ls.height = m;
            ls.baseline = m;
            ls.leadingBefore = 0;
            ls.fontLineGapUsage = DWRITE_FONT_LINE_GAP_USAGE_DEFAULT;
            l3->SetLineSpacing(&ls);
        }
    }
    if (L.pre) {
        Spacer* sp = new Spacer(firstX);
        lay->SetInlineObject(sp, {0, 1});
        sp->Release();
    }
    bool dark = profile_.darkPaper();
    int mpos = 0;   // model offset of the run
    if (!g.dc()) return L;
    // Text of automatic colour turns white in a cell with a dark background, as in Word (ADR-0028): a heading
    // row of a deep tone needs no separate change of the text colour. A colour the person chose stays.
    bool onDarkCell = false;
    if (!dark && b.cell.in() && b.cell.shade >= 0) {
        uint32_t s = (uint32_t)b.cell.shade;
        onDarkCell = 0.299f * ((s >> 16) & 255) + 0.587f * ((s >> 8) & 255) + 0.114f * (s & 255) < 170.0f;
    }
    uint32_t autoCol = onDarkCell ? 0xFFFFFF : base.color;
    lay->SetDrawingEffect(brushFor(g, autoCol), {0, (UINT32)text.size()});
    for (auto& r : b.runs) {
        DWRITE_TEXT_RANGE rg{L.lpb(mpos), L.lpb(mpos + r.len) - L.lpb(mpos)};
        mpos += r.len;
        ResolvedChar rc = resolveChar(profile_, b.style, r.fmt);
        if (rc.font != base.font) lay->SetFontFamilyName(familyFor(rc.font, base.font).c_str(), rg);
        if (rc.size != base.size) lay->SetFontSize(pt20(rc.size), rg);
        if (rc.bold != base.bold) lay->SetFontWeight(rc.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL, rg);
        if (rc.italic != base.italic) lay->SetFontStyle(rc.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, rg);
        if (rc.underline) lay->SetUnderline(TRUE, rg);
        if (rc.strike) lay->SetStrikethrough(TRUE, rg);
        uint32_t col = onDarkCell && r.fmt.color < 0 ? autoCol : rc.color;
        if (dark && r.fmt.color >= 0) col = readableOn(profile_.paper, col);
        if (col != autoCol) lay->SetDrawingEffect(brushFor(g, col), rg);
        if (rc.vert) {
            ComPtr<IDWriteTypography> ty;
            if (SUCCEEDED(F.factory()->CreateTypography(&ty))) {
                ty->AddFontFeature({rc.vert == 1 ? DWRITE_FONT_FEATURE_TAG_SUPERSCRIPT : DWRITE_FONT_FEATURE_TAG_SUBSCRIPT, 1});
                lay->SetTypography(ty.Get(), rg);
            }
        }
        if (r.fmt.img && r.fmt.imgW > 0 && r.fmt.imgH > 0) {
            // never wider than the column, so a big picture still fits on its line
            float iw = tw(r.fmt.imgW), ih = tw(r.fmt.imgH);
            if (iw > w) { ih *= w / iw; iw = w; }
            for (UINT32 k = 0; k < rg.length; ++k) {
                if (b.text[(size_t)L.mp((int)(rg.startPosition + k))] != kObject) continue;
                ImageObject* io = new ImageObject(this, r.fmt.img, iw, ih);
                lay->SetInlineObject(io, {rg.startPosition + k, 1});
                io->Release();
            }
        }
    }
    // One font and one size in the whole paragraph: every line gets the height of that font. Without this a
    // character the font lacks (a non-breaking hyphen, an arrow, an emoji) comes from another font and makes
    // its line taller than its neighbours, so the spacing of a plain paragraph jumps from line to line.
    {
        bool plain = b.text.find(kObject) == Text::npos;
        for (auto& r : b.runs) {
            if (!plain) break;
            ResolvedChar rc = resolveChar(profile_, b.style, r.fmt);
            if (rc.font != base.font || rc.size != base.size || r.fmt.img) plain = false;
        }
        ComPtr<IDWriteTextLayout3> l3;
        ComPtr<IDWriteTextLayout> probe;
        if (plain && SUCCEEDED(L.layout.As(&l3)) && SUCCEEDED(F.factory()->CreateTextLayout(L"x", 1, fmt, 1000, 1000, &probe))) {
            DWRITE_LINE_SPACING ls{};
            ComPtr<IDWriteTextLayout3> p3;
            if (SUCCEEDED(probe.As(&p3)) && SUCCEEDED(l3->GetLineSpacing(&ls))) p3->SetLineSpacing(&ls);   // the same spacing as the paragraph
            DWRITE_LINE_METRICS one{};
            UINT32 got = 0;
            if (SUCCEEDED(probe->GetLineMetrics(&one, 1, &got)) && got == 1 && one.height > 0) {
                ls.method = DWRITE_LINE_SPACING_METHOD_UNIFORM;
                ls.height = one.height;
                ls.baseline = one.baseline;
                ls.leadingBefore = 0;
                l3->SetLineSpacing(&ls);
            }
        }
    }
    UINT32 n = 0;
    lay->GetLineMetrics(nullptr, 0, &n);
    std::vector<DWRITE_LINE_METRICS> lm(n);
    if (n) lay->GetLineMetrics(lm.data(), n, &n);
    // A line that breaks at a soft hyphen gets a visible hyphen (drawPage draws it after the last letter).
    std::vector<float> reserve(lm.size(), 0);
    if (text.find(L'\x00AD') != std::wstring::npos) {
        uint32_t at = 0;
        for (size_t k = 0; k + 1 < lm.size(); ++k) {
            at += lm[k].length;
            uint32_t e = std::min<uint32_t>(at, (uint32_t)text.size());
            while (e > 0 && text[e - 1] == L' ') --e;
            if (e == 0 || text[e - 1] != 0x00AD) continue;
            // the font and colour of the letter before it
            int model = L.mp((int)e - 1), run0 = 0;
            ResolvedChar rc = base;
            const CharFmt* cf = nullptr;
            for (auto& r : b.runs) {
                if (model - 1 < run0 + r.len) { rc = resolveChar(profile_, b.style, r.fmt); cf = &r.fmt; break; }
                run0 += r.len;
            }
            ParaLayout::LineHyphen hy;
            hy.line = (int)k;
            hy.pos = e - 1;
            hy.tf = formatFor(familyFor(rc.font, base.font), pt20(rc.size), rc.bold, rc.italic);
            hy.color = (dark && cf && cf->color >= 0) ? readableOn(profile_.paper, rc.color) : rc.color;
            if (!hy.tf) continue;
            ComPtr<IDWriteTextLayout> hl;
            if (FAILED(F.factory()->CreateTextLayout(L"-", 1, hy.tf, 200, 200, &hl))) continue;
            DWRITE_TEXT_METRICS hm{};
            hl->GetMetrics(&hm);
            hy.w = hm.widthIncludingTrailingWhitespace;
            reserve[k] = hy.w;
            L.hyphens.push_back(hy);
        }
    }
    if (rp.align == Align::Justify && lm.size() > 1 && !justifyLines(lay, text, lm, w, reserve)) lay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_JUSTIFIED);
    float y = 0;
    uint32_t pos = 0;
    for (auto& m : lm) {
        L.lineTop.push_back(y);
        L.lineH.push_back(m.height);
        L.lineBase.push_back(m.baseline);
        L.lineStart.push_back(pos);
        L.lineLen.push_back(m.length);
        y += m.height;
        pos += m.length;
    }
    if (L.lineTop.empty()) { L.lineTop.push_back(0); L.lineBase.push_back(pt20(base.size)); L.lineH.push_back(pt20(base.size) * 1.2f); L.lineStart.push_back(0); L.lineLen.push_back(0); y = L.lineH[0]; }
    L.textH = y;
    return L;
}

void DocView::paginate(ui::Gfx& g) {
    pages_.clear();
    int n = (int)doc_->blocks.size();
    blockFrags_.assign((size_t)n, {});
    laidIds_.resize((size_t)n);
    for (int i = 0; i < n; ++i) laidIds_[(size_t)i] = doc_->blocks[(size_t)i].id;
    labels_ = listLabels(doc_->blocks);
    SectionProps sect = doc_->firstSection;
    int sectIdx = -1;
    float y = 0;
    auto newPage = [&]() {
        Page p;
        p.sect = sect;
        p.sectBlock = sectIdx;
        p.w = tw(sect.width());
        p.h = tw(sect.height());
        p.mL = tw(sect.marginL);
        p.mR = tw(sect.marginR);
        p.mT = tw(sect.marginT);
        p.mB = tw(sect.marginB);
        // a header or footer taller than its margin pushes the body text away, as in Word
        bool firstOfSection = pages_.empty() || pages_.back().sectBlock != sectIdx;
        if (!(sect.firstDifferent && firstOfSection)) {
            float contentW = p.w - p.mL - p.mR, gap = 6;
            float hh = 0, fh = 0;
            // page fields are measured with a wide sample: the real count is known only after pagination
            if (!sect.header.empty()) hh = hfTextHeight(wideOf(expandPageFields(sect.header, 888, 888)), contentW);
            if (sect.pageNumbers == 3) {
                float one = hfTextHeight(L"1", contentW);
                hh = (hh > 0 && sect.headerAlign == 2) ? hh + one : std::max(hh, one);   // the number goes under a right header
            }
            if (!sect.footer.empty()) fh = hfTextHeight(wideOf(expandPageFields(sect.footer, 888, 888)), contentW);
            else if (sect.pageNumbers == 1 || sect.pageNumbers == 2) fh = hfTextHeight(L"1", contentW);
            if (hh > 0) p.mT = std::max(p.mT, tw(sect.headerDist) + hh + gap);
            if (fh > 0) p.mB = std::max(p.mB, tw(sect.footerDist) + fh + gap);
        }
        p.top = pages_.empty() ? kPageGap : pages_.back().top + pages_.back().h + kPageGap;
        pages_.push_back(p);
        y = p.mT;
    };
    newPage();
    auto addFrag = [&](int i, int l0, int l1, float fy, float fh) {
        pages_.back().frags.push_back({i, l0, l1, fy, fh});
        blockFrags_[(size_t)i].push_back({(int)pages_.size() - 1, (int)pages_.back().frags.size() - 1});
    };
    for (int i = 0; i < n; ++i) {
        const Block& b = doc_->blocks[(size_t)i];
        Page* P = &pages_.back();
        float contentW = P->w - P->mL - P->mR;
        if (b.kind == BlockKind::SectionBreak) {
            addFrag(i, 0, 0, y, 0);
            sect = b.sect;
            sectIdx = i;
            newPage();
            continue;
        }
        if (b.kind == BlockKind::PageBreak) {
            addFrag(i, 0, 0, y, 0);
            newPage();
            continue;
        }
        if (b.cell.in() && b.isText()) {
            // a table: consecutive blocks of one table id; rows never split across pages
            uint32_t tid = b.cell.table;
            int j = i;
            while (j < n && doc_->blocks[(size_t)j].cell.table == tid && doc_->blocks[(size_t)j].isText()) ++j;
            int cols = 1;
            for (int k = i; k < j; ++k) {
                const CellRef& c = doc_->blocks[(size_t)k].cell;
                cols = std::max(cols, (int)c.col + std::max(1, (int)c.span));
            }
            std::vector<float> colW((size_t)cols, 0);
            std::vector<bool> known((size_t)cols, false);
            for (int k = i; k < j; ++k) {
                const CellRef& c = doc_->blocks[(size_t)k].cell;
                if (c.span <= 1 && c.width > 0 && !known[c.col]) { colW[c.col] = tw(c.width); known[c.col] = true; }
            }
            float sum = 0;
            int unknown = 0;
            for (int c = 0; c < cols; ++c) { sum += colW[(size_t)c]; unknown += !known[(size_t)c]; }
            float rest = contentW - sum;
            if (unknown && rest >= 24.0f * unknown) {
                for (int c = 0; c < cols; ++c) if (!known[(size_t)c]) colW[(size_t)c] = rest / unknown;
            } else if (unknown) {
                for (auto& w : colW) w = contentW / cols;
            }
            sum = 0;
            for (float w : colW) sum += w;
            if (sum > contentW + 0.5f) for (auto& w : colW) w *= contentW / sum;
            std::vector<float> colX((size_t)cols + 1, 0);
            for (int c = 0; c < cols; ++c) colX[(size_t)c + 1] = colX[(size_t)c] + colW[(size_t)c];
            const float padX = 7.2f, padY = 2.5f;
            int k = i;
            while (k < j) {
                int row = doc_->blocks[(size_t)k].cell.row;
                int rEnd = k;
                while (rEnd < j && doc_->blocks[(size_t)rEnd].cell.row == row) ++rEnd;
                struct C { int b0, b1, col, span; int8_t vm; int64_t shade; const CellRef* ref; };
                std::vector<C> cs;
                for (int q = k; q < rEnd;) {
                    const CellRef& c = doc_->blocks[(size_t)q].cell;
                    int q2 = q;
                    while (q2 < rEnd && doc_->blocks[(size_t)q2].cell.col == c.col) ++q2;
                    cs.push_back({q, q2, std::min((int)c.col, cols - 1), std::max(1, (int)c.span), c.vmerge, c.shade, &c});
                    q = q2;
                }
                float rowH = 0;
                for (auto& c : cs) {
                    float cw = std::max(8.0f, colX[(size_t)std::min(cols, c.col + c.span)] - colX[(size_t)c.col] - 2 * padX);
                    float h = 0;
                    for (int q = c.b0; q < c.b1; ++q) {
                        ParaLayout& pl = cache_[doc_->blocks[(size_t)q].id];
                        if (pl.width != cw) { pl.width = cw; pl.version = 0; }
                        ParaLayout& L = layoutOf(q, g);
                        h += (q > c.b0 ? L.before : 0) + L.textH + (q + 1 < c.b1 ? L.after : 0);
                    }
                    if (c.vm != 2) rowH = std::max(rowH, h);
                }
                rowH = std::max(rowH + 2 * padY, 16.0f);
                P = &pages_.back();
                if (y + rowH > P->h - P->mB && y > P->mT + 0.5f) { newPage(); P = &pages_.back(); }
                for (auto& c : cs) {
                    float cx = colX[(size_t)c.col], cw = colX[(size_t)std::min(cols, c.col + c.span)] - cx;
                    P->cells.push_back({cx, y, cw, rowH, c.shade, c.vm == 2, {c.ref->bT, c.ref->bL, c.ref->bB, c.ref->bR}, c.ref->bColor,
                                        c.ref->table, c.ref->row, c.ref->col, (uint16_t)std::max(1, (int)c.ref->span)});
                    float cy = y + padY;
                    for (int q = c.b0; q < c.b1; ++q) {
                        ParaLayout& L = cache_[doc_->blocks[(size_t)q].id];
                        if (q > c.b0) cy += L.before;
                        P->frags.push_back({q, 0, (int)L.lineH.size(), cy, L.textH, cx + padX, cw - 2 * padX});
                        blockFrags_[(size_t)q].push_back({(int)pages_.size() - 1, (int)P->frags.size() - 1});
                        cy += L.textH + (q + 1 < c.b1 ? L.after : 0);
                    }
                }
                y += rowH;
                k = rEnd;
            }
            y += 8;
            i = j - 1;
            continue;
        }
        ParaLayout& pre = cache_[b.id];
        if (pre.width != contentW) { pre.width = contentW; pre.version = 0; }
        ParaLayout& L = layoutOf(i, g);
        float bottom = P->h - P->mB;
        if (b.kind == BlockKind::Separator) {
            if (y + L.fixedH > bottom && y > P->mT + 0.5f) { newPage(); P = &pages_.back(); }
            addFrag(i, 0, 0, y, L.fixedH);
            y += L.fixedH;
            continue;
        }
        if (L.pageBreakBefore && y > P->mT + 0.5f) { newPage(); P = &pages_.back(); bottom = P->h - P->mB; }
        // keep with next: the paragraph moves when it and the first lines of the next one do not fit
        if (L.keepNext && i + 1 < n && doc_->blocks[(size_t)i + 1].isText() && !doc_->blocks[(size_t)i + 1].cell.in() && y > P->mT + 0.5f) {
            ParaLayout& nx0 = cache_[doc_->blocks[(size_t)i + 1].id];
            if (nx0.width != contentW) { nx0.width = contentW; nx0.version = 0; }
            ParaLayout& NX = layoutOf(i + 1, g);
            float need = L.before + L.textH + L.after + NX.before;
            for (size_t k = 0; k < NX.lineH.size() && k < 2; ++k) need += NX.lineH[k];
            if (y + need > bottom && need < bottom - P->mT) { newPage(); P = &pages_.back(); bottom = P->h - P->mB; }
        }
        // keep lines together: a paragraph that fits on a page but not in the room left on this one moves whole
        if (L.keepLines && y > P->mT + 0.5f && y + L.before + L.textH > bottom + 0.01f && L.textH <= bottom - P->mT) {
            newPage();
            P = &pages_.back();
            bottom = P->h - P->mB;
        }
        bool atTop = y <= P->mT + 0.5f;
        y += atTop ? L.ruleT : L.before;
        int nl = (int)L.lineH.size();
        int line = 0;
        int minLines = std::max(1, profile_.widowLines);
        while (line < nl) {
            P = &pages_.back();
            bottom = P->h - P->mB;
            float avail = bottom - y;
            int k = line;
            float hs = 0;
            while (k < nl && hs + L.lineH[(size_t)k] <= avail + 0.01f) { hs += L.lineH[(size_t)k]; ++k; }
            int fit = k - line;
            if (fit == nl - line) {
                addFrag(i, line, nl, y, hs);
                y += hs;
                line = nl;
                break;
            }
            bool top = y <= P->mT + 0.5f;
            if (!top) {
                if (line == 0 && fit < std::min(minLines, nl)) { newPage(); continue; }   // orphan
                int rest = nl - (line + fit);
                if (rest < minLines && fit > minLines) fit -= (minLines - rest);           // widow
                if (fit <= 0) { newPage(); continue; }
            } else if (fit <= 0) {
                fit = 1;   // a line taller than the page
            }
            float h2 = 0;
            for (int q = line; q < line + fit; ++q) h2 += L.lineH[(size_t)q];
            addFrag(i, line, line + fit, y, h2);
            line += fit;
            newPage();
        }
        y += L.after;
    }
    docH_ = pages_.back().top + pages_.back().h + kPageGap;
    placeFloats();
    float mw = 0;
    for (auto& p : pages_) mw = std::max(mw, p.w);
    docW_ = mw + 2 * kPageGap;
}

void DocView::relayout(ui::Gfx& g) {
    if (g.generation() != devGen_) {
        devGen_ = g.generation();
        brushes_.clear();
        bitmaps_.clear();
        for (auto& [id, L] : cache_) L.version = 0;
    }
    if (laidRev_ == rev_) return;
    // drop layouts of blocks that no longer exist
    if (cache_.size() > doc_->blocks.size() * 2 + 64) {
        std::unordered_map<uint64_t, ParaLayout> keep;
        for (auto& b : doc_->blocks) {
            auto it = cache_.find(b.id);
            if (it != cache_.end()) keep.emplace(b.id, std::move(it->second));
        }
        cache_ = std::move(keep);
    }
    labels_ = listLabels(doc_->blocks);
    for (size_t i = 0; i < doc_->blocks.size(); ++i) {
        auto it = cache_.find(doc_->blocks[i].id);
        if (it != cache_.end() && it->second.label != labels_[i]) it->second.label = labels_[i];
    }
    paginate(g);
    laidRev_ = rev_;
}

// ---------------------------------------------------------------- geometry

float DocView::pageX(const Page& p) const {
    float vw = view_.w / zoom_;
    return std::max(kPageGap, (std::max(vw, docW_) - p.w) / 2);
}

bool DocView::caretRect(Pos p, float& x, float& y, float& h) {
    if (!doc_ || p.block < 0 || p.block >= (int)doc_->blocks.size() || (size_t)p.block >= blockFrags_.size()) return false;
    auto it = cache_.find(doc_->blocks[(size_t)p.block].id);
    if (it == cache_.end() || !it->second.layout || blockFrags_[(size_t)p.block].empty()) return false;
    ParaLayout& L = it->second;
    const Block& b = doc_->blocks[(size_t)p.block];
    UINT32 tp = L.lp(p.off);
    FLOAT cx = 0, cy = 0;
    DWRITE_HIT_TEST_METRICS m{};
    UINT32 len = L.lp(b.length());
    if (tp >= len && len > 0) L.layout->HitTestTextPosition(len - 1, TRUE, &cx, &cy, &m);
    else L.layout->HitTestTextPosition(tp, FALSE, &cx, &cy, &m);
    if (b.length() == 0 && L.pre == 0) cy = 0;
    // which fragment holds this line
    int line = 0;
    for (size_t k = 0; k < L.lineTop.size(); ++k)
        if (cy + 0.5f >= L.lineTop[k]) line = (int)k;
    for (auto& [pi, fi] : blockFrags_[(size_t)p.block]) {
        const Page& pg = pages_[(size_t)pi];
        const Frag& f = pg.frags[(size_t)fi];
        if (line >= f.line0 && line < std::max(f.line1, f.line0 + 1)) {
            float oy = f.y - L.lineTop[(size_t)f.line0];
            x = pageX(pg) + pg.mL + f.x + L.indentL + cx;
            y = pg.top + oy + cy;
            h = m.height > 0 ? m.height : L.lineH[(size_t)line];
            return true;
        }
    }
    return false;
}

Pos DocView::hit(float x, float y) {
    if (pages_.empty()) return docStart(*doc_);
    size_t pi = 0;
    for (size_t i = 0; i < pages_.size(); ++i) {
        if (y >= pages_[i].top - kPageGap / 2) pi = i;
    }
    const Page& pg = pages_[pi];
    float lx = x - pageX(pg), ly = y - pg.top;
    const Frag* best = nullptr;
    // inside a table cell: the paragraph of that cell nearest to the point
    for (auto& cb : pg.cells) {
        float cx = lx - pg.mL;
        if (cx < cb.x || cx >= cb.x + cb.w || ly < cb.y || ly >= cb.y + cb.h) continue;
        for (auto& f : pg.frags)
            if (f.w > 0 && f.x >= cb.x && f.x < cb.x + cb.w && f.y >= cb.y - 0.5f && f.y < cb.y + cb.h && (!best || ly >= f.y)) best = &f;
        break;
    }
    if (!best)
        for (auto& f : pg.frags) {
            if (!best) best = &f;
            if (ly >= f.y) best = &f;
            if (ly < f.y + f.h) break;
        }
    // A point between table rows, or below a table (arrow up from the paragraph under it), fell on the last
    // cell of the row whatever its column: the caret jumped to the wrong cell. Take the cell of the same row
    // under the point's x.
    if (best && best->w > 0) {
        const CellRef& row = doc_->blocks[(size_t)best->block].cell;
        float cx = lx - pg.mL;
        const Frag *col = nullptr, *first = nullptr;
        for (auto& f : pg.frags) {
            if (f.w <= 0 || cx < f.x || cx >= f.x + f.w) continue;
            const CellRef& fc = doc_->blocks[(size_t)f.block].cell;
            if (fc.table != row.table || fc.row != row.row) continue;
            if (!first) first = &f;
            if (ly >= f.y) col = &f;
        }
        if (!col) col = first;
        if (col) best = col;
    }
    if (!best) {
        // empty page: nearest text before it
        for (size_t k = pi + 1; k-- > 0;)
            if (!pages_[k].frags.empty()) return clampPos(*doc_, {pages_[k].frags.back().block, 1 << 30});
        return docStart(*doc_);
    }
    const Block& b = doc_->blocks[(size_t)best->block];
    if (!b.isText()) return clampPos(*doc_, {best->block + 1, 0});
    ParaLayout& L = cache_[b.id];
    if (!L.layout) return clampPos(*doc_, {best->block, 0});
    float oy = best->y - L.lineTop[(size_t)best->line0];
    float ty = std::clamp(ly, best->y, best->y + std::max(0.1f, best->h - 0.1f)) - oy;
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS m{};
    L.layout->HitTestPoint(lx - pg.mL - best->x - L.indentL, ty, &trailing, &inside, &m);
    int pos = (int)m.textPosition + (trailing ? (int)m.length : 0);
    pos = L.mp(pos);
    return clampPos(*doc_, {best->block, std::max(0, pos)});
}

Pos DocView::lineEdge(Pos p, bool end) {
    auto it = cache_.find(doc_->blocks[(size_t)p.block].id);
    if (it == cache_.end() || !it->second.layout) return p;
    ParaLayout& L = it->second;
    const Block& b = doc_->blocks[(size_t)p.block];
    int tp = (int)L.lp(p.off);
    size_t line = 0;
    for (size_t k = 0; k < L.lineStart.size(); ++k)
        if ((int)L.lineStart[k] <= tp) line = k;
    // a caret at the start of a wrapped line belongs to that line
    int s = L.mp((int)L.lineStart[line]);
    if (!end) return {p.block, std::max(0, s)};
    int e = L.mp((int)(L.lineStart[line] + L.lineLen[line]));
    bool last = line + 1 == L.lineStart.size();
    if (!last && e > 0 && e <= b.length()) {
        char16_t c = b.text[(size_t)e - 1];
        if (c == u' ' || c == u'\t' || c == kLineBreak) --e;
    }
    return clampPos(*doc_, {p.block, std::min(e, b.length())});
}

Pos DocView::vertical(Pos p, int dir, float& keepX) {
    float x, y, h;
    if (!caretRect(p, x, y, h)) {
        // no geometry for the caret (not laid out yet): still move, to the paragraph above or below
        int i = p.block + dir;
        while (i >= 0 && i < (int)doc_->blocks.size() && !doc_->blocks[(size_t)i].isText()) i += dir;
        if (i < 0) return docStart(*doc_);
        if (i >= (int)doc_->blocks.size()) return docEnd(*doc_);
        return clampPos(*doc_, {i, std::min(p.off, doc_->blocks[(size_t)i].length())});
    }
    if (keepX < 0) keepX = x;
    float ty = dir > 0 ? y + h + 0.5f : y - 0.5f;
    // jump over the gap between pages
    for (size_t i = 0; i < pages_.size(); ++i) {
        const Page& pg = pages_[i];
        float contentTop = pg.top + pg.mT, contentBottom = pg.top + pg.h - pg.mB;
        if (dir > 0 && ty > contentBottom && i + 1 < pages_.size() && ty < pages_[i + 1].top + pages_[i + 1].mT) {
            ty = pages_[i + 1].top + pages_[i + 1].mT + 0.5f;
            break;
        }
        if (dir < 0 && ty < contentTop && i > 0 && ty > pages_[i - 1].top + pages_[i - 1].h - pages_[i - 1].mB) {
            ty = pages_[i - 1].top + pages_[i - 1].h - pages_[i - 1].mB - 0.5f;
            break;
        }
    }
    // Step further until the point lands on another line. Space after or before a paragraph (every
    // imported document has it) puts the first probe into the gap, hit() then answers with the same line,
    // and the caret used to fly to the start or end of the document instead of the next line.
    for (int guard = 0; guard < 4000; ++guard) {
        Pos q = hit(keepX, ty);
        if (!(q == p)) {
            float qx, qy, qh;
            if (!caretRect(q, qx, qy, qh) || std::fabs(qy - y) > 0.5f) return q;
        }
        ty += dir * 2.0f;
        if (ty < 0 || ty > docH_) break;
        // across the gap between pages in one step
        for (size_t i = 0; i + 1 < pages_.size(); ++i) {
            const Page& a = pages_[i];
            const Page& b2 = pages_[i + 1];
            if (dir > 0 && ty > a.top + a.h - a.mB && ty < b2.top + b2.mT) { ty = b2.top + b2.mT + 0.5f; break; }
            if (dir < 0 && ty < b2.top + b2.mT && ty > a.top + a.h - a.mB) { ty = a.top + a.h - a.mB - 0.5f; break; }
        }
    }
    // first or last line of the document
    return dir > 0 ? docEnd(*doc_) : docStart(*doc_);
}

int DocView::currentPage() const {
    if (!doc_ || (size_t)sel.focus.block >= blockFrags_.size() || blockFrags_[(size_t)sel.focus.block].empty()) return 1;
    return blockFrags_[(size_t)sel.focus.block].front().first + 1;
}

// ---------------------------------------------------------------- edits

void DocView::apply(Change ch, bool record) {
    if (ch.empty()) return;
    // Changes without text (pictures and facsimiles, section, properties) carry no selection of their
    // own: the default one is the start of the document, and moving or resizing a facsimile threw the
    // caret and the view to page 1 every time. They keep the caret and the view where they are.
    bool textChange = false, floatsOnly = true;
    for (auto& op : ch.ops) {
        if (op.kind == Op::Replace) textChange = true;
        if (op.kind != Op::SetFloats) floatsOnly = false;
    }
    if (!textChange) ch.before = ch.after = sel;
    // A change that leaves the selection as it was, or works on selected text and keeps it selected (font,
    // size, colour, alignment, cleanup, lists; Ctrl+A included), keeps the view where it is: the focus of
    // a whole-document selection is its very end, and scrolling to it threw the reader to the last page.
    // Its undo brings back that same selection rather than a caret at the start of the range.
    bool keepView = ch.after == sel || (!sel.empty() && !ch.after.empty() && ch.after.start().block == sel.start().block);
    if (keepView) {
        if (textChange) ch.before = sel;
        anchorView();
    }
    sel = ch.after;
    hasPending = false;
    keepX_ = -1;
    if (onChange) onChange(ch);
    if (record && hist_) hist_->record(std::move(ch), nowSec());
    rev_++;
    scrollToCaret_ = !floatsOnly && !keepView;
    caretSince_ = nowSec();
}

// Remembers the first block that starts in view and how far below the top of the view it is; the next
// frame puts it back there after the relayout, so text that grows or shrinks above does not move the view.
void DocView::anchorView() {
    anchorBlock_ = -1;
    for (size_t i = 0; i < blockFrags_.size(); ++i) {
        if (blockFrags_[i].empty()) continue;
        auto [pi, fi] = blockFrags_[i].front();
        if ((size_t)pi >= pages_.size() || (size_t)fi >= pages_[(size_t)pi].frags.size()) continue;
        float y = pages_[(size_t)pi].top + pages_[(size_t)pi].frags[(size_t)fi].y;
        if (y + 0.5f >= scrollTarget_) {
            anchorBlock_ = (int)i;
            anchorId_ = i < laidIds_.size() ? laidIds_[i] : 0;   // the edit already changed doc_, not the layout
            anchorY_ = y;
            return;
        }
    }
}

bool DocView::blockTop(int b, float& y) const {
    if (b < 0 || (size_t)b >= blockFrags_.size() || blockFrags_[(size_t)b].empty()) return false;
    auto [pi, fi] = blockFrags_[(size_t)b].front();
    if ((size_t)pi >= pages_.size() || (size_t)fi >= pages_[(size_t)pi].frags.size()) return false;
    y = pages_[(size_t)pi].top + pages_[(size_t)pi].frags[(size_t)fi].y;
    return true;
}

void DocView::undo() {
    Change applied;
    Sel was = sel;
    anchorView();
    if (hist_ && hist_->undo(*doc_, sel, &applied)) {
        sel = Sel(clampPos(*doc_, sel.anchor), clampPos(*doc_, sel.focus));
        if (onChange) onChange(applied);
        rev_++;
        bool floatsOnly = !applied.ops.empty();
        for (auto& op : applied.ops) floatsOnly = floatsOnly && op.kind == Op::SetFloats;
        undoScroll(was, floatsOnly);
    } else anchorBlock_ = -1;
}

// After undo or redo: the same selection keeps the view (anchored); a selection that is still partly in
// view does not pull the view to its far end; anything else scrolls to the caret as usual.
void DocView::undoScroll(const Sel& was, bool floatsOnly) {
    if (floatsOnly || sel == was) { scrollToCaret_ = false; return; }
    anchorBlock_ = -1;
    scrollToCaret_ = true;
    softScroll_ = true;
}

void DocView::redo() {
    Change applied;
    Sel was = sel;
    anchorView();
    if (hist_ && hist_->redo(*doc_, sel, &applied)) {
        sel = Sel(clampPos(*doc_, sel.anchor), clampPos(*doc_, sel.focus));
        if (onChange) onChange(applied);
        rev_++;
        bool floatsOnly = !applied.ops.empty();
        for (auto& op : applied.ops) floatsOnly = floatsOnly && op.kind == Op::SetFloats;
        undoScroll(was, floatsOnly);
    } else anchorBlock_ = -1;
}

void DocView::typeText(const Text& t) {
    if (t.empty()) return;
    apply(editInsertText(*doc_, sel, t, hasPending ? &pending : nullptr, &profile_));
}

void DocView::copy() {
    if (sel.empty()) return;
    std::vector<Block> blocks = selectedBlocks(*doc_, sel);
    std::string html, rtf;
    if (clipboardFormats) clipboardFormats(blocks, doc_->media, html, rtf);
    clipboardSetAll(nullptr, wideOf(selectedText(*doc_, sel)), blocksToJson(blocks, &doc_->media), html, rtf);
}

void DocView::cut() {
    if (sel.empty()) return;
    copy();
    apply(editDelete(*doc_, sel, -1, false, &profile_));
}

void DocView::pasteBlocks(std::vector<Block> blocks, const std::map<uint64_t, Media>* media) {
    if (blocks.empty()) return;
    // pictures of the fragment join this document under ids of its own
    if (media && !media->empty()) {
        std::map<uint64_t, uint64_t> remap;
        for (auto& [id, m] : *media) {
            uint64_t nid = doc_->addMedia(m);
            remap[id] = nid;
            if (onMedia) onMedia(doc_->media[nid]);
        }
        for (auto& b : blocks)
            for (auto& r : b.runs)
                if (r.fmt.img) {
                    auto it = remap.find(r.fmt.img);
                    r.fmt.img = it == remap.end() ? 0 : it->second;
                }
    }
    // a picture whose data did not come along becomes nothing rather than an empty box
    for (auto& b : blocks) {
        bool bad = false;
        for (auto& r : b.runs) if (r.fmt.img && !doc_->media.count(r.fmt.img)) bad = true;
        if (!bad) continue;
        int acc = 0;
        for (size_t k = 0; k < b.runs.size(); ++k) {
            Run& r = b.runs[k];
            if (r.fmt.img && !doc_->media.count(r.fmt.img)) {
                eraseText(b, acc, acc + r.len);
                k = (size_t)-1;
                acc = 0;
                continue;
            }
            acc += r.len;
        }
    }
    const Block* at = caretBlock();
    if (at && at->cell.in()) {
        // pasted into a cell: everything becomes paragraphs of this cell (no tables inside tables)
        CellRef c = at->cell;
        std::vector<Block> keep;
        for (auto& b : blocks) if (b.isText()) { b.cell = c; keep.push_back(std::move(b)); }
        if (keep.empty()) return;
        blocks = std::move(keep);
    } else {
        // a copied table gets fresh table ids so it never fuses with a table next to it
        uint32_t next = 1;
        for (auto& b : doc_->blocks) next = std::max(next, b.cell.table + 1);
        std::map<uint32_t, uint32_t> remap;
        for (auto& b : blocks) {
            if (!b.cell.in()) continue;
            auto it = remap.find(b.cell.table);
            if (it == remap.end()) it = remap.emplace(b.cell.table, next++).first;
            b.cell.table = it->second;
        }
    }
    apply(editPaste(*doc_, sel, std::move(blocks), &profile_));
}

void DocView::paste(bool plain) {
    if (!plain) {
        std::string frag = clipboardBytes(nullptr, RegisterClipboardFormatW(L"Scrolls.Fragment"));
        std::vector<Block> blocks;
        std::map<uint64_t, Media> media;
        if (!frag.empty() && blocksFromJson(frag, blocks, &media) && !blocks.empty()) { pasteBlocks(std::move(blocks), &media); return; }
        // best format another program offers (ADR-0009): HTML, RTF, a picture, then text
        if (clipboardToDoc) {
            for (const wchar_t* name : {L"HTML Format", L"Rich Text Format"}) {
                std::string raw = clipboardBytes(nullptr, RegisterClipboardFormatW(name));
                if (raw.empty()) continue;
                Document hd = clipboardToDoc(name, raw);
                bool any = false;
                for (auto& b : hd.blocks) if (!b.isText() || b.length() > 0) { any = true; break; }
                if (any) { pasteBlocks(std::move(hd.blocks), &hd.media); return; }
            }
        }
        if (clipboardHasImage() && !IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            Bytes png;
            Media m;
            if (clipboardImage(nullptr, png) && toMedia(png, m)) { insertImage(m); return; }
        }
    }
    std::wstring t = clipboardText(nullptr);
    if (!t.empty()) {
        // plain paste takes the format at the caret
        CharFmt f = caretFormat();
        apply(editInsertText(*doc_, sel, textOfWide(t), &f, &profile_));
    }
}

void DocView::selectAll() { setSelection(Sel(docStart(*doc_), docEnd(*doc_)), false); }

void DocView::setSelection(Sel s, bool scroll) {
    sel = Sel(clampPos(*doc_, s.anchor), clampPos(*doc_, s.focus));
    hasPending = false;
    keepX_ = -1;
    if (scroll) scrollToCaret_ = true;
    softScroll_ = false;
    caretSince_ = nowSec();
    if (hist_) hist_->breakMerge();
}

CharFmt DocView::caretFormat() const {
    if (hasPending) return pending;
    Pos p = clampPos(*doc_, sel.empty() ? sel.focus : sel.start());
    const Block& b = doc_->blocks[(size_t)p.block];
    if (!sel.empty()) {
        // the format of the first selected character
        int q = std::min(p.off, std::max(0, b.length() - 1));
        int acc = 0;
        for (auto& r : b.runs) { if (q < acc + r.len) return r.fmt; acc += r.len; }
    }
    return typingFmtAt(*doc_, p);
}

ResolvedChar DocView::caretResolved() const {
    const Block* b = caretBlock();
    return resolveChar(profile_, b ? b->style : StyleId::Normal, caretFormat());
}

const Block* DocView::caretBlock() const {
    if (!doc_ || doc_->blocks.empty()) return nullptr;
    Pos p = clampPos(*doc_, sel.focus);
    return &doc_->blocks[(size_t)p.block];
}

void DocView::toggleChar(int8_t CharFmt::*field) {
    bool all;
    if (sel.empty()) {
        CharFmt f = caretFormat();
        ResolvedChar rc = resolveChar(profile_, caretBlock()->style, f);
        bool cur = field == &CharFmt::bold ? rc.bold : field == &CharFmt::italic ? rc.italic
                 : field == &CharFmt::underline ? rc.underline : rc.strike;
        pending = f;
        pending.*field = cur ? 0 : 1;
        hasPending = true;
        return;
    }
    all = true;
    Pos a = clampPos(*doc_, sel.start()), e = clampPos(*doc_, sel.end());
    for (int i = a.block; i <= e.block && all; ++i) {
        const Block& b = doc_->blocks[(size_t)i];
        if (!b.isText()) continue;
        int lo = i == a.block ? a.off : 0, hi = i == e.block ? e.off : b.length();
        int acc = 0;
        for (auto& r : b.runs) {
            int rs = acc, re = acc + r.len;
            acc = re;
            if (re <= lo || rs >= hi) continue;
            ResolvedChar rc = resolveChar(profile_, b.style, r.fmt);
            bool v = field == &CharFmt::bold ? rc.bold : field == &CharFmt::italic ? rc.italic
                   : field == &CharFmt::underline ? rc.underline : rc.strike;
            if (!v) { all = false; break; }
        }
    }
    int8_t nv = all ? 0 : 1;
    apply(editCharFmt(*doc_, sel, [&](CharFmt& f) { f.*field = nv; }));
}

void DocView::setCharFmt(const std::function<void(CharFmt&)>& fn) {
    if (sel.empty()) {
        pending = caretFormat();
        fn(pending);
        hasPending = true;
        return;
    }
    apply(editCharFmt(*doc_, sel, fn));
}

void DocView::clearCharFormatting() {
    if (sel.empty()) { pending = {}; hasPending = true; return; }
    apply(editCharFmt(*doc_, sel, [](CharFmt& f) { std::string link = f.link; f = {}; f.link = link; }));
}

void DocView::setStyle(StyleId s) {
    apply(editParagraphs(*doc_, sel, [&](Block& b) {
        b.style = s;
        // Imported files carry the font, size and spacing of their own Normal on every paragraph. When the
        // whole paragraph has the same font or size, that is the old style's look, not emphasis: the new
        // style replaces it, otherwise picking "Heading 2" on such a paragraph changed nothing visible.
        bool sameFont = !b.runs.empty(), sameSize = !b.runs.empty(), sameBold = !b.runs.empty();
        const CharFmt& f0 = b.runs.empty() ? CharFmt{} : b.runs.front().fmt;
        for (auto& r : b.runs) {
            sameFont = sameFont && !r.fmt.font.empty() && r.fmt.font == f0.font;
            sameSize = sameSize && r.fmt.size > 0 && r.fmt.size == f0.size;
            sameBold = sameBold && r.fmt.bold >= 0 && r.fmt.bold == f0.bold;
        }
        for (auto& r : b.runs) {
            if (sameFont) r.fmt.font.clear();
            if (sameSize) r.fmt.size = 0;
            if (sameBold) r.fmt.bold = -1;
        }
        normalizeRuns(b);
        if (!b.cell.in()) { b.pf.spaceBefore = kUnset; b.pf.spaceAfter = kUnset; b.pf.lineSpacing = kUnset; }
    }));
}
void DocView::setAlign(Align a) { apply(editParagraphs(*doc_, sel, [&](Block& b) { b.pf.align = a; })); }
void DocView::setLineSpacing(int percent) { apply(editParagraphs(*doc_, sel, [&](Block& b) { b.pf.lineSpacing = percent; })); }
void DocView::setParaFmt(const std::function<void(Block&)>& fn) { apply(editParagraphs(*doc_, sel, fn)); }

void DocView::toggleList(ListKind k) {
    Pos a = clampPos(*doc_, sel.start());
    const Block& first = doc_->blocks[(size_t)a.block];
    bool off = first.list.kind == k;
    // continue the list above when it has the same kind
    uint32_t id = 0;
    if (!off && a.block > 0 && doc_->blocks[(size_t)a.block - 1].list.kind == k) id = doc_->blocks[(size_t)a.block - 1].list.id;
    if (!id) {
        uint32_t mx = 0;
        for (auto& b : doc_->blocks) mx = std::max(mx, b.list.id);
        id = mx + 1;
    }
    apply(editParagraphs(*doc_, sel, [&](Block& b) {
        if (off) {
            // the indent came with the list (imported files carry it as paragraph indent): it goes too
            if (b.list.kind != ListKind::None) { b.pf.indentL = kUnset; b.pf.firstLine = kUnset; }
            b.list = {};
        } else {
            b.list.kind = k; b.list.id = id; b.list.start = 1;
        }
    }));
}

void DocView::indent(int delta) {
    apply(editParagraphs(*doc_, sel, [&](Block& b) {
        if (b.list.kind != ListKind::None) {
            int lv = std::clamp((int)b.list.level + delta, 0, 8);
            // an explicit indent (imported lists) moves with the level, otherwise Tab would change nothing
            if (b.pf.indentL != kUnset && lv != b.list.level)
                b.pf.indentL = std::max(0, b.pf.indentL + (lv - (int)b.list.level) * profile_.listIndent);
            b.list.level = (uint8_t)lv;
        } else {
            int cur = b.pf.indentL == kUnset ? 0 : b.pf.indentL;
            int nv = std::max(0, cur + delta * 567);   // 1 cm steps
            b.pf.indentL = nv ? nv : kUnset;
        }
    }));
}

void DocView::insertBlock(BlockKind k) { apply(editInsertBlock(*doc_, sel, k, &profile_)); }

void DocView::moveCaret(Pos p, bool extend) {
    p = clampPos(*doc_, p);
    if (extend) sel.focus = p;
    else sel = Sel(p);
    hasPending = false;
    scrollToCaret_ = true;
    softScroll_ = false;
    caretSince_ = nowSec();
    if (hist_) hist_->breakMerge();
}

bool DocView::wantsContextMenu(float& x, float& y) {
    if (!ctxMenu_) return false;
    ctxMenu_ = false;
    x = ctxX_;
    y = ctxY_;
    return true;
}

// ---------------------------------------------------------------- input

void DocView::handleMouse(ui::Ctx& c, const Rect& r) {
    auto& in = c.in;
    bool over = c.mouseOver(r);
    Rect bar{r.r() - 12, r.y, 12, r.h};
    float viewH = r.h / zoom_;
    float maxScroll = std::max(0.0f, docH_ - viewH);
    // scrollbar
    if (maxScroll > 0) {
        float thumbH = std::max(30.0f, r.h * viewH / docH_);
        float thumbY = r.y + (r.h - thumbH) * (scrollY_ / maxScroll);
        Rect thumb{bar.x + 3, thumbY, 6, thumbH};
        bool onBar = bar.contains(in.mx, in.my) && c.interactive();
        if (onBar && in.pressed) {
            scrollDrag_ = true;
            scrollDragOff_ = thumb.contains(in.mx, in.my) ? in.my - thumbY : thumbH / 2;
            c.consumeMouse();
        }
        if (scrollDrag_) {
            if (!in.down) scrollDrag_ = false;
            else {
                float t = std::clamp((in.my - scrollDragOff_ - r.y) / std::max(1.0f, r.h - thumbH), 0.0f, 1.0f);
                scrollY_ = scrollTarget_ = t * maxScroll;
                c.repaint = true;
            }
        }
        float a = c.anim(ui::makeId("docview-bar", (ui::Id)(uintptr_t)this), (onBar || scrollDrag_) ? 1.0f : 0.35f, 16);
        c.g.fillRound(thumb, 3, ui::theme::snow3.withAlpha(0.35f + 0.4f * a));
    }
    if (over && in.wheel != 0 && c.interactive()) {
        if (in.ctrl) {
            float before = zoom_;
            setZoom(zoom_ * (in.wheel > 0 ? 1.1f : 1 / 1.1f));
            scrollToCaret_ = false;
            // keep the point under the mouse in place
            float docY = scrollY_ + (in.my - r.y) / before;
            scrollY_ = scrollTarget_ = docY - (in.my - r.y) / zoom_;
        } else {
            scrollTarget_ = std::clamp(scrollTarget_ - in.wheel / 120.0f * 72.0f / zoom_, 0.0f, maxScroll);
            scrollToCaret_ = false;
        }
        in.wheel = 0;
    }
    if (over && !bar.contains(in.mx, in.my) && c.interactive() && !readOnly) c.cursor = ui::Cursor::IBeam;
    auto toDoc = [&](float sx, float sy, float& dx, float& dy) {
        dx = (sx - r.x) / zoom_;
        dy = scrollY_ + (sy - r.y) / zoom_;
    };
    if (floatMouse(c, r)) return;
    if (readOnly) {
        // no caret and no text selection in a PDF; a right click offers nothing but the picture menu
        if (in.pressed && over) c.consumeMouse();
        if (in.rpressed && over) in.rpressed = false;
        return;
    }
    // the top and bottom margins hold the header and footer: a double click there opens their editor
    if (over && !bar.contains(in.mx, in.my) && c.interactive()) {
        float dx, dy;
        toDoc(in.mx, in.my, dx, dy);
        for (size_t pi = 0; pi < pages_.size(); ++pi) {
            const Page& pg = pages_[pi];
            float px = dx - pageX(pg), py = dy - pg.top;
            if (px < 0 || px > pg.w || py < 0 || py > pg.h) continue;
            bool top = py < pg.mT, bottom = py > pg.h - pg.mB;
            if (!top && !bottom) break;
            c.cursor = ui::Cursor::Hand;
            float sx = r.x + (pageX(pg) - 0) * zoom_, sy = r.y + (pg.top - scrollY_) * zoom_;
            ui::Rect zone = top ? ui::Rect{sx, sy, pg.w * zoom_, pg.mT * zoom_} : ui::Rect{sx, sy + (pg.h - pg.mB) * zoom_, pg.w * zoom_, pg.mB * zoom_};
            if (!hfTipHeader.empty()) c.tooltip(zone, top ? hfTipHeader : hfTipFooter);
            if (in.pressed) {
                double t = nowSec();
                if (t - lastMarginClick_ < 0.45 && std::fabs(in.mx - lastMarginX_) < 6 && std::fabs(in.my - lastMarginY_) < 6) {
                    hfReq_ = true;
                    hfHeader_ = top;
                    hfSect_ = pg.sectBlock;
                    lastMarginClick_ = 0;
                    c.consumeMouse();
                } else {
                    // the first click still places the caret as usual
                    lastMarginClick_ = t;
                    lastMarginX_ = in.mx;
                    lastMarginY_ = in.my;
                }
            }
            break;
        }
    }
    if (over && in.pressed && !bar.contains(in.mx, in.my) && c.interactive()) {
        float dx, dy;
        toDoc(in.mx, in.my, dx, dy);
        Pos p = hit(dx, dy);
        double t = nowSec();
        if (t - lastClick_ < 0.45 && std::fabs(in.mx - lastClickX_) < 5 && std::fabs(in.my - lastClickY_) < 5) clicks_++;
        else clicks_ = 1;
        lastClick_ = t;
        lastClickX_ = in.mx;
        lastClickY_ = in.my;
        const Block& b = doc_->blocks[(size_t)p.block];
        bool onRule = false;
        if (clicks_ == 2 && b.isText() && (b.pf.ruleTop.on() || b.pf.ruleBottom.on())) {
            // below the last line or above the first one: that is where the paragraph's line is
            float cx, cy, chh;
            if (b.pf.ruleBottom.on() && caretRect({p.block, b.length()}, cx, cy, chh) && dy > cy + chh) onRule = true;
            if (b.pf.ruleTop.on() && caretRect({p.block, 0}, cx, cy, chh) && dy < cy) onRule = true;
        }
        if (onRule) {
            setSelection(Sel(p), false);
            ruleReq_ = true;
        } else if (clicks_ == 2 && b.isText()) {
            int s = wordStart(b.text, p.off), e = wordEnd(b.text, p.off);
            if (s == e) e = nextCluster(b.text, p.off);
            setSelection(Sel({p.block, s}, {p.block, e}), false);
        } else if (clicks_ >= 3 && b.isText()) {
            setSelection(Sel({p.block, 0}, {p.block, b.length()}), false);
        } else {
            moveCaret(p, in.shift);
            dragging_ = true;
        }
        c.focus = 0;
        c.consumeMouse();
    }
    if (dragging_) {
        if (!in.down) dragging_ = false;
        else {
            float dx, dy;
            toDoc(in.mx, in.my, dx, dy);
            Pos p = hit(dx, dy);
            if (!(p == sel.focus)) { sel.focus = p; caretSince_ = nowSec(); }
            // auto scroll at the edges
            if (in.my < r.y + 10) scrollTarget_ = std::max(0.0f, scrollTarget_ - 12 / zoom_);
            if (in.my > r.b() - 10) scrollTarget_ = std::min(maxScroll, scrollTarget_ + 12 / zoom_);
            c.repaint = true;
        }
    }
    if (over && in.rpressed && c.interactive()) {
        float dx, dy;
        toDoc(in.mx, in.my, dx, dy);
        Pos p = hit(dx, dy);
        bool inside = !sel.empty() && sel.start() <= p && p <= sel.end();
        if (!inside) moveCaret(p, false);
        ctxMenu_ = true;
        ctxX_ = in.mx;
        ctxY_ = in.my;
        in.rpressed = false;
    }
}

void DocView::handleKeys(ui::Ctx& c) {
    if (floatKeys(c)) return;
    auto& in = c.in;
    if (readOnly) {
        // only scrolling keys; the text of a PDF is not ours to change
        for (unsigned k : in.keys) {
            if (k == VK_NEXT || k == VK_PRIOR) scrollTarget_ += (k == VK_NEXT ? 1 : -1) * view_.h / zoom_ * 0.9f;
            else if (k == VK_HOME && in.ctrl) scrollTarget_ = 0;
            else if (k == VK_END && in.ctrl) scrollTarget_ = docH_;
        }
        in.keys.clear();
        in.chars.clear();
        return;
    }
    bool ctrl = in.ctrl, shift = in.shift, alt = in.alt;
    bool altGr = (GetKeyState(VK_RMENU) & 0x8000) != 0;
    std::vector<unsigned> rest;
    for (unsigned k : in.keys) {
        bool used = true;
        switch (k) {
            case VK_LEFT: moveCaret(!shift && !sel.empty() ? sel.start() : prevPos(*doc_, sel.focus, ctrl), shift); keepX_ = -1; break;
            case VK_RIGHT: moveCaret(!shift && !sel.empty() ? sel.end() : nextPos(*doc_, sel.focus, ctrl), shift); keepX_ = -1; break;
            case VK_UP: {
                relayout(c.g);   // the layout of text typed in this frame
                float kx = keepX_;
                Pos p = vertical(sel.focus, -1, kx);
                moveCaret(p, shift);
                keepX_ = kx;
                break;
            }
            case VK_DOWN: {
                relayout(c.g);
                float kx = keepX_;
                Pos p = vertical(sel.focus, 1, kx);
                moveCaret(p, shift);
                keepX_ = kx;
                break;
            }
            case VK_HOME: moveCaret(ctrl ? docStart(*doc_) : lineEdge(sel.focus, false), shift); keepX_ = -1; break;
            case VK_END: moveCaret(ctrl ? docEnd(*doc_) : lineEdge(sel.focus, true), shift); keepX_ = -1; break;
            case VK_PRIOR:
            case VK_NEXT: {
                float x, y, h;
                if (caretRect(sel.focus, x, y, h)) {
                    float page = view_.h / zoom_ * 0.9f;
                    float ny = k == VK_PRIOR ? y - page : y + page;
                    moveCaret(hit(x, ny), shift);
                    scrollTarget_ += k == VK_PRIOR ? -page : page;
                }
                break;
            }
            case VK_BACK: apply(editDelete(*doc_, sel, -1, ctrl, &profile_)); break;
            case VK_DELETE:
                if (shift && !sel.empty()) cut();
                else apply(editDelete(*doc_, sel, 1, ctrl, &profile_));
                break;
            case VK_RETURN:
                if (ctrl) insertBlock(BlockKind::PageBreak);
                else if (shift) typeText(Text(1, kLineBreak));
                else apply(editSplitParagraph(*doc_, sel, &profile_));
                break;
            case VK_TAB: {
                if (inTable() && !ctrl) { nextCell(shift ? -1 : 1); break; }
                const Block* b = caretBlock();
                bool listItem = b && b->list.kind != ListKind::None;
                Pos a = clampPos(*doc_, sel.start()), e = clampPos(*doc_, sel.end());
                if (listItem && (sel.focus.off == 0 || a.block != e.block)) indent(shift ? -1 : 1);
                else if (!shift) typeText(u"\t");
                break;
            }
            case VK_INSERT:
                if (shift) paste(false);
                else if (ctrl) copy();
                else used = false;
                break;
            default: used = false;
        }
        if (!used && ctrl && !(alt && altGr)) {
            used = true;
            switch (k) {
                case 'A': selectAll(); break;
                case 'C': copy(); break;
                case 'X': cut(); break;
                case 'V': paste(shift); break;
                case 'Z': shift ? redo() : undo(); break;
                case 'Y': redo(); break;
                case 'B': if (!alt) toggleChar(&CharFmt::bold); else used = false; break;
                case 'I': if (!alt) toggleChar(&CharFmt::italic); else used = false; break;
                case 'U': if (!alt) toggleChar(&CharFmt::underline); else used = false; break;
                case '5': if (shift) toggleChar(&CharFmt::strike); else if (!alt) setLineSpacing(150); else used = false; break;
                case 'L': if (!alt && !shift) setAlign(Align::Left); else used = false; break;
                case 'E': if (!alt && !shift) setAlign(Align::Center); else used = false; break;
                case 'R': if (!alt && !shift) setAlign(Align::Right); else used = false; break;
                case 'J': if (!alt && !shift) setAlign(Align::Justify); else used = false; break;
                // line spacing as in Word: Ctrl+1 single, Ctrl+5 one and a half, Ctrl+2 double
                case '1': if (alt && !altGr) setStyle(StyleId::H1); else if (!alt && !shift) setLineSpacing(100); else used = false; break;
                case '2': if (alt && !altGr) setStyle(StyleId::H2); else if (!alt && !shift) setLineSpacing(200); else used = false; break;
                case '3': if (alt && !altGr) setStyle(StyleId::H3); else used = false; break;
                case 'N': if (shift && !alt) setStyle(StyleId::Normal); else used = false; break;
                // Ctrl+Shift+Space: a space that keeps the two words on one line
                case VK_SPACE: if (!alt && !shift) clearCharFormatting(); else if (shift && !alt) typeText(u"\u00A0"); else used = false; break;
                case '0': if (!alt && !shift) setZoom(1.0f); else used = false; break;
                case VK_OEM_PLUS: setZoom(zoom_ * 1.1f); break;
                // Ctrl+Shift+minus: a hyphen that never breaks; Ctrl+Alt+minus: a place where the word may break
                case VK_OEM_MINUS:
                    if (shift && !alt) typeText(u"\u2011");
                    else if (alt && !altGr && !shift) typeText(u"\u00AD");
                    else if (!alt && !shift) setZoom(zoom_ / 1.1f);
                    else used = false;
                    break;
                default: used = false;
            }
        }
        if (!used) rest.push_back(k);
    }
    in.keys = rest;
    if (!in.chars.empty()) {
        Text t;
        for (wchar_t ch : in.chars)
            if (ch >= 32 && ch != 127) t += (char16_t)ch;
        in.chars.clear();
        if (!t.empty() && !(ctrl && !alt)) typeText(t);
    }
}

void DocView::imePosition(ui::Ctx& c) {
    if (!c.hwnd) return;
    float x, y, h;
    if (!caretRect(sel.focus, x, y, h)) return;
    float s = c.g.scale();
    float sx = (view_.x + x * zoom_) * s, sy = (view_.y + (y - scrollY_) * zoom_) * s;
    HIMC imc = ImmGetContext(c.hwnd);
    if (!imc) return;
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = {(LONG)sx, (LONG)sy};
    ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand{};
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos = {(LONG)sx, (LONG)(sy + h * zoom_ * s)};
    ImmSetCandidateWindow(imc, &cand);
    ImmReleaseContext(c.hwnd, imc);
}

// ---------------------------------------------------------------- frame

void DocView::frame(ui::Ctx& c, const Rect& r, bool keyboard) {
    if (!doc_) return;
    view_ = r;
    focused_ = keyboard;
    ui::Gfx& g = c.g;
    if (!fonts().factory()) return;
    if (keyboard) {
        uint64_t before = rev_;
        Sel s0 = sel;
        handleKeys(c);
        if (rev_ != before || !(s0 == sel)) c.repaint = true;
    }
    relayout(g);
    if (fitWidth_ && docW_ > 0) {
        float mw = docW_ - 2 * kPageGap;
        zoom_ = std::clamp((r.w - 48) / std::max(1.0f, mw), 0.5f, 3.0f);
    }
    railLayout(r);
    bool onRail = railInput(c);
    handleMouse(c, r);
    if (onRail) c.cursor = ui::Cursor::Hand;
    float viewH = r.h / zoom_;
    float maxScroll = std::max(0.0f, docH_ - viewH);
    if (anchorBlock_ >= 0) {
        // by id first: cleanup drops empty paragraphs above, which moves every index after them
        for (size_t i = 0; anchorId_ && i < doc_->blocks.size(); ++i)
            if (doc_->blocks[i].id == anchorId_) { anchorBlock_ = (int)i; break; }
        float y;
        if (blockTop(anchorBlock_, y)) { scrollY_ += y - anchorY_; scrollTarget_ += y - anchorY_; }
        anchorBlock_ = -1;
    }
    if (scrollToCaret_ && softScroll_ && !sel.empty()) {
        // a selection still partly in view (Ctrl+A, then a tab switch) does not pull the view to its end
        float x, y0, y1, h0, h1;
        if (caretRect(sel.start(), x, y0, h0) && caretRect(sel.end(), x, y1, h1) &&
            y1 + h1 > scrollTarget_ && y0 < scrollTarget_ + viewH)
            scrollToCaret_ = false;
    }
    softScroll_ = false;
    if (scrollToCaret_) {
        float x, y, h;
        if (caretRect(sel.focus, x, y, h)) {
            float margin = 40 / zoom_;
            if (y < scrollTarget_ + margin) scrollTarget_ = y - margin;
            if (y + h > scrollTarget_ + viewH - margin) scrollTarget_ = y + h - viewH + margin;
        }
        scrollToCaret_ = false;
    }
    if (scrollToFloat_ > 0) {
        // a facsimile placed by the panel lands where signatures go (PDF: lower right), maybe out of view
        --scrollToFloat_;
        for (auto& pl : placed_) {
            if (pl.idx < 0 || (size_t)pl.idx >= doc_->floats.size() || doc_->floats[(size_t)pl.idx].id != selFloat_) continue;
            if (pl.page < 0 || (size_t)pl.page >= pages_.size()) break;
            float y = pages_[(size_t)pl.page].top + pl.y, margin = 60 / zoom_;
            if (y < scrollTarget_ + margin) scrollTarget_ = y - margin;
            if (y + pl.h > scrollTarget_ + viewH - margin) scrollTarget_ = y + pl.h - viewH + margin;
            scrollToFloat_ = 0;
            break;
        }
        c.repaint = true;
    }
    scrollTarget_ = std::clamp(scrollTarget_, 0.0f, maxScroll);
    float d = scrollTarget_ - scrollY_;
    if (std::fabs(d) > 0.5f) { scrollY_ += d * std::min(1.0f, (float)c.dt * 16); c.repaint = true; }
    else scrollY_ = scrollTarget_;
    draw(c, r);
    railDraw(c);
    if (keyboard) {
        imePosition(c);
        c.wantsCaret = true;
        if (nowSec() - caretSince_ < 0.6) c.repaint = true;
    }
}

// ---------------------------------------------------------------- heading rail
// Long documents: every heading (Title, Heading 1-6) gets a short bar in a column at the left edge of the
// view, longer for higher levels. The bar of the section in view is lit, hovering shows the heading text,
// a click scrolls to the heading and puts the caret there. Nothing is drawn without headings.

void DocView::railLayout(const Rect& r) {
    {   // cheap: one pass over the blocks, the positions come from the last pagination
        rail_.clear();
        for (size_t i = 0; i < doc_->blocks.size() && i < blockFrags_.size(); ++i) {
            const Block& b = doc_->blocks[i];
            if (!b.isText() || b.cell.in()) continue;
            int level = b.style == StyleId::Title ? 1 : (b.style >= StyleId::H1 && b.style <= StyleId::H6) ? (int)b.style - (int)StyleId::H1 + 1 : 0;
            if (!level || blockFrags_[i].empty()) continue;
            bool blank = true;
            for (char16_t ch : b.text) if (ch != u' ' && ch != u'\t' && ch != 0xA0) { blank = false; break; }
            if (blank) continue;
            auto [pg, fi] = blockFrags_[i][0];
            if (pg < 0 || (size_t)pg >= pages_.size() || fi < 0 || (size_t)fi >= pages_[(size_t)pg].frags.size()) continue;
            rail_.push_back({(int)i, level, pages_[(size_t)pg].top + pages_[(size_t)pg].frags[(size_t)fi].y});
        }
    }
    railArea_ = railHit_ = {};
    if (rail_.empty() || r.w < 360) return;
    float n = (float)rail_.size();
    float avail = std::max(40.0f, r.h - 120);
    railStep_ = std::min(12.0f, avail / n);
    float h = railStep_ * n;
    railArea_ = {r.x + 12, r.y + (r.h - h) / 2, 26, h};
    railHit_ = {r.x, railArea_.y - 8, 48, h + 16};
}

bool DocView::railInput(ui::Ctx& c) {
    railHover_ = -1;
    if (rail_.empty() || railArea_.w <= 0 || !c.mouseOver(railHit_)) return false;
    int i = std::clamp((int)((c.in.my - railArea_.y) / railStep_), 0, (int)rail_.size() - 1);
    railHover_ = i;
    const RailEntry& e = rail_[(size_t)i];
    std::wstring t = wideOf(doc_->blocks[(size_t)e.block].text);
    for (auto& ch : t) if (ch == (wchar_t)kLineBreak || ch == (wchar_t)kObject) ch = L' ';
    if (t.size() > 90) t = t.substr(0, 88) + L"\u2026";
    Rect row{railHit_.x, railArea_.y + railStep_ * (float)i - 4, railHit_.w, railStep_ + 8};
    c.tooltip(row, t);
    if (c.in.pressed) {
        setSelection(Sel(Pos{e.block, 0}), false);
        scrollTarget_ = std::max(0.0f, e.y - 32 / zoom_);
        c.consumeMouse();
        c.repaint = true;
    }
    return true;
}

void DocView::railDraw(ui::Ctx& c) {
    if (rail_.empty() || railArea_.w <= 0) return;
    ui::Gfx& g = c.g;
    bool hot = railHover_ >= 0;
    float a = c.anim(ui::makeId("docview-rail", (ui::Id)(uintptr_t)this), hot ? 1.0f : 0.0f, 18);
    if (a > 0.01f) g.fillRound({railHit_.x + 4, railHit_.y, railHit_.w - 4, railHit_.h}, 8, ui::theme::night2.withAlpha(0.92f * a));
    // the section in view: the last heading above a line a third down the view
    float probe = scrollY_ + (view_.h / zoom_) * 0.3f;
    int cur = -1;
    for (size_t i = 0; i < rail_.size(); ++i)
        if (rail_[i].y <= probe) cur = (int)i;
    float thick = std::clamp(railStep_ - 4, 1.0f, 3.0f);
    for (size_t i = 0; i < rail_.size(); ++i) {
        const RailEntry& e = rail_[i];
        float len = e.level <= 1 ? 18.0f : e.level == 2 ? 13.0f : 9.0f;
        len += 6 * a;
        float y = railArea_.y + railStep_ * (float)i + (railStep_ - thick) / 2;
        ui::Color col = (int)i == cur ? ui::look.accent : (int)i == railHover_ ? ui::theme::snow1 : ui::theme::snow3.withAlpha(0.75f);
        g.fillRound({railArea_.x, y, len, thick}, thick / 2, col);
    }
}

void DocView::draw(ui::Ctx& c, const Rect& r) {
    ui::Gfx& g = c.g;
    ID2D1DeviceContext* dc = g.dc();
    if (!dc) return;
    floatScreenValid_ = false;
    g.pushClip(r);
    D2D1_MATRIX_3X2_F old;
    dc->GetTransform(&old);
    float viewH = r.h / zoom_;
    for (size_t i = 0; i < pages_.size(); ++i) {
        const Page& p = pages_[i];
        if (p.top + p.h < scrollY_ || p.top > scrollY_ + viewH) continue;
        float sx = r.x + pageX(p) * zoom_, sy = r.y + (p.top - scrollY_) * zoom_;
        D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Scale(zoom_, zoom_) * D2D1::Matrix3x2F::Translation(sx, sy);
        D2D1_MATRIX_3X2_F full;
        full._11 = m._11 * old._11 + m._12 * old._21;
        full._12 = m._11 * old._12 + m._12 * old._22;
        full._21 = m._21 * old._11 + m._22 * old._21;
        full._22 = m._21 * old._12 + m._22 * old._22;
        full._31 = m._31 * old._11 + m._32 * old._21 + old._31;
        full._32 = m._31 * old._12 + m._32 * old._22 + old._32;
        dc->SetTransform(full);
        drawPage(g, p, sx, sy);
        dc->SetTransform(old);
        for (auto& pl : placed_) {
            if (pl.page != (int)i || doc_->floats[(size_t)pl.idx].id != selFloat_) continue;
            FloatPlace q = (floatDrag_ && dragMoved_ && pl.page == dragPage_) ? dragNow_ : pl;
            floatScreen_ = {sx + q.x * zoom_, sy + q.y * zoom_, q.w * zoom_, q.h * zoom_};
            floatScreenValid_ = true;
            break;
        }
    }
    g.popClip();
    (void)c;
}

void DocView::drawPage(ui::Gfx& g, const Page& p, float, float) {
    ID2D1DeviceContext* dc = g.dc();
    uint32_t paper = profile_.paper;
    bool dark = profile_.darkPaper();
    drawDc_ = dc;
    g.fill({0, 0, p.w, p.h}, rgbColor(paper));
    if (pageBackground) pageBackground(g, (int)(&p - pages_.data()), p.w, p.h, exporting_ ? 1.0f : zoom_);
    if (!exporting_) g.strokeRound({0, 0, p.w, p.h}, 0, ui::rgb(0xD8DEE9, 0.12f), 1.0f / zoom_);
    drawHeaderFooter(g, p, (int)(&p - pages_.data()));
    drawFloats(g, p, (int)(&p - pages_.data()), true);
    Color selC = dark ? ui::rgb(0x5E81AC, 0.45f) : ui::rgb(0xB4D5FE);
    Color invC = dark ? ui::rgb(0x6B7487) : ui::rgb(0x9AA3B2);
    Color susC = dark ? ui::rgb(0xD08770, 0.35f) : ui::rgb(0xE8A33D, 0.35f);
    Color hitC = dark ? ui::rgb(0xEBCB8B, 0.4f) : ui::rgb(0xFFE08A);
    Pos sa = sel.start(), se = sel.end();
    int pageIdx = (int)(&p - pages_.data());
    // Cell backgrounds are set on the very pixels of the cell's lines (ADR-0028): a background reaches from the
    // pixel of the left line to the pixel of the right line and from the top line to the bottom one, so a filled
    // cell is exactly as wide as a cell with lines, and where a line was removed there is colour, not a gap.
    // The pixel of a line shared by two filled cells goes to the upper or left one: first every background is
    // laid with all four line pixels, then again without its top and left ones.
    for (int pass = 0; pass < 2; ++pass)
        for (auto& cb : p.cells) {
            if (cb.shade < 0) continue;
            Rect sr{p.mL + cb.x, cb.y, cb.w, cb.h};
            if (exporting_) {
                if (pass) continue;   // in a PDF neighbours meet exactly on the line's axis
            } else {
                float px = g.pixel();
                sr = g.ruleBox(sr, pass ? 1.0f : 0.0f);
                if (!pass) { sr.w += px; sr.h += px; }
            }
            g.fill(sr, rgbColor(dark ? shadeOn(profile_.paper, (uint32_t)cb.shade) : (uint32_t)cb.shade));
        }
    // Several selected cells of a table are shown as cells: a tint over each of them (ADR-0028).
    uint32_t selTable = 0;
    {
        int r0, r1, c0, c1;
        bool multi = false;
        uint32_t t = 0;
        if (!exporting_ && !sel.empty() && cellRange(t, r0, r1, c0, c1, multi) && multi) {
            selTable = t;
            for (auto& cb : p.cells)
                if (cb.table == t && cb.row >= r0 && cb.row <= r1 && cb.col + cb.span - 1 >= c0 && cb.col <= c1)
                    g.fill(g.snapped({p.mL + cb.x, cb.y, cb.w, cb.h}), selC);
        }
    }
    auto lineColor = [&](int64_t c) {
        if (c < 0) return rgbColor(dark ? profile_.text : 0x000000);
        return rgbColor(dark ? readableOn(profile_.paper, (uint32_t)c) : (uint32_t)c);
    };
    for (size_t fi = 0; fi < p.frags.size(); ++fi) {
        const Frag& f = p.frags[fi];
        const Block& b = doc_->blocks[(size_t)f.block];
        if (b.kind == BlockKind::Separator) {
            float y = f.y + f.h / 2, x0 = p.mL, x1 = p.w - p.mR;
            Color sc = rgbColor(profile_.separator);
            g.rule(x0, y, x1, y, sc, b.sepKind == 1 ? 2.0f : 0.75f, b.sepKind == 2 ? 1 : 0, !exporting_);
            bool selected = !exporting_ && !sel.empty() && sa.block < f.block && f.block < se.block;
            if (selected) g.fill({x0, f.y, x1 - x0, f.h}, selC);
            continue;
        }
        if (!b.isText()) {
            if (invisibles && !exporting_) {
                g.dashedLine(p.mL, f.y + 4, p.w - p.mR, f.y + 4, invC, 0.75f);
            }
            continue;
        }
        auto it = cache_.find(b.id);
        if (it == cache_.end() || !it->second.layout) continue;
        ParaLayout& L = it->second;
        // the line above and below the paragraph; neighbours with the same lines share them, as in Word
        if ((L.ruleT > 0 && f.line0 == 0) || (L.ruleB > 0 && f.line1 == (int)L.lineH.size())) {
            auto same = [&](int o) {
                if (o < 0 || o >= (int)doc_->blocks.size()) return false;
                const Block& q = doc_->blocks[(size_t)o];
                return q.isText() && q.cell == b.cell && q.pf.ruleTop == b.pf.ruleTop && q.pf.ruleBottom == b.pf.ruleBottom &&
                       q.pf.ruleColor == b.pf.ruleColor && q.pf.indentL == b.pf.indentL && q.pf.indentR == b.pf.indentR;
            };
            float rx0 = p.mL + f.x + L.indentL, rx1 = (f.w > 0 ? p.mL + f.x + f.w : p.w - p.mR) - L.indentR;
            Color rc = lineColor(b.pf.ruleColor);
            if (L.ruleT > 0 && f.line0 == 0 && !same(f.block - 1)) {
                float y = f.y - kRuleGap - ruleThick(b.pf.ruleTop) / 2;
                { float half = ruleThick(b.pf.ruleTop) / 2; g.rule(rx0 + half, y, rx1 - half, y, rc, b.pf.ruleTop.w / 6.0f, b.pf.ruleTop.kind, !exporting_); }
            }
            if (L.ruleB > 0 && f.line1 == (int)L.lineH.size() && !same(f.block + 1)) {
                float y = f.y + f.h + kRuleGap + ruleThick(b.pf.ruleBottom) / 2;
                { float half = ruleThick(b.pf.ruleBottom) / 2; g.rule(rx0 + half, y, rx1 - half, y, rc, b.pf.ruleBottom.w / 6.0f, b.pf.ruleBottom.kind, !exporting_); }
            }
        }
        float ox = p.mL + f.x + L.indentL, oy = f.y - L.lineTop[(size_t)f.line0];
        dc->PushAxisAlignedClip(D2D1::RectF(0, f.y, p.w, f.y + f.h), D2D1_ANTIALIAS_MODE_ALIASED);
        if (L.shade >= 0) {
            if (f.w > 0) g.fill({p.mL + f.x - 2, f.y, f.w + 4, f.h}, rgbColor((uint32_t)L.shade));
            else g.fill({p.mL - 4, f.y, p.w - p.mL - p.mR + 8, f.h}, rgbColor((uint32_t)L.shade));
        }
        auto rangeRects = [&](int a, int e, Color col, float minW) {
            if (e < a) return;
            UINT32 cnt = 0;
            L.layout->HitTestTextRange(L.lp(a), L.lp(e) - L.lp(a), ox, oy, nullptr, 0, &cnt);
            std::vector<DWRITE_HIT_TEST_METRICS> ms(cnt ? cnt : 1);
            if (cnt) L.layout->HitTestTextRange(L.lp(a), L.lp(e) - L.lp(a), ox, oy, ms.data(), cnt, &cnt);
            for (UINT32 k = 0; k < cnt; ++k) {
                float w = std::max(ms[k].width, minW);
                g.fill({ms[k].left, ms[k].top, w, ms[k].height}, col);
            }
        };
        // highlight (marker) ranges
        {
            int acc = 0;
            for (auto& run : b.runs) {
                if (run.fmt.highlight >= 0) {
                    uint32_t hc = (uint32_t)run.fmt.highlight;
                    rangeRects(acc, acc + run.len, dark ? rgbColor(hc, 0.4f) : rgbColor(hc), 0);
                }
                acc += run.len;
            }
        }
        for (auto& [ha, he] : highlights) {
            if (exporting_ || ha.block != f.block) continue;
            rangeRects(ha.off, he.off, hitC, 0);
        }
        // a selected picture shows its frame and handles; the text highlight would sit as a band above it
        if (!exporting_ && !sel.empty() && sa.block <= f.block && f.block <= se.block && !imageSelected() && !(selTable && b.cell.table == selTable)) {
            int a = f.block == sa.block ? sa.off : 0;
            int e = f.block == se.block ? se.off : b.length();
            if (e > a) rangeRects(a, e, selC, 0);
            if (f.block < se.block) {
                // the paragraph mark of a fully selected line
                float x, y, h;
                if (caretRect({f.block, b.length()}, x, y, h) && (size_t)pageIdx < pages_.size()) {
                    float lx = x - pageX(p), ly = y - p.top;
                    if (ly >= f.y - 0.5f && ly < f.y + f.h) g.fill({lx, ly, 6, h}, selC);
                }
            }
        }
        if (!L.label.empty() && f.line0 == 0) {
            ResolvedChar rc = resolveChar(profile_, b.style, b.runs.empty() ? CharFmt{} : b.runs.front().fmt);
            IDWriteTextFormat* lf = formatFor(wideOf(textOf(rc.font)), pt20(rc.size), rc.bold, false);
            if (lf) {
                std::wstring lbl = wideOf(L.label);
                ComPtr<IDWriteTextLayout> ll;
                float hang = std::max(L.hang, 6.0f);
                if (SUCCEEDED(fonts().factory()->CreateTextLayout(lbl.c_str(), (UINT32)lbl.size(), lf, hang, 100, &ll))) {
                    // one line only: GetLineMetrics with a one-entry buffer fails (and fills nothing) on a
                    // multi-line layout, which used to lose the marker of every list item longer than a line
                    ll->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    DWRITE_LINE_METRICS lm1{};
                    UINT32 n1 = 0;
                    ll->GetLineMetrics(&lm1, 1, &n1);
                    float base0 = L.lineBase.empty() ? lm1.baseline : L.lineBase[0];
                    float ly = oy + base0 - lm1.baseline;
                    uint32_t col = dark && b.runs.size() && b.runs.front().fmt.color >= 0 ? readableOn(paper, rc.color) : rc.color;
                    dc->DrawTextLayout(D2D1::Point2F(ox - hang, ly), ll.Get(), brushFor(g, col));
                }
            }
        }
        dc->DrawTextLayout(D2D1::Point2F(ox, oy), L.layout.Get(), brushFor(g, profile_.text), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        // the hyphen of a line that ends at a soft hyphen
        for (auto& hy : L.hyphens) {
            if (hy.line < f.line0 || hy.line >= f.line1 || !hy.tf || (size_t)hy.line >= L.lineBase.size()) continue;
            FLOAT cx = 0, cy = 0;
            DWRITE_HIT_TEST_METRICS hm{};
            if (FAILED(L.layout->HitTestTextPosition(hy.pos, TRUE, &cx, &cy, &hm))) continue;
            ComPtr<IDWriteTextLayout> hl;
            if (FAILED(fonts().factory()->CreateTextLayout(L"-", 1, hy.tf, 200, 200, &hl))) continue;
            DWRITE_LINE_METRICS h1{};
            UINT32 hn = 0;
            hl->GetLineMetrics(&h1, 1, &hn);
            float ly = oy + L.lineTop[(size_t)hy.line] + L.lineBase[(size_t)hy.line] - h1.baseline;
            dc->DrawTextLayout(D2D1::Point2F(ox + cx, ly), hl.Get(), brushFor(g, hy.color));
        }
        // spelling (ADR-0015): a wavy line under unknown words, except the word being typed at the caret
        if (spellCheck && !exporting_) {
            Color sq = dark ? rgbColor(0xBF616A) : rgbColor(0xD93025);
            for (const SpellRange& sr : speller().check(b)) {
                if (sel.empty() && sel.focus.block == f.block && sel.focus.off == sr.e && focused_) continue;
                UINT32 cnt = 0;
                L.layout->HitTestTextRange(L.lp(sr.a), L.lp(sr.e) - L.lp(sr.a), ox, oy, nullptr, 0, &cnt);
                if (!cnt) continue;
                std::vector<DWRITE_HIT_TEST_METRICS> ms(cnt);
                L.layout->HitTestTextRange(L.lp(sr.a), L.lp(sr.e) - L.lp(sr.a), ox, oy, ms.data(), cnt, &cnt);
                for (UINT32 k = 0; k < cnt; ++k) {
                    float y = ms[k].top + ms[k].height - 1.6f;
                    if (y < f.y || y > f.y + f.h) continue;
                    float x0 = ms[k].left, x1 = ms[k].left + ms[k].width;
                    const float step = 2.2f, amp = 1.1f;
                    bool up = true;
                    for (float x = x0; x < x1; x += step) {
                        float nx = std::min(x1, x + step);
                        g.line(x, y + (up ? amp : -amp), nx, y + (up ? -amp : amp), sq, 0.9f);
                        up = !up;
                    }
                }
            }
        }
        if (invisibles && !exporting_) {
            for (int k = 0; k < b.length(); ++k) {
                char16_t ch = b.text[(size_t)k];
                bool sus = ch == 0x00A0 || ch == 0x202F || (ch >= 0x2000 && ch <= 0x200F) || ch == 0x2060 || ch == 0xFEFF || ch == 0x00AD ||
                           (ch >= 0x202A && ch <= 0x202E) || isHighSurrogate(ch);
                if (!(ch == u' ' || ch == u'\t' || ch == kLineBreak || sus)) continue;
                FLOAT cx = 0, cy = 0;
                DWRITE_HIT_TEST_METRICS m{};
                L.layout->HitTestTextPosition(L.lp(k), FALSE, &cx, &cy, &m);
                float x = ox + cx, y = oy + cy;
                if (y + m.height < f.y || y > f.y + f.h) continue;
                if (sus) g.fill({x, y, std::max(m.width, 3.0f), m.height}, susC);
                if (ch == u' ' || ch == 0x00A0) g.circle(x + m.width / 2, y + m.height * 0.55f, 0.9f, invC);
                else if (ch == u'\t') g.line(x + 2, y + m.height * 0.55f, x + std::max(6.0f, m.width - 2), y + m.height * 0.55f, invC, 0.8f);
                else if (ch == kLineBreak) g.line(x + 1, y + m.height * 0.3f, x + 1, y + m.height * 0.75f, invC, 0.8f);
            }
            if (f.line1 >= (int)L.lineH.size()) {
                float x, y, h;
                if (caretRect({f.block, b.length()}, x, y, h)) {
                    float lx = x - pageX(p) + 2, ly = y - p.top;
                    // pilcrow
                    g.line(lx + 3, ly + h * 0.2f, lx + 3, ly + h * 0.8f, invC, 0.8f);
                    g.line(lx + 5.5f, ly + h * 0.2f, lx + 5.5f, ly + h * 0.8f, invC, 0.8f);
                    g.circle(lx + 2.5f, ly + h * 0.33f, 1.6f, invC);
                }
            }
        }
        dc->PopAxisAlignedClip();
    }
    // Table borders (ADR-0004, ADR-0028): every cell has its own four lines. They are drawn on whole pixels, the
    // lighter ones first, so where two cells meet there is one line of one weight and the heavier one wins.
    if (!p.cells.empty()) {
        struct Edge { float x0, y0, x1, y1; BorderLine r; int64_t color; };
        std::vector<Edge> es;
        auto close = [](float a, float b) { return std::fabs(a - b) < 0.05f; };
        for (auto& cb : p.cells) {
            float x0 = p.mL + cb.x, x1 = x0 + cb.w, y0 = cb.y, y1 = cb.y + cb.h;
            auto col = [&](const BorderLine& l) { return l.color >= 0 ? (int64_t)l.color : cb.color; };
            if (!cb.continued && cb.b[0].on()) es.push_back({x0, y0, x1, y0, cb.b[0], col(cb.b[0])});
            if (cb.b[1].on()) es.push_back({x0, y0, x0, y1, cb.b[1], col(cb.b[1])});
            if (cb.b[3].on()) es.push_back({x1, y0, x1, y1, cb.b[3], col(cb.b[3])});
            if (!cb.b[2].on()) continue;
            bool merged = false;   // the cell below continues this one: no line between them
            for (auto& o : p.cells)
                if (o.continued && close(o.y, y1) && close(p.mL + o.x, x0) && close(o.w, cb.w)) { merged = true; break; }
            if (!merged) es.push_back({x0, y1, x1, y1, cb.b[2], col(cb.b[2])});
        }
        auto weight = [](const BorderLine& r) { return r.w * (r.kind == 1 ? 3 : 1); };
        std::stable_sort(es.begin(), es.end(), [&](const Edge& a, const Edge& b) { return weight(a.r) < weight(b.r); });
        Color paper = rgbColor(exporting_ ? 0xFFFFFF : profile_.paper);
        for (auto& e : es) {
            // a double line clears its gap first: a lighter neighbour's line would fill it
            if (e.r.kind == 1) g.rule(e.x0, e.y0, e.x1, e.y1, paper, e.r.w / 6.0f * 3, 0, !exporting_);
            g.rule(e.x0, e.y0, e.x1, e.y1, lineColor(e.color), e.r.w / 6.0f, e.r.kind, !exporting_);
        }
    }
    drawFloats(g, p, pageIdx, false);
    // a selected inline picture: frame and corner handles
    if (!exporting_) {
        int ib = 0, io = 0;
        float x, y, w, h;
        if (imageSelected(&ib, &io) && imageRect({ib, io}, x, y, w, h) && y >= p.top && y < p.top + p.h) {
            float lx = x - pageX(p), ly = y - p.top;
            if (imgDrag_) {
                if (imgDrag_ == 1 || imgDrag_ == 4) lx += w - imgW_;
                if (imgDrag_ == 1 || imgDrag_ == 2) ly += h - imgH_;
                w = imgW_;
                h = imgH_;
            }
            Color fc = ui::rgb(0x2F6FEB);
            g.strokeRound({lx, ly, w, h}, 0, fc, 1.2f / zoom_);
            float hs = 7 / zoom_;
            for (auto [hx, hy] : {std::pair{lx, ly}, {lx + w, ly}, {lx + w, ly + h}, {lx, ly + h}}) {
                g.fill({hx - hs / 2, hy - hs / 2, hs, hs}, ui::rgb(0xFFFFFF));
                g.strokeRound({hx - hs / 2, hy - hs / 2, hs, hs}, 0, fc, 1.0f / zoom_);
            }
        }
    }
    // caret
    bool blinkOn = std::fmod(nowSec() - caretSince_, 1.06) < 0.6;
    if (!exporting_ && blinkOn && focused_ && sel.empty() && !selFloat_ && !readOnly) {
        float x, y, h;
        if (caretRect(sel.focus, x, y, h) && y >= p.top && y < p.top + p.h) {
            float lx = x - pageX(p), ly = y - p.top;
            g.fill({lx - 0.6f, ly, 1.3f, h}, dark ? ui::rgb(0xECEFF4) : ui::rgb(0x000000));
        }
    }
}

// Simple header, footer and page number (ADR-0013), drawn the same on screen, in print and in PDF.
IDWriteTextFormat* DocView::hfFormat(float& lineH) {
    ResolvedChar rc = resolveChar(profile_, StyleId::Normal, CharFmt{});
    lineH = pt20(rc.size) * 1.4f;
    return formatFor(familyFor(rc.font, rc.font), pt20(std::max(160, rc.size - 40)), false, false);
}

float DocView::hfTextHeight(const std::wstring& t, float w) {
    float lineH;
    IDWriteTextFormat* tf = hfFormat(lineH);
    if (!tf) return 0;
    ComPtr<IDWriteTextLayout> lay;
    if (FAILED(fonts().factory()->CreateTextLayout(t.c_str(), (UINT32)t.size(), tf, std::max(10.0f, w), 1000, &lay))) return 0;
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return m.height;
}

void DocView::drawHeaderFooter(ui::Gfx& g, const Page& p, int pageIdx) {
    const SectionProps& s = p.sect;
    bool first = pageIdx == 0 || pages_[(size_t)pageIdx - 1].sectBlock != p.sectBlock;
    if (s.firstDifferent && first) return;
    if (s.header.empty() && s.footer.empty() && s.pageNumbers == 0) return;
    ResolvedChar rc = resolveChar(profile_, StyleId::Normal, CharFmt{});
    IDWriteTextFormat* tf = formatFor(familyFor(rc.font, rc.font), pt20(std::max(160, rc.size - 40)), false, false);
    if (!tf) return;
    ID2D1DeviceContext* dc = g.dc();
    uint32_t hfCol = profile_.text;
    if (s.hfColor >= 0) hfCol = profile_.darkPaper() ? readableOn(profile_.paper, (uint32_t)s.hfColor) : (uint32_t)s.hfColor;
    // draws one text; y < 0 counts from the bottom edge; returns the height it took
    auto put = [&](const std::wstring& t, float y, DWRITE_TEXT_ALIGNMENT al) -> float {
        ComPtr<IDWriteTextLayout> lay;
        float w = p.w - p.mL - p.mR;
        if (FAILED(fonts().factory()->CreateTextLayout(t.c_str(), (UINT32)t.size(), tf, w, 100, &lay))) return 0;
        lay->SetTextAlignment(al);
        DWRITE_TEXT_METRICS m{};
        lay->GetMetrics(&m);
        dc->DrawTextLayout(D2D1::Point2F(p.mL, y < 0 ? p.h + y - m.height : y), lay.Get(), brushFor(g, hfCol));
        return m.height;
    };
    auto alignOf = [](int8_t a) { return a == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING : a == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER; };
    float hd = tw(s.headerDist), fd = tw(s.footerDist);
    int page = pageIdx + 1, total = (int)pages_.size();
    std::wstring num = std::to_wstring(page);
    // "{PAGE}" and "{PAGES}" in the text are the number of this page and the number of pages
    float headH = 0;
    if (!s.header.empty()) headH = put(wideOf(expandPageFields(s.header, page, total)), hd, alignOf(s.headerAlign));
    if (s.pageNumbers == 3) put(num, (headH > 0 && s.headerAlign == 2) ? hd + headH : hd, DWRITE_TEXT_ALIGNMENT_TRAILING);
    if (!s.footer.empty()) put(wideOf(expandPageFields(s.footer, page, total)), -fd, alignOf(s.footerAlign));
    if (s.pageNumbers == 1 || s.pageNumbers == 2) {
        float y = -fd;
        // under the footer when both stand at the same side
        if (!s.footer.empty() && s.footerAlign == (s.pageNumbers == 1 ? 1 : 2)) y = -fd + pt20(rc.size) * 1.4f;
        put(num, y, s.pageNumbers == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

// ---------------------------------------------------------------- tables

bool DocView::inTable() const {
    const Block* b = caretBlock();
    return b && b->cell.in();
}

void DocView::insertTable(int rows, int cols) {
    if (!doc_ || rows < 1 || cols < 1) return;
    rows = std::min(rows, 200);
    cols = std::min(cols, 40);
    Pos at = clampPos(*doc_, sel.focus);
    int cur = at.block;
    // never nest: after the table the caret is in
    if (doc_->blocks[(size_t)cur].cell.in()) {
        uint32_t t = doc_->blocks[(size_t)cur].cell.table;
        while (cur + 1 < (int)doc_->blocks.size() && doc_->blocks[(size_t)cur + 1].cell.table == t) ++cur;
    }
    uint32_t tid = 1;
    for (auto& b : doc_->blocks) tid = std::max(tid, b.cell.table + 1);
    const SectionProps& s = doc_->firstSection;
    int32_t contentW = std::max(1000, s.width() - s.marginL - s.marginR);
    std::vector<Block> out;
    const Block& curB = doc_->blocks[(size_t)cur];
    bool replaceEmpty = curB.isText() && curB.text.empty() && !curB.cell.in() && curB.list.kind == ListKind::None;
    if (!replaceEmpty) out.push_back(curB);
    int firstCell = (int)out.size();
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) {
            Block cell = doc_->makeParagraph();
            cell.cell = {tid, (uint16_t)r, (uint16_t)c, 1, 0, contentW / cols, -1, false};
            out.push_back(cell);
        }
    bool needAfter = cur + 1 >= (int)doc_->blocks.size() || doc_->blocks[(size_t)cur + 1].cell.in() || replaceEmpty;
    if (needAfter) out.push_back(doc_->makeParagraph());
    apply(editReplaceRange(*doc_, cur, cur, out, Sel(Pos{cur + firstCell, 0})));
}

namespace {
struct TableRange { int t0 = -1, t1 = -1; };   // [t0, t1)
TableRange tableAt(const Document& d, int block) {
    TableRange r;
    if (block < 0 || block >= (int)d.blocks.size() || !d.blocks[(size_t)block].cell.in()) return r;
    uint32_t t = d.blocks[(size_t)block].cell.table;
    r.t0 = r.t1 = block;
    while (r.t0 > 0 && d.blocks[(size_t)r.t0 - 1].cell.table == t) --r.t0;
    while (r.t1 < (int)d.blocks.size() && d.blocks[(size_t)r.t1].cell.table == t) ++r.t1;
    return r;
}
}  // namespace

bool DocView::nextCell(int dir) {
    Pos at = clampPos(*doc_, sel.focus);
    TableRange tr = tableAt(*doc_, at.block);
    if (tr.t0 < 0) return false;
    const CellRef& me = doc_->blocks[(size_t)at.block].cell;
    if (dir > 0) {
        for (int k = at.block + 1; k < tr.t1; ++k)
            if (!doc_->blocks[(size_t)k].cell.sameCell(me)) { setSelection(Sel(Pos{k, 0}, Pos{k, doc_->blocks[(size_t)k].length()})); return true; }
        // Tab in the last cell adds a row, like in every word processor
        tableOp(RowBelow);
        return true;
    }
    int k = at.block;
    while (k > tr.t0 && doc_->blocks[(size_t)k - 1].cell.sameCell(me)) --k;   // first paragraph of this cell
    if (k == tr.t0) return false;
    int prev = k - 1;
    const CellRef& pc = doc_->blocks[(size_t)prev].cell;
    while (prev > tr.t0 && doc_->blocks[(size_t)prev - 1].cell.sameCell(pc)) --prev;
    setSelection(Sel(Pos{prev, 0}, Pos{prev, doc_->blocks[(size_t)prev].length()}));
    return true;
}

void DocView::setParaRule(int kind) {
    // of several selected paragraphs the line goes under the last one, or above the first one
    Pos a = clampPos(*doc_, sel.start()), e = clampPos(*doc_, sel.end());
    int total = 0, idx = 0;
    for (int i = a.block; i <= e.block; ++i) total += doc_->blocks[(size_t)i].isText();
    apply(editParagraphs(*doc_, sel, [&](Block& b) {
        int i = idx++;
        const BorderLine thin{4, 0}, bold{18, 0}, dbl{4, 1};
        bool below = kind <= 2, above = kind == 3 || kind == 4;
        if ((below && i != total - 1) || (above && i != 0)) return;
        switch (kind) {
            case 0: b.pf.ruleBottom = thin; break;
            case 1: b.pf.ruleBottom = bold; break;
            case 2: b.pf.ruleBottom = dbl; break;
            case 3: b.pf.ruleTop = thin; break;
            case 4: b.pf.ruleTop = bold; break;
            default: b.pf.ruleTop = b.pf.ruleBottom = {}; b.pf.ruleColor = -1; break;
        }
    }));
}

namespace {
int lastCol(const CellRef& c) { return (int)c.col + std::max(1, (int)c.span) - 1; }
}

bool DocView::cellRange(uint32_t& table, int& r0, int& r1, int& c0, int& c1, bool& multi) const {
    if (!doc_ || doc_->blocks.empty()) return false;
    Pos a = clampPos(*doc_, sel.anchor), f = clampPos(*doc_, sel.focus);
    const CellRef& cf = doc_->blocks[(size_t)f.block].cell;
    if (!cf.in()) return false;
    const CellRef* ca = &doc_->blocks[(size_t)a.block].cell;
    if (ca->table != cf.table) ca = &cf;   // a selection that leaves the table: only the cell of the caret
    table = cf.table;
    r0 = std::min((int)ca->row, (int)cf.row);
    r1 = std::max((int)ca->row, (int)cf.row);
    c0 = std::min((int)ca->col, (int)cf.col);
    c1 = std::max(lastCol(*ca), lastCol(cf));
    multi = !ca->sameCell(cf);
    return true;
}

const CellRef* DocView::caretCell() const {
    if (!doc_ || doc_->blocks.empty()) return nullptr;
    const CellRef& c = doc_->blocks[(size_t)clampPos(*doc_, sel.focus).block].cell;
    return c.in() ? &c : nullptr;
}

void DocView::tableLook(const CellLook& op) {
    uint32_t table;
    int r0, r1, c0, c1;
    bool multi;
    if (!cellRange(table, r0, r1, c0, c1, multi)) return;
    TableRange tr = tableAt(*doc_, clampPos(*doc_, sel.focus).block);
    if (tr.t0 < 0) return;
    int maxR = 0, maxC = 0;
    for (int i = tr.t0; i < tr.t1; ++i) {
        const CellRef& c = doc_->blocks[(size_t)i].cell;
        maxR = std::max(maxR, (int)c.row);
        maxC = std::max(maxC, lastCol(c));
    }
    if (op.scope == 1 || op.scope == 3) { c0 = 0; c1 = maxC; }
    if (op.scope == 2 || op.scope == 3) { r0 = 0; r1 = maxR; }
    const BorderLine none{};
    BorderLine l = op.line.on() ? op.line : kThinLine;
    l.color = (int32_t)op.color;   // every changed side carries its colour; the other sides keep theirs
    Sel keep = sel;
    Sel all(Pos{tr.t0, 0}, Pos{tr.t1 - 1, doc_->blocks[(size_t)tr.t1 - 1].length()});
    Change ch = editParagraphs(*doc_, all, [&](Block& b) {
        CellRef& c = b.cell;
        if (c.bColor >= 0 && op.lines >= 0) {
            // an older document kept one colour for the whole cell: it moves to the sides, so that "auto" on a
            // changed side means black and the other sides keep what they had
            for (BorderLine* s : {&c.bT, &c.bL, &c.bB, &c.bR}) if (s->color < 0) s->color = (int32_t)c.bColor;
            c.bColor = -1;
        }
        int row = c.row, cl = c.col, cr = lastCol(c);
        bool inside = row >= r0 && row <= r1 && cr >= c0 && cl <= c1;
        bool cols = cr >= c0 && cl <= c1, rws = row >= r0 && row <= r1;
        // what the chosen sides become: the line, or nothing when they are being removed
        BorderLine v = (op.clear || op.lines == 1) ? none : l;
        if (!inside) {
            // The side shared with the changed cells follows them: without it the neighbour's own line would
            // still be drawn there (the heavier of two lines wins), and a removed line would stay.
            if (op.lines < 0 || op.lines == 6) return;
            bool outer = op.lines >= 0 && op.lines <= 3;
            if (cols && row == r0 - 1 && (outer || op.lines == 5)) c.bB = v;
            if (cols && row == r1 + 1 && (outer || op.lines == 4)) c.bT = v;
            if (rws && cr == c0 - 1 && (outer || op.lines == 7)) c.bR = v;
            if (rws && cl == c1 + 1 && (outer || op.lines == 8)) c.bL = v;
            return;
        }
        if (op.fill >= -1) c.shade = op.fill;
        bool top = row == r0, bottom = row == r1, left = cl <= c0, right = cr >= c1;
        switch (op.lines) {
            case 0:
            case 1: c.bT = c.bL = c.bB = c.bR = v; break;
            case 2: c.bT = c.bL = c.bB = c.bR = none; [[fallthrough]];
            case 3:
                if (top) c.bT = v;
                if (bottom) c.bB = v;
                if (left) c.bL = v;
                if (right) c.bR = v;
                break;
            case 4: if (bottom) c.bB = v; break;
            case 5: if (top) c.bT = v; break;
            case 6:
                if (!top) c.bT = v;
                if (!bottom) c.bB = v;
                if (!left) c.bL = v;
                if (!right) c.bR = v;
                break;
            case 7: if (left) c.bL = v; break;
            case 8: if (right) c.bR = v; break;
            default: break;
        }
    });
    ch.before = keep;
    ch.after = keep;
    apply(ch);
}

void DocView::tableBorders(BorderSet set) {
    uint32_t table;
    int r0, r1, c0, c1;
    bool multi;
    if (!cellRange(table, r0, r1, c0, c1, multi)) return;
    CellLook op;
    // without selected cells the command is about the whole table; the line below is about the row of the caret
    op.scope = multi ? 0 : set == BordersBelowThick ? 1 : 3;
    const BorderLine bold{18, 0};
    switch (set) {
        case BordersAll: op.lines = 0; break;
        case BordersNone: op.lines = 1; break;
        case BordersOuter: op.lines = 2; break;
        case BordersOuterThick: op.lines = 3; op.line = bold; break;
        case BordersBelowThick: op.lines = 4; op.line = bold; break;
    }
    tableLook(op);
}

void DocView::setParaRules(BorderLine top, BorderLine bottom, int64_t color) {
    Pos a = clampPos(*doc_, sel.start()), e = clampPos(*doc_, sel.end());
    int total = 0, idx = 0;
    for (int i = a.block; i <= e.block; ++i) total += doc_->blocks[(size_t)i].isText();
    apply(editParagraphs(*doc_, sel, [&](Block& b) {
        int i = idx++;
        b.pf.ruleTop = i == 0 ? top : BorderLine{};
        b.pf.ruleBottom = i == total - 1 ? bottom : BorderLine{};
        b.pf.ruleColor = (b.pf.ruleTop.on() || b.pf.ruleBottom.on()) ? color : -1;
    }));
}

void DocView::paraRules(BorderLine& top, BorderLine& bottom, int64_t& color) const {
    top = bottom = {};
    color = -1;
    if (!doc_ || doc_->blocks.empty()) return;
    const Block& first = doc_->blocks[(size_t)clampPos(*doc_, sel.start()).block];
    const Block& last = doc_->blocks[(size_t)clampPos(*doc_, sel.end()).block];
    top = first.pf.ruleTop;
    bottom = last.pf.ruleBottom;
    color = bottom.on() ? last.pf.ruleColor : first.pf.ruleColor;
}

bool DocView::wantsRuleDialog() {
    bool r = ruleReq_;
    ruleReq_ = false;
    return r;
}

void DocView::tableOp(TableOp op) {
    Pos at = clampPos(*doc_, sel.focus);
    TableRange tr = tableAt(*doc_, at.block);
    if (tr.t0 < 0) return;
    CellRef me = doc_->blocks[(size_t)at.block].cell;
    std::vector<Block> src(doc_->blocks.begin() + tr.t0, doc_->blocks.begin() + tr.t1);
    std::vector<Block> out;
    Pos after{tr.t0, 0};
    auto blankLike = [&](const CellRef& c) {
        Block b = doc_->makeParagraph();
        b.cell = c;
        b.cell.vmerge = 0;
        return b;
    };
    if (op == DelTable) {
        out.push_back(doc_->makeParagraph());
        apply(editReplaceRange(*doc_, tr.t0, tr.t1 - 1, out, Sel(after)));
        return;
    }
    if (op == RowAbove || op == RowBelow || op == DelRow) {
        // cells of the current row, one per column position, define the new row
        std::vector<CellRef> rowCells;
        for (auto& b : src)
            if (b.cell.row == me.row && (rowCells.empty() || rowCells.back().col != b.cell.col)) rowCells.push_back(b.cell);
        int newRowIdx = -1;
        uint16_t rowNo = 0;
        size_t q = 0;
        while (q < src.size()) {
            uint16_t r = src[q].cell.row;
            size_t qe = q;
            while (qe < src.size() && src[qe].cell.row == r) ++qe;
            auto emitNew = [&] {
                newRowIdx = (int)out.size();
                for (auto c : rowCells) { c.row = rowNo; out.push_back(blankLike(c)); }
                ++rowNo;
            };
            if (r == me.row && op == RowAbove) emitNew();
            if (!(r == me.row && op == DelRow)) {
                for (size_t k = q; k < qe; ++k) { Block b = src[k]; b.cell.row = rowNo; out.push_back(b); }
                ++rowNo;
            }
            if (r == me.row && op == RowBelow) emitNew();
            q = qe;
        }
        if (out.empty()) out.push_back(doc_->makeParagraph());
        if (newRowIdx >= 0) after = {tr.t0 + newRowIdx, 0};
        apply(editReplaceRange(*doc_, tr.t0, tr.t1 - 1, out, Sel(after)));
        return;
    }
    // columns
    uint16_t newCol = op == ColLeft ? me.col : (uint16_t)(me.col + std::max<uint16_t>(1, me.span));
    size_t q = 0;
    int firstNew = -1;
    while (q < src.size()) {
        uint16_t r = src[q].cell.row;
        size_t qe = q;
        while (qe < src.size() && src[qe].cell.row == r) ++qe;
        bool placed = false;
        for (size_t k = q; k < qe; ++k) {
            Block b = src[k];
            if (op == DelCol) {
                if (b.cell.col == me.col && b.cell.span <= 1) continue;
                if (b.cell.col < me.col && b.cell.col + b.cell.span > me.col) b.cell.span--;
                else if (b.cell.col > me.col) b.cell.col--;
                out.push_back(b);
                continue;
            }
            if (!placed && b.cell.col >= newCol) {
                CellRef c = b.cell;
                c.col = newCol;
                c.span = 1;
                c.width = 0;
                c.shade = -1;
                if (firstNew < 0) firstNew = (int)out.size();
                out.push_back(blankLike(c));
                placed = true;
            }
            if (b.cell.col >= newCol) b.cell.col++;
            b.cell.width = b.cell.span > 1 ? 0 : b.cell.width;
            out.push_back(b);
        }
        if (op != DelCol && !placed) {
            CellRef c = src[qe - 1].cell;
            c.col = newCol;
            c.span = 1;
            c.width = 0;
            c.shade = -1;
            if (firstNew < 0) firstNew = (int)out.size();
            out.push_back(blankLike(c));
        }
        q = qe;
    }
    if (op != DelCol) {
        // share the width: every cell goes back to automatic widths so the new column gets its part
        for (auto& b : out) b.cell.width = 0;
    }
    if (out.empty()) out.push_back(doc_->makeParagraph());
    if (firstNew >= 0) after = {tr.t0 + firstNew, 0};
    apply(editReplaceRange(*doc_, tr.t0, tr.t1 - 1, out, Sel(after)));
}

// ---------------------------------------------------------------- headers and footers

bool DocView::wantsHeaderFooter(int& sectBlock, bool& header) {
    if (!hfReq_) return false;
    hfReq_ = false;
    sectBlock = hfSect_;
    header = hfHeader_;
    return true;
}

int DocView::sectionCount() const {
    int n = 1;
    for (auto& b : doc_->blocks) if (b.kind == BlockKind::SectionBreak) ++n;
    return n;
}

int DocView::sectionAtCaret() const {
    int s = -1;
    int caret = std::min(sel.focus.block, (int)doc_->blocks.size() - 1);
    for (int i = 0; i <= caret; ++i) if (doc_->blocks[(size_t)i].kind == BlockKind::SectionBreak) s = i;
    return s;
}

const SectionProps& DocView::sectionProps(int sectBlock) const {
    if (sectBlock >= 0 && sectBlock < (int)doc_->blocks.size() && doc_->blocks[(size_t)sectBlock].kind == BlockKind::SectionBreak)
        return doc_->blocks[(size_t)sectBlock].sect;
    return doc_->firstSection;
}

void DocView::setHeaderFooter(int sectBlock, bool allSections, const Text& header, const Text& footer, int8_t pageNumbers, bool firstDifferent,
                              int64_t color, int8_t headerAlign, int8_t footerAlign) {
    editSections(sectBlock, allSections, [&](SectionProps& sp) {
        sp.header = header;
        sp.footer = footer;
        sp.headerAlign = headerAlign;
        sp.footerAlign = footerAlign;
        sp.pageNumbers = pageNumbers;
        sp.firstDifferent = firstDifferent;
        sp.hfColor = color;
    });
}

void DocView::editSections(int sectBlock, bool allSections, const std::function<void(SectionProps&)>& fn) {
    if (!doc_) return;
    // one undo step for every section touched
    Change all;
    all.before = sel;
    auto edit = [&](SectionProps sp) {
        fn(sp);
        return sp;
    };
    if (allSections || sectBlock < 0) {
        Change c = editSection(*doc_, edit(doc_->firstSection));
        for (auto& op : c.ops) all.ops.push_back(std::move(op));
    }
    for (int i = 0; i < (int)doc_->blocks.size(); ++i) {
        const Block& b = doc_->blocks[(size_t)i];
        if (b.kind != BlockKind::SectionBreak || (!allSections && i != sectBlock)) continue;
        Block nb = b;
        nb.sect = edit(b.sect);
        if (nb.sect == b.sect) continue;
        Change c = editReplaceRange(*doc_, i, i, {nb}, sel);
        for (auto& op : c.ops) all.ops.push_back(std::move(op));
    }
    all.after = sel;
    all.kind = ChangeKind::Other;
    apply(std::move(all));
}

bool DocView::layoutForExport(ui::Gfx& g) {
    if (!doc_) return false;
    spellCheck = false;
    invisibles = false;
    sel = Sel();
    highlights.clear();
    rev_++;
    relayout(g);
    return !pages_.empty();
}

void DocView::drawPageForExport(ui::Gfx& g, int i) {
    if (i < 0 || i >= (int)pages_.size()) return;
    exporting_ = true;
    drawPage(g, pages_[(size_t)i], 0, 0);
    exporting_ = false;
}

// ---------------------------------------------------------------- pictures and floats (ADR-0012)

namespace {
int32_t twOf(float dip) { return (int32_t)std::lround(dip * 15.0f); }   // DIP -> twips
}  // namespace

ID2D1Bitmap1* DocView::bitmapFor(uint64_t media) {
    auto it = bitmaps_.find(media);
    if (it != bitmaps_.end()) return it->second.Get();
    if (!drawDc_ || !doc_) return nullptr;
    auto m = doc_->media.find(media);
    ComPtr<ID2D1Bitmap1> bmp;
    if (m != doc_->media.end()) bmp = makeBitmap(drawDc_, m->second);
    ID2D1Bitmap1* raw = bmp.Get();
    bitmaps_[media] = std::move(bmp);   // a failed decode is remembered too
    return raw;
}

uint64_t DocView::mediaOfBitmap(ID2D1Bitmap* b) const {
    for (auto& [id, bmp] : bitmaps_)
        if (bmp.Get() == b) return id;
    return 0;
}

void DocView::drawInlineImage(uint64_t media, float x, float y, float w, float h) {
    if (!drawDc_) return;
    D2D1_RECT_F rc{x, y, x + w, y + h};
    if (ID2D1Bitmap1* bmp = bitmapFor(media)) {
        drawDc_->DrawBitmap(bmp, &rc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        return;
    }
    ComPtr<ID2D1SolidColorBrush> br;
    drawDc_->CreateSolidColorBrush({0.6f, 0.62f, 0.66f, 1.0f}, &br);
    drawDc_->DrawRectangle(rc, br.Get(), 0.75f);
    drawDc_->DrawLine({x, y}, {x + w, y + h}, br.Get(), 0.5f);
    drawDc_->DrawLine({x + w, y}, {x, y + h}, br.Get(), 0.5f);
}

void DocView::placeFloats() {
    placed_.clear();
    if (!doc_ || pages_.empty()) return;
    int count = (int)pages_.size();
    for (size_t fi = 0; fi < doc_->floats.size(); ++fi) {
        const Float& f = doc_->floats[fi];
        float w = tw(f.w), h = tw(f.h);
        if (f.rule == FloatRule::Here) {
            int bi = doc_->find(f.anchor);
            if (bi < 0) bi = 0;   // the anchor paragraph is gone: the picture stays at the start
            if ((size_t)bi >= blockFrags_.size() || blockFrags_[(size_t)bi].empty()) continue;
            auto [pi, fr] = blockFrags_[(size_t)bi].front();
            const Page& pg = pages_[(size_t)pi];
            float top = f.yFromPage ? 0 : pg.frags[(size_t)fr].y;
            placed_.push_back({(int)fi, pi, tw(f.x), top + tw(f.y), w, h});
            continue;
        }
        for (int pi = 0; pi < count; ++pi) {
            if (!floatOnPage(f, pi + 1, count)) continue;
            const Page& pg = pages_[(size_t)pi];
            float x = f.fromRight ? pg.w - tw(f.x) - w : tw(f.x);
            float y = f.fromBottom ? pg.h - tw(f.y) - h : tw(f.y);
            placed_.push_back({(int)fi, pi, x, y, w, h});
        }
    }
}

void DocView::drawFloats(ui::Gfx& g, const Page& p, int pageIdx, bool behind) {
    ID2D1DeviceContext* dc = g.dc();
    for (auto& pl : placed_) {
        if (pl.page != pageIdx) continue;
        const Float& f = doc_->floats[(size_t)pl.idx];
        if (f.behind != behind) continue;
        bool selected = !exporting_ && f.id == selFloat_;
        FloatPlace q = (selected && floatDrag_ && dragMoved_ && pageIdx == dragPage_) ? dragNow_ : pl;
        D2D1_RECT_F rc{q.x, q.y, q.x + q.w, q.y + q.h};
        if (ID2D1Bitmap1* bmp = bitmapFor(f.media)) dc->DrawBitmap(bmp, &rc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        else if (!exporting_) g.strokeRound({q.x, q.y, q.w, q.h}, 0, ui::rgb(0x9AA3B2), 1.0f / zoom_);
        if (!selected) continue;
        Color fc = ui::rgb(0x2F6FEB);
        g.strokeRound({q.x, q.y, q.w, q.h}, 0, fc, 1.2f / zoom_);
        float hs = 8 / zoom_;
        for (auto [hx, hy] : {std::pair{q.x, q.y}, {q.x + q.w, q.y}, {q.x + q.w, q.y + q.h}, {q.x, q.y + q.h}}) {
            g.fill({hx - hs / 2, hy - hs / 2, hs, hs}, ui::rgb(0xFFFFFF));
            g.strokeRound({hx - hs / 2, hy - hs / 2, hs, hs}, 0, fc, 1.0f / zoom_);
        }
        // "here": a small anchor mark at the paragraph it moves with
        if (f.rule == FloatRule::Here) {
            int bi = doc_->find(f.anchor);
            if (bi >= 0 && (size_t)bi < blockFrags_.size() && !blockFrags_[(size_t)bi].empty() && blockFrags_[(size_t)bi].front().first == pageIdx) {
                const Frag& fr = p.frags[(size_t)blockFrags_[(size_t)bi].front().second];
                float ax = std::max(4.0f, p.mL - 14), ay = fr.y + 2;
                g.ring(ax + 3, ay + 3, 2.2f, fc, 1.0f);
                g.line(ax + 3, ay + 5, ax + 3, ay + 11, fc, 1.0f);
                g.line(ax, ay + 9, ax + 3, ay + 11, fc, 1.0f);
                g.line(ax + 6, ay + 9, ax + 3, ay + 11, fc, 1.0f);
            }
        }
    }
}

int DocView::floatAt(float dx, float dy, int* page, int* handle) const {
    int best = -1;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {   // pictures over the text first, then those under it
        for (int k = (int)placed_.size() - 1; k >= 0; --k) {
            const FloatPlace& pl = placed_[(size_t)k];
            const Float& f = doc_->floats[(size_t)pl.idx];
            if (f.behind != (pass == 1)) continue;
            const Page& pg = pages_[(size_t)pl.page];
            float lx = dx - pageX(pg), ly = dy - pg.top;
            float hs = 6 / zoom_;
            int h = -1;
            if (f.id == selFloat_) {
                const float cx[4] = {pl.x, pl.x + pl.w, pl.x + pl.w, pl.x}, cy[4] = {pl.y, pl.y, pl.y + pl.h, pl.y + pl.h};
                for (int c = 0; c < 4; ++c)
                    if (std::fabs(lx - cx[c]) <= hs && std::fabs(ly - cy[c]) <= hs) h = c;
            }
            if (h >= 0 || (lx >= pl.x && lx <= pl.x + pl.w && ly >= pl.y && ly <= pl.y + pl.h)) {
                if (page) *page = pl.page;
                if (handle) *handle = h;
                best = k;
                break;
            }
        }
    }
    return best;
}

Float DocView::rerule(const Float& f, int page, float x, float y) const {
    Float n = f;
    const Page& pg = pages_[(size_t)page];
    float w = tw(f.w), h = tw(f.h);
    if (f.rule != FloatRule::Here) {
        n.x = twOf(f.fromRight ? pg.w - x - w : x);
        n.y = twOf(f.fromBottom ? pg.h - y - h : y);
        if (f.rule == FloatRule::Page) n.page = page + 1;
        return n;
    }
    // re-anchor to the paragraph that starts on this page at or above the picture (Word does the same)
    int anchor = -1, firstAfter = -1;
    float anchorY = 0, firstY = 0;
    for (size_t k = 0; k < pg.frags.size(); ++k) {
        const Frag& fr = pg.frags[k];
        const auto& bf = blockFrags_[(size_t)fr.block];
        if (bf.empty() || bf.front().first != page || bf.front().second != (int)k) continue;
        if (fr.y <= y + 0.5f) { anchor = fr.block; anchorY = fr.y; }
        else if (firstAfter < 0) { firstAfter = fr.block; firstY = fr.y; }
    }
    if (anchor < 0 && firstAfter >= 0) { anchor = firstAfter; anchorY = firstY; }
    if (anchor < 0) {
        // the page only continues a paragraph from the page before: stays on this page by number
        n.rule = FloatRule::Page;
        n.page = page + 1;
        n.fromRight = n.fromBottom = false;
        n.x = twOf(x);
        n.y = twOf(y);
        return n;
    }
    n.anchor = doc_->blocks[(size_t)anchor].id;
    n.yFromPage = false;
    n.x = twOf(x);
    n.y = twOf(y - anchorY);
    return n;
}

bool DocView::imageSelected(int* block, int* off) const {
    if (!doc_ || sel.empty() || sel.anchor.block != sel.focus.block) return false;
    Pos a = sel.start(), e = sel.end();
    if (e.off - a.off != 1 || a.block < 0 || a.block >= (int)doc_->blocks.size()) return false;
    const Block& b = doc_->blocks[(size_t)a.block];
    if (!b.isText() || a.off >= b.length() || b.text[(size_t)a.off] != kObject) return false;
    int acc = 0;
    for (auto& r : b.runs) {
        if (a.off < acc + r.len) {
            if (!r.fmt.img) return false;
            break;
        }
        acc += r.len;
    }
    if (block) *block = a.block;
    if (off) *off = a.off;
    return true;
}

bool DocView::imageRect(Pos p, float& x, float& y, float& w, float& h) {
    if (!doc_ || p.block < 0 || p.block >= (int)doc_->blocks.size() || (size_t)p.block >= blockFrags_.size()) return false;
    const Block& b = doc_->blocks[(size_t)p.block];
    auto it = cache_.find(b.id);
    if (it == cache_.end() || !it->second.layout || blockFrags_[(size_t)p.block].empty()) return false;
    ParaLayout& L = it->second;
    CharFmt f;
    int acc = 0;
    for (auto& r : b.runs) {
        if (p.off < acc + r.len) { f = r.fmt; break; }
        acc += r.len;
    }
    if (!f.img) return false;
    float iw = tw(f.imgW), ih = tw(f.imgH), maxW = L.layout->GetMaxWidth();
    if (iw > maxW) { ih *= maxW / iw; iw = maxW; }
    FLOAT cx = 0, cy = 0;
    DWRITE_HIT_TEST_METRICS m{};
    L.layout->HitTestTextPosition(L.lp(p.off), FALSE, &cx, &cy, &m);
    int line = 0;
    for (size_t k = 0; k < L.lineStart.size(); ++k)
        if ((int)L.lineStart[k] <= (int)L.lp(p.off)) line = (int)k;
    for (auto& [pi, fi] : blockFrags_[(size_t)p.block]) {
        const Page& pg = pages_[(size_t)pi];
        const Frag& fr = pg.frags[(size_t)fi];
        if (line >= fr.line0 && line < std::max(fr.line1, fr.line0 + 1)) {
            float oy = fr.y - L.lineTop[(size_t)fr.line0];
            x = pageX(pg) + pg.mL + fr.x + L.indentL + cx;
            y = pg.top + oy + L.lineTop[(size_t)line] + L.lineBase[(size_t)line] - ih;
            w = iw;
            h = ih;
            return true;
        }
    }
    return false;
}

bool DocView::floatMouse(ui::Ctx& c, const Rect& r) {
    auto& in = c.in;
    float dx = (in.mx - r.x) / zoom_, dy = scrollY_ + (in.my - r.y) / zoom_;
    // a picture being moved or resized
    if (floatDrag_) {
        const Float* f = selectedFloat();
        if (!f) { floatDrag_ = 0; return false; }
        float ddx = dx - dragX0_, ddy = dy - dragY0_;
        if (std::fabs(ddx) + std::fabs(ddy) > 2 / zoom_) dragMoved_ = true;
        FloatPlace q = dragStart_;
        if (floatDrag_ == 1) {
            q.x += ddx;
            q.y += ddy;
            c.cursor = ui::Cursor::SizeAll;
        } else {
            float aspect = dragStart_.w / std::max(1.0f, dragStart_.h);
            bool left = dragCorner_ == 0 || dragCorner_ == 3, top = dragCorner_ == 0 || dragCorner_ == 1;
            float nw = std::max(8.0f, dragStart_.w + (left ? -ddx : ddx));
            float nh = nw / aspect;
            q.w = nw;
            q.h = nh;
            if (left) q.x = dragStart_.x + dragStart_.w - nw;
            if (top) q.y = dragStart_.y + dragStart_.h - nh;
            c.cursor = ui::Cursor::SizeNWSE;
        }
        dragNow_ = q;
        c.repaint = true;
        if (!in.down) {
            floatDrag_ = 0;
            if (dragMoved_) {
                std::vector<Float> fl = doc_->floats;
                for (auto& x : fl) {
                    if (x.id != selFloat_) continue;
                    x.w = twOf(q.w);
                    x.h = twOf(q.h);
                    x = rerule(x, dragPage_, q.x, q.y);
                }
                apply(editFloats(*doc_, std::move(fl)));
            }
            dragMoved_ = false;
        }
        return true;
    }
    // an inline picture being resized from a corner
    if (imgDrag_) {
        float ddx = dx - dragX0_;
        bool left = imgDrag_ == 1 || imgDrag_ == 4;
        float aspect = imgW0_ / std::max(1.0f, imgH0_);
        imgW_ = std::max(8.0f, imgW0_ + (left ? -ddx : ddx));
        imgH_ = imgW_ / aspect;
        c.cursor = ui::Cursor::SizeNWSE;
        c.repaint = true;
        if (!in.down) {
            int32_t nw = twOf(imgW_), nh = twOf(imgH_);
            imgDrag_ = 0;
            Sel s({imgPos_.block, imgPos_.off}, {imgPos_.block, imgPos_.off + 1});
            Sel keep = sel;
            apply(editCharFmt(*doc_, s, [&](CharFmt& f) { if (f.img) { f.imgW = nw; f.imgH = nh; } }));
            sel = keep;
        }
        return true;
    }
    bool over = c.mouseOver(r) && c.interactive() && !(in.mx > r.r() - 12);
    if (!over) return false;
    // handles of a selected inline picture
    int ib = 0, io = 0;
    float ix, iy, iw, ih;
    if (imageSelected(&ib, &io) && imageRect({ib, io}, ix, iy, iw, ih)) {
        const float cx[4] = {ix, ix + iw, ix + iw, ix}, cy[4] = {iy, iy, iy + ih, iy + ih};
        float hs = 6 / zoom_;
        for (int k = 0; k < 4; ++k) {
            if (std::fabs(dx - cx[k]) > hs || std::fabs(dy - cy[k]) > hs) continue;
            c.cursor = ui::Cursor::SizeNWSE;
            if (in.pressed) {
                imgDrag_ = k + 1;
                imgPos_ = {ib, io};
                imgW0_ = imgW_ = iw;
                imgH0_ = imgH_ = ih;
                dragX0_ = dx;
                dragY0_ = dy;
                c.consumeMouse();
            }
            return true;
        }
    }
    int page = -1, handle = -1;
    int k = floatAt(dx, dy, &page, &handle);
    if (k >= 0) c.cursor = handle >= 0 ? ui::Cursor::SizeNWSE : ui::Cursor::SizeAll;
    if (in.pressed) {
        if (k >= 0) {
            const FloatPlace& pl = placed_[(size_t)k];
            selFloat_ = doc_->floats[(size_t)pl.idx].id;
            floatDrag_ = handle >= 0 ? 2 : 1;
            dragCorner_ = std::max(0, handle);
            dragPage_ = pl.page;
            dragX0_ = dx;
            dragY0_ = dy;
            // page coordinates of the press, relative to the page the picture is on
            dragStart_ = dragNow_ = pl;
            dragMoved_ = false;
            c.focus = 0;
            c.consumeMouse();
            return true;
        }
        // a click on a picture in the text selects it
        Pos p = hit(dx, dy);
        for (int cand : {p.off, p.off - 1}) {
            if (cand < 0) continue;
            float x, y, w, h;
            if (imageRect({p.block, cand}, x, y, w, h) && dx >= x && dx <= x + w && dy >= y && dy <= y + h) {
                selFloat_ = 0;
                setSelection(Sel({p.block, cand}, {p.block, cand + 1}), false);
                c.focus = 0;
                c.consumeMouse();
                return true;
            }
        }
        selFloat_ = 0;   // a click elsewhere drops the picture selection
    }
    if (in.rpressed && k >= 0) {
        selFloat_ = doc_->floats[(size_t)placed_[(size_t)k].idx].id;
        floatMenu_ = true;
        floatMenuX_ = in.mx;
        floatMenuY_ = in.my;
        in.rpressed = false;
        return true;
    }
    return false;
}

bool DocView::floatKeys(ui::Ctx& c) {
    if (!selFloat_ || !selectedFloat()) { selFloat_ = 0; return false; }
    auto& in = c.in;
    std::vector<unsigned> rest;
    bool any = false;
    for (unsigned k : in.keys) {
        float step = (in.shift ? 5.0f : 0.5f) * 1440.0f / 25.4f;   // mm in twips
        int mx = 0, my = 0;
        switch (k) {
            case VK_LEFT: mx = -1; break;
            case VK_RIGHT: mx = 1; break;
            case VK_UP: my = -1; break;
            case VK_DOWN: my = 1; break;
            case VK_DELETE:
            case VK_BACK: deleteFloat(); any = true; continue;
            case VK_ESCAPE: selFloat_ = 0; any = true; continue;
            default: rest.push_back(k); continue;
        }
        std::vector<Float> fl = doc_->floats;
        for (auto& f : fl) {
            if (f.id != selFloat_) continue;
            int32_t sx = (int32_t)std::lround(mx * step), sy = (int32_t)std::lround(my * step);
            f.x += (f.rule != FloatRule::Here && f.fromRight) ? -sx : sx;
            f.y += (f.rule != FloatRule::Here && f.fromBottom) ? -sy : sy;
        }
        apply(editFloats(*doc_, std::move(fl)));
        any = true;
    }
    in.keys = rest;
    return any && in.keys.empty();
}

const Float* DocView::selectedFloat() const {
    if (!selFloat_ || !doc_) return nullptr;
    for (auto& f : doc_->floats) if (f.id == selFloat_) return &f;
    return nullptr;
}

bool DocView::selectedFloatRect(Rect& screen) const {
    if (!floatScreenValid_ || !selectedFloat()) return false;
    screen = floatScreen_;
    return true;
}

bool DocView::wantsFloatMenu(float& x, float& y) {
    if (!floatMenu_) return false;
    floatMenu_ = false;
    x = floatMenuX_;
    y = floatMenuY_;
    return true;
}

void DocView::insertImage(const Media& m) {
    if (!doc_ || m.data.empty()) return;
    uint64_t id = doc_->addMedia(m);
    if (onMedia) onMedia(doc_->media[id]);
    // 96 dpi like Word for pixel pictures; never wider than the column or taller than most of the page
    float w = m.pxW > 0 ? (float)m.pxW : 200, h = m.pxH > 0 ? (float)m.pxH : 150;
    float maxW = 400, maxH = 600;
    int pi = currentPage() - 1;
    if (pi >= 0 && pi < (int)pages_.size()) {
        const Page& pg = pages_[(size_t)pi];
        maxW = pg.w - pg.mL - pg.mR;
        maxH = (pg.h - pg.mT - pg.mB) * 0.6f;
    }
    float s = std::min({1.0f, maxW / w, maxH / h});
    CharFmt f = caretFormat();
    f.img = id;
    f.imgW = twOf(w * s);
    f.imgH = twOf(h * s);
    f.link.clear();
    apply(editInsertText(*doc_, sel, Text(1, kObject), &f));
}

void DocView::addFloat(const Media& m, uint8_t kind, const std::string& name, int32_t wTw, int32_t hTw) {
    if (!doc_ || m.data.empty()) return;
    uint64_t id = doc_->addMedia(m);
    if (onMedia) onMedia(doc_->media[id]);
    Float f;
    f.id = doc_->newId();
    f.kind = kind;
    f.media = id;
    f.name = name;
    f.w = std::max<int32_t>(60, wTw);
    f.h = std::max<int32_t>(60, hTw);
    if (!pages_.empty()) {
        // a scan saved with a page-sized width would cover the whole sheet: at most half the text column
        const Page& pg0 = pages_[(size_t)std::clamp(readOnly ? visiblePage() : currentPage() - 1, 0, (int)pages_.size() - 1)];
        int32_t maxW = std::max<int32_t>(600, twOf((pg0.w - pg0.mL - pg0.mR) * 0.5f));
        if (f.w > maxW) {
            f.h = std::max<int32_t>(60, (int32_t)((int64_t)f.h * maxW / f.w));
            f.w = maxW;
        }
    }
    Pos p = clampPos(*doc_, sel.focus);
    f.rule = FloatRule::Here;
    f.anchor = doc_->blocks[(size_t)p.block].id;
    // centred in the column, at the top of the caret's paragraph (the signature line, usually)
    int pi = currentPage() - 1;
    if (pi >= 0 && pi < (int)pages_.size()) {
        const Page& pg = pages_[(size_t)pi];
        f.x = twOf(pg.mL + (pg.w - pg.mL - pg.mR - tw(f.w)) / 2);
    } else {
        f.x = 1134 + 2000;
    }
    f.y = -f.h / 3;
    if (readOnly) {
        // PDF: on the page in view, in its lower right part where signatures usually go
        int vp = visiblePage();
        if (vp >= 0 && vp < (int)pages_.size()) {
            const Page& pg = pages_[(size_t)vp];
            f.rule = FloatRule::Page;
            f.page = vp + 1;
            f.x = std::max<int32_t>(0, twOf(pg.w) - f.w - twOf(pg.w * 0.12f));
            f.y = std::max<int32_t>(0, twOf(pg.h) - f.h - twOf(pg.h * 0.18f));
        }
    }
    std::vector<Float> fl = doc_->floats;
    fl.push_back(f);
    apply(editFloats(*doc_, std::move(fl)));
    selFloat_ = f.id;
    scrollToFloat_ = 3;
}

void DocView::setFloatRule(FloatRule rule, const std::string& pages) {
    const Float* cur = selectedFloat();
    if (!cur) return;
    // where the picture is now: the placement on the page in view, else the first one
    float mid = scrollY_ + view_.h / zoom_ / 2;
    const FloatPlace* at = nullptr;
    for (auto& pl : placed_) {
        if (doc_->floats[(size_t)pl.idx].id != selFloat_) continue;
        const Page& pg = pages_[(size_t)pl.page];
        if (!at || (mid >= pg.top && mid <= pg.top + pg.h)) at = &pl;
    }
    Float n = *cur;
    n.rule = rule;
    n.pages = rule == FloatRule::List ? pages : std::string();
    if (at) {
        if (rule == FloatRule::Here) {
            n.fromRight = n.fromBottom = false;
            n = rerule(n, at->page, at->x, at->y);
        } else {
            const Page& pg = pages_[(size_t)at->page];
            n.page = at->page + 1;
            n.x = twOf(n.fromRight ? pg.w - at->x - at->w : at->x);
            n.y = twOf(n.fromBottom ? pg.h - at->y - at->h : at->y);
        }
    }
    std::vector<Float> fl = doc_->floats;
    for (auto& f : fl) if (f.id == selFloat_) f = n;
    apply(editFloats(*doc_, std::move(fl)));
}

void DocView::setFloatFromCorner(bool on) {
    const Float* cur = selectedFloat();
    if (!cur || cur->rule == FloatRule::Here) return;
    const FloatPlace* at = nullptr;
    for (auto& pl : placed_) if (doc_->floats[(size_t)pl.idx].id == selFloat_) { at = &pl; break; }
    Float n = *cur;
    n.fromRight = n.fromBottom = on;
    if (at) {
        const Page& pg = pages_[(size_t)at->page];
        n.x = twOf(on ? pg.w - at->x - at->w : at->x);
        n.y = twOf(on ? pg.h - at->y - at->h : at->y);
    }
    std::vector<Float> fl = doc_->floats;
    for (auto& f : fl) if (f.id == selFloat_) f = n;
    apply(editFloats(*doc_, std::move(fl)));
}

void DocView::setFloatBehind(bool behind) {
    std::vector<Float> fl = doc_->floats;
    for (auto& f : fl) if (f.id == selFloat_) f.behind = behind;
    apply(editFloats(*doc_, std::move(fl)));
}

void DocView::setFloatSize(int32_t wTw, int32_t hTw) {
    std::vector<Float> fl = doc_->floats;
    for (auto& f : fl)
        if (f.id == selFloat_) {
            f.w = std::max<int32_t>(30, wTw);
            f.h = std::max<int32_t>(30, hTw);
        }
    apply(editFloats(*doc_, std::move(fl)));
}

void DocView::resetFloatSize() {
    const Float* cur = selectedFloat();
    if (!cur) return;
    auto m = doc_->media.find(cur->media);
    if (m == doc_->media.end() || m->second.pxW <= 0) return;
    float w = (float)m->second.pxW, h = (float)m->second.pxH;
    if (cur->kind == 1) {
        // a facsimile keeps 40 mm width by default (ADR-0012) unless the scan says otherwise
        float s = (40.0f / 25.4f * 96.0f) / w;
        w *= s;
        h *= s;
    }
    setFloatSize(twOf(w), twOf(h));
}

void DocView::deleteFloat() {
    if (!selectedFloat()) return;
    std::vector<Float> fl;
    for (auto& f : doc_->floats) if (f.id != selFloat_) fl.push_back(f);
    selFloat_ = 0;
    apply(editFloats(*doc_, std::move(fl)));
}

void DocView::resetImageSize() {
    int b, o;
    if (!imageSelected(&b, &o)) return;
    Sel keep = sel;
    apply(editCharFmt(*doc_, sel, [&](CharFmt& f) {
        auto m = doc_->media.find(f.img);
        if (m == doc_->media.end() || m->second.pxW <= 0) return;
        f.imgW = m->second.pxW * 15;
        f.imgH = m->second.pxH * 15;
    }));
    sel = keep;
}

void DocView::imageToFloat() {
    int b, o;
    float x, y, w, h;
    if (!imageSelected(&b, &o) || !imageRect({b, o}, x, y, w, h)) return;
    CharFmt f;
    int acc = 0;
    for (auto& r : doc_->blocks[(size_t)b].runs) {
        if (o < acc + r.len) { f = r.fmt; break; }
        acc += r.len;
    }
    int pi = blockFrags_[(size_t)b].front().first;
    const Page& pg = pages_[(size_t)pi];
    Float fl;
    fl.id = doc_->newId();
    fl.media = f.img;
    fl.w = twOf(w);
    fl.h = twOf(h);
    fl.rule = FloatRule::Here;
    fl = rerule(fl, pi, x - pageX(pg), y - pg.top);
    Change ch = editDelete(*doc_, sel, 1, false);
    std::vector<Float> all = doc_->floats;
    all.push_back(fl);
    Change c2 = editFloats(*doc_, std::move(all));
    for (auto& op : c2.ops) ch.ops.push_back(std::move(op));
    apply(std::move(ch));
    selFloat_ = fl.id;
}

void DocView::floatToInline() {
    const Float* cur = selectedFloat();
    if (!cur) return;
    Float f = *cur;
    std::vector<Float> fl;
    for (auto& x : doc_->floats) if (x.id != f.id) fl.push_back(x);
    selFloat_ = 0;
    Change ch = editFloats(*doc_, std::move(fl));
    CharFmt cf = caretFormat();
    cf.img = f.media;
    cf.imgW = f.w;
    cf.imgH = f.h;
    cf.link.clear();
    Sel s = Sel(clampPos(*doc_, sel.focus));
    Change c2 = editInsertText(*doc_, s, Text(1, kObject), &cf);
    for (auto& op : c2.ops) ch.ops.push_back(std::move(op));
    ch.before = sel;
    ch.after = c2.after;
    apply(std::move(ch));
}

std::vector<int> DocView::missingListPages() const {
    std::vector<int> out;
    const Float* f = selectedFloat();
    if (!f || f->rule != FloatRule::List) return out;
    for (int p : parsePageList(f->pages)) if (p > (int)pages_.size()) out.push_back(p);
    return out;
}

std::vector<DocView::PagePlacement> DocView::pagePlacements() const {
    std::vector<PagePlacement> out;
    for (auto& pl : placed_) {
        const Float& f = doc_->floats[(size_t)pl.idx];
        if (f.rule == FloatRule::Here || f.rule == FloatRule::All || f.rule == FloatRule::AllButFirst) continue;
        const Page& pg = pages_[(size_t)pl.page];
        int block = -1;
        for (size_t k = 0; k < pg.frags.size() && block < 0; ++k) {
            const Frag& fr = pg.frags[k];
            const auto& bf = blockFrags_[(size_t)fr.block];
            if (!bf.empty() && bf.front().first == pl.page && bf.front().second == (int)k && doc_->blocks[(size_t)fr.block].isText()) block = fr.block;
        }
        if (block < 0 && !pg.frags.empty()) block = pg.frags.front().block;
        if (block >= 0) out.push_back({f.id, pl.page + 1, (size_t)block});
    }
    return out;
}

int DocView::visiblePage() const {
    float mid = scrollY_ + view_.h / zoom_ / 2;
    for (size_t i = 0; i < pages_.size(); ++i)
        if (mid < pages_[i].top + pages_[i].h + kPageGap / 2) return (int)i;
    return pages_.empty() ? -1 : (int)pages_.size() - 1;
}

}  // namespace sc::editor
