// Scrolls entry point: window, custom title bar, input routing, single instance and file hand-off (ADR-0002, ADR-0016).
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <windowsx.h>
#include <shellapi.h>

#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <memory>

#include <string>
#include <vector>

#include "app/app.h"
#include "services/library.h"

using namespace sc;

namespace {

App* g_app = nullptr;
}  // namespace
FILE* g_dbg = nullptr;  // input trace, enabled by "debug-input.flag" next to the exe
void dbg(const char* fmt, ...) {
    if (!g_dbg) return;
    va_list a;
    va_start(a, fmt);
    fprintf(g_dbg, "%10lu ", GetTickCount());
    vfprintf(g_dbg, fmt, a);
    fputc('\n', g_dbg);
    fflush(g_dbg);
    va_end(a);
}
namespace {
constexpr UINT_PTR kTimerCaret = 1, kTimerTick = 2;
constexpr ULONG_PTR kCopyDataOpen = 0x5343524F;  // "SCRO": file paths from a second launch
// A test build runs next to the real program when SCROLLS_TEST is set: its own window class and its own
// single-instance mutex, so a file is never handed over to the window the user works in (ADR-0022).
const wchar_t* kClass = L"ScrollsWindow";

// DIPs include the interface scale from settings (ADR-0013).
float dipScale(HWND h) {
    if (g_app) return g_app->gfx.scale();
    UINT d = GetDpiForWindow(h);
    return (d ? d : 96) / 96.0f;
}

LPCWSTR cursorFor(ui::Cursor c) {
    switch (c) {
        case ui::Cursor::Hand: return IDC_HAND;
        case ui::Cursor::IBeam: return IDC_IBEAM;
        case ui::Cursor::SizeWE: return IDC_SIZEWE;
        case ui::Cursor::SizeNS: return IDC_SIZENS;
        case ui::Cursor::SizeNWSE: return IDC_SIZENWSE;
        case ui::Cursor::SizeAll: return IDC_SIZEALL;
        case ui::Cursor::No: return IDC_NO;
        default: return IDC_ARROW;
    }
}

// A frame never runs inside another one, and the render target is never resized while a frame draws on it:
// a message sent from inside a frame (sizing, activation) only asks for the next one.
// Asking is a flag, not InvalidateRect: a frame that waits inside a system call (a file dialog, a shell or
// COM call, the print dialog) pumps messages, WM_PAINT among them. Invalidating from that WM_PAINT made the
// next WM_PAINT at once, without end: the queue never went idle, the system call waited for an idle queue
// and never returned, and the window stood frozen ("Show in Explorer" after an export).
// The window is not closed from inside a frame either: closing destroys the graphics device and the App
// the frame is still using (the crash that followed that freeze). The close waits for the frame to end.
bool g_inFrame = false, g_needResize = false, g_again = false, g_closeAfterFrame = false;

void render(HWND h) {
    if (!g_app) return;
    if (g_inFrame) { g_again = true; return; }
    if (IsIconic(h)) return;
    g_inFrame = true;
    if (g_needResize) { g_needResize = false; g_app->gfx.resize(); }
    if (g_dbg) {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        g_app->frame();
        QueryPerformanceCounter(&b);
        dbg("frame %.2f ms", (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
    } else {
        g_app->frame();
    }
    g_inFrame = false;
    if (g_closeAfterFrame) { g_closeAfterFrame = false; PostMessageW(h, WM_CLOSE, 0, 0); return; }
    if (g_again) { g_again = false; InvalidateRect(h, nullptr, FALSE); }
    // cursor follows the last frame
    POINT pt;
    GetCursorPos(&pt);
    if (WindowFromPoint(pt) == h) {
        LPCWSTR c = cursorFor(g_app->ctx.cursor);
        ScreenToClient(h, &pt);
        if (pt.y >= 0) SetCursor(LoadCursorW(nullptr, c));
    }
    if (g_app->ctx.wantsCaret) SetTimer(h, kTimerCaret, 530, nullptr);
    else KillTimer(h, kTimerCaret);
    if (g_app->ctx.repaint) InvalidateRect(h, nullptr, FALSE);
}

void setMods() {
    auto& in = g_app->ctx.in;
    in.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    in.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    in.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
}

void mouseAt(HWND h, LPARAM lp) {
    float s = dipScale(h);
    g_app->ctx.in.mx = GET_X_LPARAM(lp) / s;
    g_app->ctx.in.my = GET_Y_LPARAM(lp) / s;
}

LRESULT hitTest(HWND h, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(h, &pt);
    RECT rc;
    GetClientRect(h, &rc);
    float s = dipScale(h);
    bool maxed = IsZoomed(h);
    UINT dpi = GetDpiForWindow(h);
    int border = (int)(6 * (dpi ? dpi : 96) / 96.0f);
    if (!maxed) {
        bool l = pt.x < border, r = pt.x >= rc.right - border, t = pt.y < border, b = pt.y >= rc.bottom - border;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (b && l) return HTBOTTOMLEFT;
        if (b && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (b) return HTBOTTOM;
    }
    float x = pt.x / s, y = pt.y / s;
    if (y < ui::theme::titleBarH && g_app) {
        for (auto& ex : g_app->ctx.captionExclusions)
            if (ex.contains(x, y)) return HTCLIENT;
        if (!g_app->dialog) return HTCAPTION;
    }
    return HTCLIENT;
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_dbg && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK || msg == WM_MOUSEMOVE ||
                  msg == WM_NCLBUTTONDOWN || msg == WM_MOUSEACTIVATE || msg == WM_ACTIVATE || msg == WM_MOUSELEAVE ||
                  msg == WM_CAPTURECHANGED || msg == WM_NCLBUTTONUP || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN ||
                  msg == WM_KEYUP || msg == WM_CHAR || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP))
        dbg("msg=0x%04x wp=%llx x=%d y=%d", msg, (unsigned long long)wp, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp) {
                if (IsZoomed(h)) {
                    // maximized windows overhang the monitor by the frame thickness
                    auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    UINT dpi = GetDpiForWindow(h);
                    int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    p->rgrc[0].left += fx;
                    p->rgrc[0].right -= fx;
                    p->rgrc[0].top += fy;
                    p->rgrc[0].bottom -= fy;
                }
                return 0;
            }
            break;
        case WM_NCHITTEST: {
            LRESULT r = hitTest(h, lp);
            if (r != HTCLIENT) dbg("nchittest=%d", (int)r);
            return r;
        }
        case WM_NCACTIVATE:
            return DefWindowProcW(h, msg, wp, -1);  // do not let Windows repaint a non-client frame
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            UINT dpi = GetDpiForWindow(h);
            float s = (dpi ? dpi : 96) / 96.0f;
            mm->ptMinTrackSize.x = (LONG)(760 * s);
            mm->ptMinTrackSize.y = (LONG)(560 * s);
            return 0;
        }
        case WM_DPICHANGED: {
            if (g_app) g_app->gfx.setDpi((float)HIWORD(wp) * g_app->uiScale());
            auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SIZE:
            if (g_app) {
                if (wp == SIZE_MINIMIZED) return 0;
                g_app->maximized = wp == SIZE_MAXIMIZED;
                if (g_inFrame) { g_needResize = true; g_again = true; return 0; }
                g_app->gfx.resize();
                render(h);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            EndPaint(h, &ps);
            render(h);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (!g_app) break;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
            mouseAt(h, lp);
            g_app->onActivity();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSELEAVE:
            // while the button is held the window has the capture and keeps getting positions: a drag past the edge
            // of the window must not lose them
            if (g_app && !g_app->ctx.in.down) { g_app->ctx.in.mx = g_app->ctx.in.my = -1e5f; InvalidateRect(h, nullptr, FALSE); }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (!g_app) break;
            SetCapture(h);
            mouseAt(h, lp);
            setMods();
            g_app->ctx.in.down = true;
            g_app->ctx.in.pressed = true;
            g_app->ctx.in.downX = g_app->ctx.in.mx;
            g_app->ctx.in.downY = g_app->ctx.in.my;
            g_app->ctx.in.dbl = msg == WM_LBUTTONDBLCLK;
            g_app->onActivity();
            render(h);
            return 0;
        case WM_LBUTTONUP:
            if (!g_app) break;
            ReleaseCapture();
            mouseAt(h, lp);
            setMods();
            g_app->ctx.in.down = false;
            g_app->ctx.in.released = true;
            render(h);
            return 0;
        case WM_RBUTTONDOWN:
            if (g_app) { mouseAt(h, lp); g_app->ctx.in.rpressed = true; render(h); }
            return 0;
        case WM_MOUSEWHEEL:
            if (g_app) {
                // modifier state comes with the wheel message itself: Ctrl released after zooming stops zooming
                // the wheel carries the pointer position (screen coordinates): use it, the last mouse move may be stale
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(h, &pt);
                mouseAt(h, MAKELPARAM(pt.x, pt.y));
                WORD ks = GET_KEYSTATE_WPARAM(wp);
                g_app->ctx.in.ctrl = (ks & MK_CONTROL) != 0;
                g_app->ctx.in.shift = (ks & MK_SHIFT) != 0;
                g_app->ctx.in.wheel += (float)GET_WHEEL_DELTA_WPARAM(wp);
                g_app->onActivity();
                render(h);
            }
            return 0;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (g_app) setMods();
            break;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (!g_app) break;
            if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;
            setMods();
            g_app->ctx.in.keys.push_back((unsigned)wp);
            g_app->onActivity();
            render(h);
            if (msg == WM_SYSKEYDOWN && wp != VK_LEFT && wp != VK_RIGHT && wp != VK_MENU) break;
            return 0;
        case WM_CHAR:
            if (g_app && wp >= 32) { g_app->ctx.in.chars += (wchar_t)wp; render(h); }
            return 0;
        case WM_SYSCHAR:
            return 0;  // no menu beep on Alt+key
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && g_app) {
                SetCursor(LoadCursorW(nullptr, cursorFor(g_app->ctx.cursor)));
                return TRUE;
            }
            break;
        case WM_SETTINGCHANGE:
        case WM_TIMECHANGE:
            if (g_app) InvalidateRect(h, nullptr, FALSE);
            break;
        case WM_TIMER:
            if (!g_app) break;
            if (wp == kTimerTick) { if (g_app->onTimer()) InvalidateRect(h, nullptr, FALSE); }
            else InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_ACTIVATE:
            if (g_app) InvalidateRect(h, nullptr, FALSE);
            break;
        case WM_CLOSE:
            if (g_inFrame) { g_closeAfterFrame = true; return 0; }
            if (g_app) {
                WINDOWPLACEMENT wpl{sizeof(wpl)};
                GetWindowPlacement(h, &wpl);
                RECT n = wpl.rcNormalPosition;
                char buf[96];
                snprintf(buf, sizeof(buf), "%ld,%ld,%ld,%ld,%d", (long)n.left, (long)n.top, (long)n.right, (long)n.bottom,
                         IsZoomed(h) ? 1 : 0);
                g_app->lib.setKv("window", buf);
                g_app->shutdown();
                g_app = nullptr;
            }
            DestroyWindow(h);
            return 0;
        case WM_COPYDATA: {
            auto* cd = reinterpret_cast<COPYDATASTRUCT*>(lp);
            if (!g_app || !cd || cd->dwData != kCopyDataOpen) break;
            // paths separated by '\n', UTF-16
            std::wstring all(reinterpret_cast<const wchar_t*>(cd->lpData), cd->cbData / sizeof(wchar_t));
            std::vector<std::wstring> paths;
            size_t s = 0;
            while (s <= all.size()) {
                size_t e = all.find(L'\n', s);
                if (e == std::wstring::npos) e = all.size();
                if (e > s) paths.push_back(all.substr(s, e - s));
                s = e + 1;
            }
            g_app->openFiles(paths);
            return TRUE;
        }
        case WM_DROPFILES: {
            if (!g_app) break;
            HDROP drop = reinterpret_cast<HDROP>(wp);
            UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::wstring> paths;
            for (UINT i = 0; i < n; ++i) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring p(len, L'\0');
                DragQueryFileW(drop, i, p.data(), len + 1);
                paths.push_back(p);
            }
            DragFinish(drop);
            g_app->openFiles(paths);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// A local crash note (never sent anywhere): exception code and the module offsets of the faulting frame
// and its callers, enough to find the line with addr2line on the build's unstripped exe.
void writeCrashLog(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return;
    std::wstring dir = exeDirectory() + L"\\Scrolls Data\\logs";
    CreateDirectoryW((exeDirectory() + L"\\Scrolls Data").c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    FILE* f = _wfopen((dir + L"\\crash.log").c_str(), L"a");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    HMODULE self = GetModuleHandleW(nullptr);
    auto base = (DWORD64)self;
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d code=%08lX addr=%p\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    CONTEXT ctx = *ep->ContextRecord;
    for (int i = 0; i < 48 && ctx.Rip; ++i) {
        HMODULE mod = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)ctx.Rip, &mod);
        wchar_t name[MAX_PATH] = L"?";
        if (mod) GetModuleFileNameW(mod, name, MAX_PATH);
        const wchar_t* shortName = wcsrchr(name, L'\\');
        fprintf(f, "  #%02d %ls+0x%llx\n", i, shortName ? shortName + 1 : name, (unsigned long long)(ctx.Rip - (DWORD64)mod));
        (void)base;
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        if (!fn) {
            // a leaf frame: the return address is on top of the stack
            ctx.Rip = *(DWORD64*)ctx.Rsp;
            ctx.Rsp += 8;
        } else {
            void* handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &establisher, nullptr);
        }
    }
    fclose(f);
}

// ADR-0008: never let Windows Error Reporting upload crash dumps of this process.
void excludeFromWer() {
    HMODULE wer = LoadLibraryExW(L"wer.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wer) return;
    using Fn = HRESULT(WINAPI*)(PCWSTR, BOOL);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(wer, "WerAddExcludedApplication")));
    if (fn) fn(exePath().c_str(), FALSE);
    FreeLibrary(wer);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    bool testRun = GetEnvironmentVariableW(L"SCROLLS_TEST", nullptr, 0) > 0;
    if (testRun) kClass = L"ScrollsTestWindow";
    HANDLE mutex = CreateMutexW(nullptr, TRUE, testRun ? L"Local\\Scrolls.SingleInstance.Test" : L"Local\\Scrolls.SingleInstance");
    bool alreadyRunning = GetLastError() == ERROR_ALREADY_EXISTS;
    std::vector<std::wstring> args;
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i < argc; ++i) args.emplace_back(argv[i]);
        if (argv) LocalFree(argv);
    }
    if (alreadyRunning) {
        HWND other = FindWindowW(kClass, nullptr);
        if (other) {
            std::wstring joined;
            for (auto& a : args) { if (!joined.empty()) joined += L'\n'; joined += a; }
            if (!joined.empty()) {
                COPYDATASTRUCT cd{kCopyDataOpen, (DWORD)(joined.size() * sizeof(wchar_t)), joined.data()};
                DWORD_PTR res = 0;
                // ADR-0016: a hung instance is detected here; the recovery prompt arrives with M2
                SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 3000, &res);
            }
            if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    excludeFromWer();
    // ADR-0008: no "check online for a solution" dialog; a local notice instead. Data is safe in SQLite WAL.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* ep) -> LONG {
        writeCrashLog(ep);
        MessageBoxW(nullptr, L"Scrolls stopped unexpectedly. Your data is saved, just start it again.", L"Scrolls",
                    MB_ICONERROR | MB_TOPMOST);
        return EXCEPTION_EXECUTE_HANDLER;
    });
    if (GetFileAttributesW((exeDirectory() + L"\\debug-input.flag").c_str()) != INVALID_FILE_ATTRIBUTES)
        g_dbg = _wfopen((exeDirectory() + L"\\debug-input.log").c_str(), L"a");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    // initial placement: centered 1280x820 DIP on the primary work area
    UINT sysDpi = GetDpiForSystem();
    float s = sysDpi / 96.0f;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = std::min((int)(1280 * s), (int)(work.right - work.left) - 40);
    int hgt = std::min((int)(820 * s), (int)(work.bottom - work.top) - 40);
    int x = work.left + ((work.right - work.left) - w) / 2, y = work.top + ((work.bottom - work.top) - hgt) / 2;

    HWND h = CreateWindowExW(WS_EX_APPWINDOW, kClass, L"Scrolls", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, hgt,
                             nullptr, nullptr, inst, nullptr);
    if (!h) return 1;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    int corner = 2;  // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(h, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    COLORREF border = RGB(0x23, 0x29, 0x37);
    DwmSetWindowAttribute(h, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
    MARGINS m{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(h, &m);

    auto app = std::make_unique<App>();
    if (!app->init(h)) {
        MessageBoxW(h, L"Scrolls could not start: graphics or data folder unavailable.\nScrolls не смог запуститься: недоступна графика или папка данных.", L"Scrolls", MB_ICONERROR);
        return 1;
    }
    g_app = app.get();

    // restore window placement
    std::string wpS = app->lib.kv("window");
    int maxed = 0;
    if (!wpS.empty()) {
        RECT r{};
        long l = 0, t = 0, rr = 0, b = 0;
        if (sscanf(wpS.c_str(), "%ld,%ld,%ld,%ld,%d", &l, &t, &rr, &b, &maxed) == 5 && rr - l > 300 && b - t > 300) {
            r = {l, t, rr, b};
            WINDOWPLACEMENT wpl{sizeof(wpl)};
            wpl.rcNormalPosition = r;
            wpl.showCmd = SW_HIDE;
            SetWindowPlacement(h, &wpl);
        }
    }
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    DragAcceptFiles(h, TRUE);
    SetTimer(h, kTimerTick, 400, nullptr);   // session snapshots (ADR-0017)
    ShowWindow(h, maxed ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(h);
    if (!args.empty()) app->openFiles(args);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_app = nullptr;
    app.reset();
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return 0;
}
