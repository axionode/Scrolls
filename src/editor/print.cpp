// Printing (ADR-0023): PrintDlgEx, then Direct2D print control over an XPS print job. The pages come from the same
// DocView drawing as the screen and the PDF, so print, PDF and screen match.
#include <windows.h>
#include <objbase.h>
#include <commdlg.h>
#include <d2d1_1.h>
#include <documenttarget.h>
#include <prntvpt.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <vector>

#include "editor/docview.h"
#include "editor/pdf.h"

namespace sc::editor {

using Microsoft::WRL::ComPtr;

namespace {

const GUID kClsidPrintTargetFactory = {0x348ef17d, 0x6c81, 0x4982, {0x92, 0xb4, 0xee, 0x18, 0x8a, 0x43, 0x86, 0x7a}};

// a page-level ticket: landscape sheets are printed landscape, everything else follows the job settings
ComPtr<IStream> orientationTicket(bool landscape) {
    std::string xml = std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                                  "<psf:PrintTicket xmlns:psf=\"http://schemas.microsoft.com/windows/2003/08/printing/printschemaframework\" "
                                  "xmlns:psk=\"http://schemas.microsoft.com/windows/2003/08/printing/printschemakeywords\" version=\"1\">"
                                  "<psf:Feature name=\"psk:PageOrientation\"><psf:Option name=\"psk:") +
                      (landscape ? "Landscape" : "Portrait") + "\"/></psf:Feature></psf:PrintTicket>";
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()), (UINT)xml.size()));
    return st;
}

ComPtr<IStream> jobTicket(const std::wstring& printer, DEVMODEW* dm) {
    if (!dm) return {};
    HPTPROVIDER prov = nullptr;
    if (FAILED(PTOpenProvider(printer.c_str(), 1, &prov))) return {};
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(nullptr, 0));
    HRESULT hr = st ? PTConvertDevModeToPrintTicket(prov, dm->dmSize + dm->dmDriverExtra, dm, kPTJobScope, st.Get()) : E_FAIL;
    PTCloseProvider(prov);
    if (FAILED(hr)) return {};
    LARGE_INTEGER zero{};
    st->Seek(zero, STREAM_SEEK_SET, nullptr);
    return st;
}

}  // namespace

PrintResult printDocument(HWND owner, const doc::Document& src, const doc::Profile& profile, ui::Gfx& g, int currentPage, const std::wstring& jobName,
                          std::function<void(ui::Gfx&, int, float, float, float)> pageBackground) {
    PrintResult res;
    ID2D1DeviceContext* dc = g.dc();
    if (!dc) { res.error = L"no device"; return res; }
    // lay the document out first: the dialog needs the page count
    doc::Document d = src;
    doc::History hist;
    DocView view;
    view.attach(&d, &hist);
    view.setProfile(printProfile(profile));
    // PDF mode: the pages of the PDF at print resolution under the pictures
    if (pageBackground) view.pageBackground = [pageBackground](ui::Gfx& gg, int page, float w, float h, float) { pageBackground(gg, page, w, h, 300.0f / 96.0f / gg.scale()); };
    if (!view.layoutForExport(g)) { res.error = L"layout"; return res; }
    int pages = view.pageCount();

    PRINTPAGERANGE ranges[16] = {};
    PRINTDLGEXW pd{};
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = owner;
    pd.Flags = PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE | PD_ALLPAGES;
    pd.nPageRanges = 0;
    pd.nMaxPageRanges = 16;
    pd.lpPageRanges = ranges;
    pd.nMinPage = 1;
    pd.nMaxPage = (DWORD)std::max(1, pages);
    pd.nCopies = 1;
    pd.nStartPage = START_PAGE_GENERAL;
    if (FAILED(PrintDlgExW(&pd))) { res.error = L"dialog"; return res; }
    auto freeAll = [&] {
        if (pd.hDevMode) GlobalFree(pd.hDevMode);
        if (pd.hDevNames) GlobalFree(pd.hDevNames);
    };
    if (pd.dwResultAction != PD_RESULT_PRINT) { res.cancelled = true; res.ok = true; freeAll(); return res; }
    std::wstring printer;
    if (pd.hDevNames) {
        DEVNAMES* dn = static_cast<DEVNAMES*>(GlobalLock(pd.hDevNames));
        if (dn) printer = reinterpret_cast<const wchar_t*>(dn) + dn->wDeviceOffset;
        GlobalUnlock(pd.hDevNames);
    }
    res.printer = printer;
    DEVMODEW* dm = pd.hDevMode ? static_cast<DEVMODEW*>(GlobalLock(pd.hDevMode)) : nullptr;
    ComPtr<IStream> ticket = jobTicket(printer, dm);
    if (pd.hDevMode) GlobalUnlock(pd.hDevMode);

    // which pages
    std::vector<int> list;
    if (pd.Flags & PD_PAGENUMS) {
        for (DWORD i = 0; i < pd.nPageRanges; ++i)
            for (DWORD p = ranges[i].nFromPage; p <= ranges[i].nToPage && (int)p <= pages; ++p) list.push_back((int)p - 1);
    } else if (pd.Flags & PD_CURRENTPAGE) {
        list.push_back(std::clamp(currentPage, 1, pages) - 1);
    } else {
        for (int p = 0; p < pages; ++p) list.push_back(p);
    }
    freeAll();
    if (list.empty()) { res.ok = true; return res; }

    ComPtr<IPrintDocumentPackageTargetFactory> factory;
    ComPtr<IPrintDocumentPackageTarget> target;
    HRESULT hr = CoCreateInstance(kClsidPrintTargetFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateDocumentPackageTargetForPrintJob(printer.c_str(), jobName.c_str(), nullptr, ticket.Get(), &target);
    if (FAILED(hr)) { res.error = L"print job"; return res; }
    ComPtr<ID2D1Device> device;
    dc->GetDevice(&device);
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    D2D1_PRINT_CONTROL_PROPERTIES props{};
    props.fontSubset = D2D1_PRINT_FONT_SUBSET_MODE_DEFAULT;
    props.rasterDPI = 300;
    props.colorSpace = D2D1_COLOR_SPACE_SRGB;
    ComPtr<ID2D1PrintControl> pc;
    if (!device || FAILED(device->CreatePrintControl(wic.Get(), target.Get(), &props, &pc))) { res.error = L"print control"; return res; }
    ComPtr<ID2D1Image> oldTarget;
    dc->GetTarget(&oldTarget);
    D2D1_MATRIX_3X2_F oldTransform;
    dc->GetTransform(&oldTransform);
    for (int i : list) {
        ComPtr<ID2D1CommandList> cl;
        if (FAILED(dc->CreateCommandList(&cl))) break;
        dc->SetTarget(cl.Get());
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        view.drawPageForExport(g, i);
        dc->EndDraw();
        dc->SetTarget(oldTarget.Get());
        if (FAILED(cl->Close())) break;
        float w = view.pageW(i), h = view.pageH(i);
        ComPtr<IStream> pt = orientationTicket(w > h);
        if (FAILED(pc->AddPage(cl.Get(), D2D1::SizeF(w, h), pt.Get()))) { res.error = L"page"; break; }
        ++res.pages;
    }
    dc->SetTarget(oldTarget.Get());
    dc->SetTransform(oldTransform);
    pc->Close();
    res.ok = res.error.empty();
    return res;
}

}  // namespace sc::editor
