// Pictures on Windows: WIC, Direct2D bitmaps, clipboard (ADR-0012).
#include "editor/images.h"

#include <wincodec.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sc::editor {

namespace {

IWICImagingFactory* wic() {
    static ComPtr<IWICImagingFactory> f;
    if (!f) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f.Get();
}

ComPtr<IWICBitmapSource> sourceOf(const Bytes& data) {
    IWICImagingFactory* f = wic();
    if (!f || data.empty()) return {};
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(data.data(), (UINT)data.size()));
    if (!st) return {};
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(f->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return {};
    ComPtr<IWICBitmapSource> src;
    frame.As(&src);
    return src;
}

bool rgbaOf(IWICBitmapSource* src, img::Rgba& out) {
    IWICImagingFactory* f = wic();
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateFormatConverter(&conv))) return false;
    if (FAILED(conv->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    if (!w || !h || w > 30000 || h > 30000) return false;
    out.w = (int)w;
    out.h = (int)h;
    out.px.resize((size_t)w * h * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)out.px.size(), out.px.data()));
}

}  // namespace

bool decodeImage(const Bytes& data, img::Rgba& out) {
    out = {};
    if (img::decodePng(data, out)) return true;
    ComPtr<IWICBitmapSource> src = sourceOf(data);
    return src && rgbaOf(src.Get(), out);
}

Bytes encodeJpeg(const img::Rgba& im, float quality) {
    IWICImagingFactory* f = wic();
    if (!f || im.empty()) return {};
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(nullptr, 0));
    ComPtr<IWICBitmapEncoder> enc;
    if (!st || FAILED(f->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) || FAILED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache))) return {};
    ComPtr<IWICBitmapFrameEncode> fr;
    ComPtr<IPropertyBag2> props;
    if (FAILED(enc->CreateNewFrame(&fr, &props))) return {};
    PROPBAG2 opt{};
    opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_R4;
    v.fltVal = quality;
    props->Write(1, &opt, &v);
    if (FAILED(fr->Initialize(props.Get()))) return {};
    fr->SetSize((UINT)im.w, (UINT)im.h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    fr->SetPixelFormat(&fmt);
    std::vector<BYTE> bgr((size_t)im.w * im.h * 3);
    for (size_t i = 0, j = 0; i < im.px.size(); i += 4, j += 3) {
        // flatten on white: JPEG has no transparency
        float a = im.px[i + 3] / 255.0f;
        bgr[j] = (BYTE)std::lround(im.px[i + 2] * a + 255 * (1 - a));
        bgr[j + 1] = (BYTE)std::lround(im.px[i + 1] * a + 255 * (1 - a));
        bgr[j + 2] = (BYTE)std::lround(im.px[i] * a + 255 * (1 - a));
    }
    if (FAILED(fr->WritePixels((UINT)im.h, (UINT)im.w * 3, (UINT)bgr.size(), bgr.data())) || FAILED(fr->Commit()) || FAILED(enc->Commit())) return {};
    STATSTG ss{};
    st->Stat(&ss, STATFLAG_NONAME);
    Bytes out((size_t)ss.cbSize.QuadPart);
    LARGE_INTEGER zero{};
    st->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG got = 0;
    st->Read(out.data(), (ULONG)out.size(), &got);
    out.resize(got);
    return out;
}

static void rotate(img::Rgba& im, int orientation) {
    if (orientation <= 1 || orientation > 8) return;
    img::Rgba o;
    bool swap = orientation >= 5;
    o.w = swap ? im.h : im.w;
    o.h = swap ? im.w : im.h;
    o.px.resize(im.px.size());
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            int nx = x, ny = y;
            switch (orientation) {
                case 2: nx = im.w - 1 - x; break;
                case 3: nx = im.w - 1 - x; ny = im.h - 1 - y; break;
                case 4: ny = im.h - 1 - y; break;
                case 5: nx = y; ny = x; break;
                case 6: nx = im.h - 1 - y; ny = x; break;
                case 7: nx = im.h - 1 - y; ny = im.w - 1 - x; break;
                case 8: nx = y; ny = im.w - 1 - x; break;
            }
            memcpy(o.at(nx, ny), im.at(x, y), 4);
        }
    im = std::move(o);
}

bool toMedia(const Bytes& data, doc::Media& out) {
    img::Info info;
    img::probe(data, info);
    out = {};
    if (info.mime == "image/png") {
        out.mime = info.mime;
        out.data = data;
        out.pxW = info.w;
        out.pxH = info.h;
        return info.w > 0;
    }
    if (info.mime == "image/jpeg") {
        int orient = 1;
        Bytes clean = img::stripJpeg(data, &orient);
        if (orient > 1) {
            img::Rgba im;
            if (!decodeImage(data, im)) return false;
            rotate(im, orient);
            clean = encodeJpeg(im);
            if (clean.empty()) return false;
            img::probe(clean, info);
        }
        out.mime = "image/jpeg";
        out.data = std::move(clean);
        out.pxW = info.w;
        out.pxH = info.h;
        return info.w > 0;
    }
    img::Rgba im;
    if (!decodeImage(data, im)) return false;
    out.mime = "image/png";
    out.data = img::encodePng(im);
    out.pxW = im.w;
    out.pxH = im.h;
    return !out.data.empty();
}

ComPtr<ID2D1Bitmap1> makeBitmap(ID2D1DeviceContext* dc, const img::Rgba& src) {
    if (!dc || src.empty()) return {};
    std::vector<BYTE> bgra(src.px.size());
    for (size_t i = 0; i < src.px.size(); i += 4) {
        unsigned a = src.px[i + 3];
        bgra[i] = (BYTE)(src.px[i + 2] * a / 255);
        bgra[i + 1] = (BYTE)(src.px[i + 1] * a / 255);
        bgra[i + 2] = (BYTE)(src.px[i] * a / 255);
        bgra[i + 3] = (BYTE)a;
    }
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(dc->CreateBitmap(D2D1::SizeU((UINT32)src.w, (UINT32)src.h), bgra.data(), (UINT32)src.w * 4, &bp, &bmp))) return {};
    return bmp;
}

ComPtr<ID2D1Bitmap1> makeBitmap(ID2D1DeviceContext* dc, const doc::Media& m, int maxSide) {
    img::Rgba im;
    if (!decodeImage(m.data, im)) return {};
    img::limitSize(im, maxSide);
    return makeBitmap(dc, im);
}

bool clipboardHasImage() {
    static UINT png = RegisterClipboardFormatW(L"PNG");
    return IsClipboardFormatAvailable(png) || IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB);
}

bool clipboardImage(HWND owner, Bytes& out) {
    static UINT png = RegisterClipboardFormatW(L"PNG");
    out.clear();
    if (!OpenClipboard(owner)) return false;
    auto grab = [&](UINT fmt) -> Bytes {
        Bytes b;
        HANDLE h = GetClipboardData(fmt);
        if (!h) return b;
        const BYTE* p = static_cast<const BYTE*>(GlobalLock(h));
        if (p) b.assign(p, p + GlobalSize(h));
        GlobalUnlock(h);
        return b;
    };
    Bytes data = grab(png);
    bool dib = false;
    if (data.empty()) { data = grab(CF_DIBV5); dib = !data.empty(); }
    if (data.empty()) { data = grab(CF_DIB); dib = !data.empty(); }
    CloseClipboard();
    if (data.empty()) return false;
    if (!dib) { out = std::move(data); return true; }
    // a DIB is a BMP file without its 14-byte file header
    if (data.size() < sizeof(BITMAPINFOHEADER)) return false;
    const BITMAPINFOHEADER* bi = reinterpret_cast<const BITMAPINFOHEADER*>(data.data());
    DWORD colors = bi->biClrUsed ? bi->biClrUsed : (bi->biBitCount <= 8 ? (1u << bi->biBitCount) : 0);
    DWORD off = 14 + bi->biSize + colors * 4 + (bi->biCompression == BI_BITFIELDS && bi->biSize == sizeof(BITMAPINFOHEADER) ? 12 : 0);
    Bytes bmp(14);
    bmp[0] = 'B';
    bmp[1] = 'M';
    DWORD total = (DWORD)(14 + data.size());
    memcpy(&bmp[2], &total, 4);
    memcpy(&bmp[10], &off, 4);
    bmp.insert(bmp.end(), data.begin(), data.end());
    img::Rgba im;
    if (!decodeImage(bmp, im)) return false;
    // 32-bit DIBs from many programs carry a zero alpha channel: treat as opaque
    bool anyAlpha = false;
    for (size_t i = 3; i < im.px.size(); i += 4) if (im.px[i]) { anyAlpha = true; break; }
    if (!anyAlpha) for (size_t i = 3; i < im.px.size(); i += 4) im.px[i] = 255;
    out = img::encodePng(im);
    return !out.empty();
}

bool readFileBytes(const std::wstring& path, Bytes& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    if (sz.QuadPart > (1LL << 30)) { CloseHandle(f); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    BOOL ok = out.empty() || ReadFile(f, out.data(), (DWORD)out.size(), &got, nullptr);
    CloseHandle(f);
    out.resize(got);
    return ok;
}

}  // namespace sc::editor
