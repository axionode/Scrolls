// Windows.Data.Pdf from plain Win32 (ADR-0024). The few WinRT interfaces needed are declared here by hand:
// MinGW ships no projection for Windows.Data.Pdf. Activation and the native renderer are loaded at run time.
#include "editor/pdfrender.h"

#include <dxgi.h>
#include <inspectable.h>
#include <shcore.h>
#include <shlwapi.h>

#include <algorithm>
#include <list>
#include <vector>

namespace sc::editor {

using Microsoft::WRL::ComPtr;

// Not an anonymous namespace on purpose: GCC sees that nothing in this file implements these interfaces
// and, for types with internal linkage, concludes that every call through them is unreachable. It then
// dropped the whole success path of load() and the app crashed on opening any PDF.
namespace pdfwinrt {

typedef struct HSTRING__* HSTR;

struct IPdfDocumentStaticsX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileAsync(IUnknown* file, IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileWithPasswordAsync(IUnknown* file, HSTR password, IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromStreamAsync(IUnknown* stream, IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromStreamWithPasswordAsync(IUnknown* stream, HSTR password, IUnknown** op) = 0;
};
struct IPdfDocumentX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetPage(UINT32 index, IUnknown** page) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PageCount(UINT32* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPasswordProtected(boolean* value) = 0;
};
// IAsyncOperation<PdfDocument>: only the slot after put_Completed and get_Completed is used
struct IAsyncOpX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IUnknown** result) = 0;
};
struct IAsyncInfoX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(int* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* code) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};
struct PDF_RENDER_PARAMS_X {
    D2D1_RECT_F SourceRect;
    UINT32 DestinationWidth;
    UINT32 DestinationHeight;
    D2D1_COLOR_F BackgroundColor;
    BOOLEAN IgnoreHighContrast;
};
struct IPdfRendererNativeX : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE RenderPageToSurface(IUnknown* page, IDXGISurface* surface, POINT offset, PDF_RENDER_PARAMS_X* params) = 0;
    virtual HRESULT STDMETHODCALLTYPE RenderPageToDeviceContext(IUnknown* page, ID2D1DeviceContext* dc, PDF_RENDER_PARAMS_X* params) = 0;
};

const GUID IID_PdfStatics = {0x433A0B5F, 0xC007, 0x4788, {0x90, 0xF2, 0x08, 0x14, 0x3D, 0x92, 0x25, 0x99}};
const GUID IID_PdfDocument = {0xAC7EBEDD, 0x80FA, 0x4089, {0x84, 0x6E, 0x81, 0xB7, 0x7F, 0xF5, 0xA8, 0x6C}};
const GUID IID_AsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_RandomAccessStream = {0x905A0FE1, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
const GUID IID_PdfRendererNative = {0x7d9dcd91, 0xd277, 0x4947, {0x85, 0x27, 0x07, 0xa0, 0xda, 0xed, 0xa9, 0x4a}};

typedef HRESULT(WINAPI* RoGetActivationFactoryFn)(HSTR, REFIID, void**);
typedef HRESULT(WINAPI* WindowsCreateStringFn)(LPCWSTR, UINT32, HSTR*);
typedef HRESULT(WINAPI* WindowsDeleteStringFn)(HSTR);
typedef HRESULT(WINAPI* PdfCreateRendererFn)(IDXGIDevice*, IPdfRendererNativeX**);

}  // namespace pdfwinrt
using namespace pdfwinrt;

struct PdfRender::Impl {
    ComPtr<IPdfDocumentX> doc;
    ComPtr<IPdfRendererNativeX> renderer;
    ComPtr<ID2D1DeviceContext> dc;          // our own context on the editor's device: renders while a frame is open
    int devGen = -1;
    struct Cached { float scale = 0; ComPtr<ID2D1Bitmap1> bmp; };
    std::map<int, Cached> cache;
    std::list<int> lru;
};

PdfRender::PdfRender() : impl_(std::make_unique<Impl>()) {}
PdfRender::~PdfRender() = default;

bool PdfRender::load(const Bytes& pdf) {
    HMODULE combase = LoadLibraryW(L"combase.dll");
    if (!combase) return false;
    auto roGet = reinterpret_cast<RoGetActivationFactoryFn>(GetProcAddress(combase, "RoGetActivationFactory"));
    auto mkStr = reinterpret_cast<WindowsCreateStringFn>(GetProcAddress(combase, "WindowsCreateString"));
    auto delStr = reinterpret_cast<WindowsDeleteStringFn>(GetProcAddress(combase, "WindowsDeleteString"));
    if (!roGet || !mkStr || !delStr) return false;
    const wchar_t* cls = L"Windows.Data.Pdf.PdfDocument";
    HSTR name = nullptr;
    if (FAILED(mkStr(cls, (UINT32)wcslen(cls), &name))) return false;
    ComPtr<IPdfDocumentStaticsX> statics;
    HRESULT hr = roGet(name, IID_PdfStatics, reinterpret_cast<void**>(statics.GetAddressOf()));
    delStr(name);
    if (FAILED(hr) || !statics) return false;
    ComPtr<IStream> mem;
    mem.Attach(SHCreateMemStream(pdf.data(), (UINT)pdf.size()));
    if (!mem) return false;
    ComPtr<IUnknown> ras;
    if (FAILED(CreateRandomAccessStreamOverStream(mem.Get(), BSOS_DEFAULT, IID_RandomAccessStream, reinterpret_cast<void**>(ras.GetAddressOf())))) return false;
    ComPtr<IUnknown> opUnk;
    if (FAILED(statics->LoadFromStreamAsync(ras.Get(), &opUnk)) || !opUnk) return false;
    ComPtr<IAsyncInfoX> info;
    if (FAILED(opUnk->QueryInterface(IID_AsyncInfo, reinterpret_cast<void**>(info.GetAddressOf())))) return false;
    // the operation completes on the thread pool; a short wait is enough for documents people open by hand
    int status = 0;
    for (int k = 0; k < 6000; ++k) {
        info->get_Status(&status);
        if (status != 0) break;
        Sleep(5);
    }
    if (status != 1) return false;
    IAsyncOpX* op = reinterpret_cast<IAsyncOpX*>(opUnk.Get());
    ComPtr<IUnknown> result;
    if (FAILED(op->GetResults(&result)) || !result) return false;
    if (FAILED(result->QueryInterface(IID_PdfDocument, reinterpret_cast<void**>(impl_->doc.GetAddressOf())))) return false;
    UINT32 n = 0;
    impl_->doc->get_PageCount(&n);
    pages_ = (int)n;
    return n > 0;
}

void PdfRender::clear() {
    impl_->cache.clear();
    impl_->lru.clear();
}

ID2D1Bitmap1* PdfRender::page(ui::Gfx& g, int index, float wDip, float hDip, float scale) {
    Impl& m = *impl_;
    if (!m.doc || index < 0 || index >= pages_ || !g.dc()) return nullptr;
    if (m.devGen != g.generation()) {
        // a new device: everything made on the old one is gone
        m.cache.clear();
        m.lru.clear();
        m.renderer.Reset();
        m.dc.Reset();
        m.devGen = g.generation();
    }
    scale = std::clamp(scale, 0.25f, 4.0f);
    auto it = m.cache.find(index);
    if (it != m.cache.end() && it->second.bmp && it->second.scale >= scale * 0.85f && it->second.scale <= scale * 1.6f) {
        m.lru.remove(index);
        m.lru.push_front(index);
        return it->second.bmp.Get();
    }
    if (!m.renderer) {
        HMODULE lib = LoadLibraryW(L"Windows.Data.Pdf.dll");
        auto create = lib ? reinterpret_cast<PdfCreateRendererFn>(GetProcAddress(lib, "PdfCreateRenderer")) : nullptr;
        ComPtr<IDXGIDevice> dxgi;
        if (!create || !g.d3d() || FAILED(g.d3d()->QueryInterface(IID_PPV_ARGS(&dxgi)))) return nullptr;
        if (FAILED(create(dxgi.Get(), m.renderer.GetAddressOf()))) return nullptr;
        ComPtr<ID2D1Device> dev;
        g.dc()->GetDevice(&dev);
        if (!dev || FAILED(dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m.dc))) return nullptr;
        m.dc->SetDpi(96, 96);
    }
    ComPtr<IUnknown> pg;
    if (FAILED(m.doc->GetPage((UINT32)index, &pg)) || !pg) return nullptr;
    UINT32 pw = (UINT32)std::max(1.0f, wDip * scale), ph = (UINT32)std::max(1.0f, hDip * scale);
    // keep huge zooms of big pages within the texture limit
    float lim = 8192.0f / std::max(pw, ph);
    if (lim < 1) { pw = (UINT32)(pw * lim); ph = (UINT32)(ph * lim); scale *= lim; }
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(m.dc->CreateBitmap(D2D1::SizeU(pw, ph), nullptr, 0, &bp, &bmp))) return nullptr;
    m.dc->SetTarget(bmp.Get());
    m.dc->BeginDraw();
    m.dc->Clear(D2D1::ColorF(1, 1, 1, 1));
    PDF_RENDER_PARAMS_X prm{};
    prm.SourceRect = D2D1::RectF(0, 0, 0, 0);   // whole page
    prm.DestinationWidth = pw;
    prm.DestinationHeight = ph;
    prm.BackgroundColor = D2D1::ColorF(1, 1, 1, 1);
    prm.IgnoreHighContrast = TRUE;
    HRESULT hr = m.renderer->RenderPageToDeviceContext(pg.Get(), m.dc.Get(), &prm);
    HRESULT he = m.dc->EndDraw();
    m.dc->SetTarget(nullptr);
    if (FAILED(hr) || FAILED(he)) return nullptr;
    m.cache[index] = {scale, bmp};
    m.lru.remove(index);
    m.lru.push_front(index);
    while (m.lru.size() > 12) { m.cache.erase(m.lru.back()); m.lru.pop_back(); }
    return m.cache[index].bmp.Get();
}

bool PdfRender::pixels(ui::Gfx& g, int index, float wPt, float hPt, float pxPerPt, int maxSide, std::vector<uint8_t>& out, int& w, int& h) {
    Impl& m = *impl_;
    out.clear();
    w = h = 0;
    if (!m.doc || index < 0 || index >= pages_ || !g.dc()) return false;
    // make sure the renderer and our context exist on the current device
    if (!page(g, index, wPt / 0.75f, hPt / 0.75f, 0.25f)) return false;
    float s = pxPerPt;
    float longest = std::max(wPt, hPt) * s;
    if (longest > (float)maxSide) s *= (float)maxSide / longest;
    UINT32 pw = (UINT32)std::max(1.0f, wPt * s), ph = (UINT32)std::max(1.0f, hPt * s);
    ComPtr<IUnknown> pg;
    if (FAILED(m.doc->GetPage((UINT32)index, &pg)) || !pg) return false;
    D2D1_BITMAP_PROPERTIES1 tp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    D2D1_BITMAP_PROPERTIES1 cp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> target, cpu;
    if (FAILED(m.dc->CreateBitmap(D2D1::SizeU(pw, ph), nullptr, 0, &tp, &target))) return false;
    if (FAILED(m.dc->CreateBitmap(D2D1::SizeU(pw, ph), nullptr, 0, &cp, &cpu))) return false;
    m.dc->SetTarget(target.Get());
    m.dc->BeginDraw();
    m.dc->Clear(D2D1::ColorF(1, 1, 1, 1));
    PDF_RENDER_PARAMS_X prm{};
    prm.SourceRect = D2D1::RectF(0, 0, 0, 0);
    prm.DestinationWidth = pw;
    prm.DestinationHeight = ph;
    prm.BackgroundColor = D2D1::ColorF(1, 1, 1, 1);
    prm.IgnoreHighContrast = TRUE;
    HRESULT hr = m.renderer->RenderPageToDeviceContext(pg.Get(), m.dc.Get(), &prm);
    HRESULT he = m.dc->EndDraw();
    m.dc->SetTarget(nullptr);
    if (FAILED(hr) || FAILED(he)) return false;
    if (FAILED(cpu->CopyFromBitmap(nullptr, target.Get(), nullptr))) return false;
    D2D1_MAPPED_RECT mr{};
    if (FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) return false;
    out.resize((size_t)pw * ph * 4);
    for (UINT32 y = 0; y < ph; ++y) memcpy(out.data() + (size_t)y * pw * 4, mr.bits + (size_t)y * mr.pitch, (size_t)pw * 4);
    cpu->Unmap();
    w = (int)pw;
    h = (int)ph;
    return true;
}

}  // namespace sc::editor
