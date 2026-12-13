// Windows.Media.Ocr from plain Win32 (ADR-0025). Interface ids were checked against the system's WinMetadata files;
// only the statics of OcrEngine are asked for by id, every other interface comes back from a method directly.
#include "editor/ocr.h"

#include <inspectable.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

namespace sc::editor {

using Microsoft::WRL::ComPtr;

// Not an anonymous namespace: see pdfrender.cpp (GCC/clang must not assume nothing implements these interfaces).
namespace ocrwinrt {

typedef struct HSTRING__* HSTR;

struct IVectorViewX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IUnknown** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
};
struct IOcrEngineStaticsX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32* v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(IUnknown** v) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(IUnknown* lang, boolean* v) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(IUnknown* lang, IUnknown** engine) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(IUnknown** engine) = 0;
};
struct IOcrEngineX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(IUnknown* bitmap, IUnknown** op) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RecognizerLanguage(IUnknown** lang) = 0;
};
struct IOcrResultX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IVectorViewX** lines) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(IUnknown** angle) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTR* text) = 0;
};
struct IOcrLineX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(IVectorViewX** words) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTR* text) = 0;
};
struct RectX { float X, Y, Width, Height; };
struct IOcrWordX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BoundingRect(RectX* r) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTR* text) = 0;
};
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
// windows.graphics.imaging.interop.h: a SoftwareBitmap over a WIC bitmap (no copy)
struct ISoftwareBitmapNativeFactoryX : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateFromWICBitmap(IWICBitmap* data, BOOL forceReadOnly, REFIID riid, void** ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFromMF2DBuffer2(IUnknown* data, REFGUID subtype, UINT32 width, UINT32 height, BOOL forceReadOnly,
                                                            const void* minDisplayAperture, REFIID riid, void** ppv) = 0;
};

const GUID IID_OcrEngineStatics = {0x5BFFA85A, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xD4, 0x28, 0xA8}};
const GUID IID_AsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_SoftwareBitmap = {0x689E0708, 0x7EEF, 0x483F, {0x96, 0x3F, 0xDA, 0x93, 0x88, 0x18, 0xE0, 0x73}};
const GUID CLSID_SoftwareBitmapNativeFactoryX = {0x84E65691, 0x8602, 0x4A84, {0xBE, 0x46, 0x70, 0x8B, 0xE9, 0xCD, 0x4B, 0x74}};
const GUID IID_SoftwareBitmapNativeFactory = {0xC3C181EC, 0x2914, 0x4791, {0xAF, 0x02, 0x02, 0xD2, 0x24, 0xA1, 0x0B, 0x43}};

typedef HRESULT(WINAPI* RoGetActivationFactoryFn)(HSTR, REFIID, void**);
typedef HRESULT(WINAPI* WindowsCreateStringFn)(LPCWSTR, UINT32, HSTR*);
typedef HRESULT(WINAPI* WindowsDeleteStringFn)(HSTR);
typedef PCWSTR(WINAPI* WindowsGetStringRawBufferFn)(HSTR, UINT32*);

}  // namespace ocrwinrt
using namespace ocrwinrt;

struct Ocr::Impl {
    ComPtr<IOcrEngineX> engine;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ISoftwareBitmapNativeFactoryX> sbf;
    ComPtr<IWICBitmap> wbmp;
    ComPtr<IUnknown> sbmp;
    ComPtr<IUnknown> op;
    ComPtr<IAsyncInfoX> info;
    WindowsDeleteStringFn delStr = nullptr;
    WindowsGetStringRawBufferFn rawStr = nullptr;
    std::wstring str(HSTR h) const {
        if (!h || !rawStr) return {};
        UINT32 n = 0;
        PCWSTR p = rawStr(h, &n);
        std::wstring s(p ? p : L"", n);
        if (delStr) delStr(h);
        return s;
    }
};

Ocr::Ocr() : impl_(std::make_unique<Impl>()) {}
Ocr::~Ocr() {
    if (impl_ && impl_->info) impl_->info->Cancel();
}

bool Ocr::ready() {
    if (tried_) return ok_;
    tried_ = true;
    HMODULE combase = LoadLibraryW(L"combase.dll");
    if (!combase) return false;
    auto roGet = reinterpret_cast<RoGetActivationFactoryFn>(GetProcAddress(combase, "RoGetActivationFactory"));
    auto mkStr = reinterpret_cast<WindowsCreateStringFn>(GetProcAddress(combase, "WindowsCreateString"));
    impl_->delStr = reinterpret_cast<WindowsDeleteStringFn>(GetProcAddress(combase, "WindowsDeleteString"));
    impl_->rawStr = reinterpret_cast<WindowsGetStringRawBufferFn>(GetProcAddress(combase, "WindowsGetStringRawBuffer"));
    if (!roGet || !mkStr || !impl_->delStr || !impl_->rawStr) return false;
    const wchar_t* cls = L"Windows.Media.Ocr.OcrEngine";
    HSTR name = nullptr;
    if (FAILED(mkStr(cls, (UINT32)wcslen(cls), &name))) return false;
    ComPtr<IOcrEngineStaticsX> statics;
    HRESULT hr = roGet(name, IID_OcrEngineStatics, reinterpret_cast<void**>(statics.GetAddressOf()));
    impl_->delStr(name);
    if (FAILED(hr) || !statics) return false;
    UINT32 md = 0;
    if (SUCCEEDED(statics->get_MaxImageDimension(&md)) && md > 256) maxDim_ = (int)std::min<UINT32>(md, 8000);
    ComPtr<IUnknown> eng;
    if (FAILED(statics->TryCreateFromUserProfileLanguages(&eng)) || !eng) return false;
    impl_->engine.Attach(reinterpret_cast<IOcrEngineX*>(eng.Detach()));
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&impl_->wic)))) return false;
    if (FAILED(CoCreateInstance(CLSID_SoftwareBitmapNativeFactoryX, nullptr, CLSCTX_INPROC_SERVER, IID_SoftwareBitmapNativeFactory,
                                reinterpret_cast<void**>(impl_->sbf.GetAddressOf()))))
        return false;
    ok_ = true;
    return true;
}

bool Ocr::start(const uint8_t* bgra, int w, int h) {
    lines.clear();
    if (!ready() || !bgra || w <= 0 || h <= 0) return false;
    Impl& m = *impl_;
    m.op.Reset();
    m.info.Reset();
    m.sbmp.Reset();
    m.wbmp.Reset();
    if (FAILED(m.wic->CreateBitmapFromMemory((UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA, (UINT)w * 4, (UINT)w * 4 * (UINT)h,
                                             const_cast<BYTE*>(bgra), &m.wbmp)))
        return false;
    if (FAILED(m.sbf->CreateFromWICBitmap(m.wbmp.Get(), TRUE, IID_SoftwareBitmap, reinterpret_cast<void**>(m.sbmp.GetAddressOf())))) return false;
    if (FAILED(m.engine->RecognizeAsync(m.sbmp.Get(), &m.op)) || !m.op) return false;
    if (FAILED(m.op->QueryInterface(IID_AsyncInfo, reinterpret_cast<void**>(m.info.GetAddressOf())))) return false;
    return true;
}

int Ocr::poll() {
    Impl& m = *impl_;
    if (!m.info) return -1;
    int status = 0;
    if (FAILED(m.info->get_Status(&status))) return -1;
    if (status == 0) return 0;
    if (status != 1) { m.info.Reset(); m.op.Reset(); return -1; }
    ComPtr<IUnknown> res;
    HRESULT hr = reinterpret_cast<IAsyncOpX*>(m.op.Get())->GetResults(&res);
    m.info.Reset();
    m.op.Reset();
    if (FAILED(hr) || !res) return -1;
    auto* result = reinterpret_cast<IOcrResultX*>(res.Get());
    ComPtr<IVectorViewX> ls;
    if (FAILED(result->get_Lines(&ls)) || !ls) return 1;
    UINT32 nl = 0;
    ls->get_Size(&nl);
    for (UINT32 i = 0; i < nl; ++i) {
        ComPtr<IUnknown> lu;
        if (FAILED(ls->GetAt(i, &lu)) || !lu) continue;
        auto* line = reinterpret_cast<IOcrLineX*>(lu.Get());
        ComPtr<IVectorViewX> ws;
        if (FAILED(line->get_Words(&ws)) || !ws) continue;
        UINT32 nw = 0;
        ws->get_Size(&nw);
        OcrLine out;
        for (UINT32 j = 0; j < nw; ++j) {
            ComPtr<IUnknown> wu;
            if (FAILED(ws->GetAt(j, &wu)) || !wu) continue;
            auto* word = reinterpret_cast<IOcrWordX*>(wu.Get());
            RectX r{};
            HSTR t = nullptr;
            if (FAILED(word->get_BoundingRect(&r)) || FAILED(word->get_Text(&t))) continue;
            out.words.push_back({r.X, r.Y, r.Width, r.Height, m.str(t)});
        }
        if (!out.words.empty()) lines.push_back(std::move(out));
    }
    m.sbmp.Reset();
    m.wbmp.Reset();
    return 1;
}

}  // namespace sc::editor
