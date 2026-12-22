// Window mode override. MTX.exe always creates an exclusive-fullscreen D3D9 device (Windowed is hard-coded 0
// in the present parameters at 0x765520). We wrap Direct3DCreate9 (IAT 0x6162AC), then IDirect3D9::CreateDevice
// and IDirect3DDevice9::Reset (vtable slot 16 on both), and switch the parameters to windowed. The back buffer
// keeps the game's resolution (the widescreen fix's); Present stretches it to the window's client area.
//   windowed   = normal window with a title bar: [Display] WindowSize (fit / 720p ... 2160p / WxH), resizable by
//                its edges (the game's aspect ratio is kept), minimize and maximize buttons
//   borderless = borderless window covering the whole monitor
//   fullscreen = unchanged
// A client area of another shape (maximized, a monitor of another aspect ratio) gets the picture centred with
// black bars: Present (device vtable slot 17) is given a destination rectangle.
// The hooks are always installed, so the mode can change while the game runs (DisplaySetMode): windowed <->
// borderless only moves the window; to or from fullscreen sets the game's device-lost flag [0x765558] and makes
// TestCooperativeLevel (device vtable slot 3) report D3DERR_DEVICENOTRESET once. The game's handler (0x422890,
// called from the main loop) then releases its video memory, calls Reset with its parameters at 0x765520 (our
// ResetHook switches them) and restores everything.
#include "display.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "config.h"
#include "keys.h"
#include "log.h"
#include "patches.h"
#include "perf.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "settings_menu.h"
#include "test.h"

namespace {

enum class Mode { Fullscreen, Windowed, Borderless };
Mode g_mode = Mode::Fullscreen;

using Create9_t = IDirect3D9*(WINAPI*)(UINT);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                    IDirect3DDevice9**);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Tcl_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
Create9_t g_create9 = nullptr;
CreateDevice_t g_createDevice = nullptr;
Reset_t g_reset = nullptr;
Tcl_t g_tcl = nullptr;
Present_t g_present = nullptr;
HWND g_hwnd = nullptr;
UINT g_bbW = 0, g_bbH = 0;               // back buffer size (the game's resolution)
std::atomic<bool> g_forceReset{false};   // a mode change waits for the game's reset
Mode g_resetFrom = Mode::Fullscreen;     // mode before that change (back to it if the reset fails)
std::string g_size = "fit";              // window size (DisplaySetWindowSize); game thread
bool g_userSized = false;                // the window edges were dragged (saved when the drag ends)
RECT g_dest{};                           // letterbox: where the picture went last frame (empty: whole client area)
int g_barsAge = 0;
// Leaving exclusive fullscreen: the first Reset to a window leaves the screen frozen on the last fullscreen frame and
// the desktop unclickable until alt-tab (user's screen recording 2026-12-19). Alt-tab makes the game's WM_ACTIVATE
// handler flag a lost device, and that second Reset (window to window) brings everything back: asked for here a few
// frames after the first one.
int g_secondReset = 0;
bool g_afterFirst = false;   // the next Reset is that second one (not another switch from fullscreen)
// The game's own fullscreen parameters (it always asks for fullscreen; we change them in place for a window).
struct { UINT refresh; D3DFORMAT format; D3DSWAPEFFECT swap; bool valid; } g_fs{};

constexpr DWORD kWindowStyle = WS_OVERLAPPEDWINDOW | WS_VISIBLE;   // title bar, resizable frame, min / max buttons

void PatchVtbl(void* obj, int slot, void* fn, void** orig) {
    void** vt = *(void***)obj;
    if (vt[slot] == fn) return;
    if (!*orig) *orig = vt[slot];
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old);
    vt[slot] = fn;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
}

void Adjust(D3DPRESENT_PARAMETERS* pp, HWND focus) {
    if (!pp) return;
    HWND w = pp->hDeviceWindow ? pp->hDeviceWindow : focus;
    if (w) { g_hwnd = w; KeysInstall(w); }
    g_bbW = pp->BackBufferWidth; g_bbH = pp->BackBufferHeight;
    // Vsync in every mode. The game asks for DEFAULT (vsync, the runtime's coarse wait); ONE is the documented
    // "wait for every refresh" value. Vsync off tore in borderless (Windows shows a window covering the whole
    // screen directly, without the compositor: user 2026-12-19) and isn't offered.
    if (g_cfg.preciseFrameLimiter && pp->PresentationInterval == D3DPRESENT_INTERVAL_DEFAULT)
        pp->PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (!pp->Windowed) g_fs = {pp->FullScreen_RefreshRateInHz, pp->BackBufferFormat, pp->SwapEffect, true};
    if (g_mode == Mode::Fullscreen) {
        if (pp->Windowed && g_fs.valid) {   // back from a window: the game's own values again
            pp->Windowed = FALSE;
            pp->FullScreen_RefreshRateInHz = g_fs.refresh;
            pp->BackBufferFormat = g_fs.format;
            pp->SwapEffect = g_fs.swap;
        }
        return;
    }
    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    pp->BackBufferFormat = D3DFMT_UNKNOWN;   // desktop format
    pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
}

// The game's WndProc minimizes the window when it loses focus and maximizes it when it gets focus back
// (ShowWindow calls at 0x460E82 / 0x460EB6, plus SW_MAXIMIZE at startup 0x5B8D40; built for exclusive fullscreen). In a window both are wrong:
// clicking another program would hide the game, and coming back would stretch it over the desktop. The player's
// own minimize / maximize (title bar buttons) go through WM_SYSCOMMAND instead and still work.
BOOL WINAPI GameShowWindow(HWND hwnd, int cmd) {
    if (g_test.on) return TRUE;   // background test: the window stays where test.cpp put it
    if (g_mode != Mode::Fullscreen && (cmd == SW_MINIMIZE || cmd == SW_MAXIMIZE)) return TRUE;
    return ShowWindow(hwnd, cmd);
}

void FrameSize(HWND hwnd, int& fw, int& fh) {
    RECT f{0, 0, 0, 0};
    AdjustWindowRectEx(&f, (DWORD)GetWindowLongA(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongA(hwnd, GWL_EXSTYLE));
    fw = f.right - f.left; fh = f.bottom - f.top;
}

// Black bars around a letterboxed picture (GDI; Present only draws inside its destination rectangle).
void PaintBars(const RECT& c, const RECT& d) {
    HDC dc = GetDC(g_hwnd);
    if (!dc) return;
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RECT bars[4] = {{0, 0, c.right, d.top}, {0, d.bottom, c.right, c.bottom}, {0, d.top, d.left, d.bottom},
                    {d.right, d.top, c.right, d.bottom}};
    for (const RECT& r : bars)
        if (r.right > r.left && r.bottom > r.top) FillRect(dc, &r, black);
    ReleaseDC(g_hwnd, dc);
}

// The game hides the cursor once (ShowCursor(FALSE) at 0x5B8E8F, its only call) and never reads the mouse. Windowed:
// the pointer is always shown (title bar, frame, other programs; user 2026-12-19). Borderless and fullscreen: hidden.
// Focus: the game's WM_ACTIVATE handler (0x460E41) stops the game on WA_INACTIVE ([0x6D2A92] = 0) and only starts it
// again on a later WA_ACTIVE. A mode or size change can take the focus away for a moment without giving it back
// through WM_ACTIVATE: the picture froze until alt-tab (user 2026-12-19). 250 ms after losing the focus, a window
// still in front is told it's active again.
WNDPROC g_gameProc = nullptr;
constexpr UINT_PTR kFocusTimer = 0x4D54, kTestTimer = 0x4D55;
volatile uint8_t* const kGameActive = (volatile uint8_t*)0x6D2A92;

// Shows or hides the pointer by its real state (the display count of this, the window's, thread).
void ShowPointer(bool show) {
    CURSORINFO ci{sizeof ci};
    bool showing = GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING);
    if (show && !showing) { for (int i = 0; i < 64 && ShowCursor(TRUE) < 0; ++i) {} }
    if (!show && showing) { for (int i = 0; i < 64 && ShowCursor(FALSE) >= 0; ++i) {} }
}
void CheckFocusSoon() { if (g_hwnd) SetTimer(g_hwnd, kFocusTimer, 250, nullptr); }

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // breadcrumbs for freezes on quitting (2026-12-19: the game sometimes hung after Quit)
    if (msg == WM_CLOSE) { Log("window: close requested"); SettingsExit(); }   // closed from a settings page: saved
    if (msg == WM_DESTROY) Log("window: destroyed");
    if (g_test.on) {   // background test: the game runs without ever being the active window
        if ((msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || (msg == WM_ACTIVATEAPP && !wp)) return 0;
        if (msg == WM_TIMER && wp == kTestTimer) {
            if (!*kGameActive) {
                Log("test: game started without the focus");
                CallWindowProcA(g_gameProc, hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
            }
            return 0;
        }
    }
    const bool windowed = g_mode == Mode::Windowed, inWindow = g_mode != Mode::Fullscreen;
    // Another window in front (user 2026-12-21: "if I share the screen in windowed or borderless, it freezes the game
    // but sound plays still": the share picker / overlay took the focus and the game stopped drawing). In a window the
    // game keeps running, as a modern game does; the keyboard is read only while the game is in front (keys.cpp, and
    // DirectInput's keyboard is foreground-only), the controller keeps working. Minimized it stops as before.
    if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
        static int logged = 0;
        if (logged < 20) {
            ++logged;
            char exe[MAX_PATH] = "?", cls[64] = "";
            if (HWND to = (HWND)lp) {
                DWORD pid = 0;
                GetWindowThreadProcessId(to, &pid);
                if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                    DWORD n = MAX_PATH;
                    if (QueryFullProcessImageNameA(p, 0, exe, &n)) { if (char* s = strrchr(exe, '\\')) memmove(exe, s + 1, strlen(s)); }
                    CloseHandle(p);
                }
                GetClassNameA(to, cls, sizeof cls);
            }
            Log("window: focus lost to %s%s%s%s (%s)", exe, cls[0] ? " [" : "", cls, cls[0] ? "]" : "",
                !inWindow ? "fullscreen: the game stops until it's back" : HIWORD(wp) ? "minimized: the game stops" : "the game keeps running");
        }
        if (inWindow && !HIWORD(wp) && !IsIconic(hwnd)) return DefWindowProcA(hwnd, msg, wp, lp);
    }
    if (msg == WM_ACTIVATEAPP && !wp && inWindow && !IsIconic(hwnd)) return DefWindowProcA(hwnd, msg, wp, lp);
    if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE && inWindow) CheckFocusSoon();
    if (msg == WM_TIMER && wp == kFocusTimer) {
        KillTimer(hwnd, kFocusTimer);
        if (inWindow && GetForegroundWindow() == hwnd && !*kGameActive) {
            Log("window: still in front after losing the focus, game resumed");
            CallWindowProcA(g_gameProc, hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
        }
        return 0;
    }
    if (msg == WM_SETCURSOR && (HWND)wp == hwnd && inWindow) {
        ShowPointer(windowed);
        if (LOWORD(lp) != HTCLIENT) return DefWindowProcA(hwnd, msg, wp, lp);   // arrow / resize cursors on the frame
        SetCursor(windowed ? LoadCursor(nullptr, IDC_ARROW) : nullptr);         // the game's class has no cursor
        return TRUE;
    }
    if (windowed) {
        switch (msg) {
        case WM_SYSCOMMAND:   // title bar buttons, double-click, Win+arrow: Windows does them (not the game)
            switch (wp & 0xFFF0) {
            case SC_MINIMIZE: case SC_MAXIMIZE: case SC_RESTORE: case SC_SIZE: case SC_MOVE:
                return DefWindowProcA(hwnd, msg, wp, lp);
            }
            break;
        case WM_SIZING:   // dragging an edge keeps the game's aspect ratio
            if (g_bbW && g_bbH) {
                RECT* r = (RECT*)lp;
                int fw, fh;
                FrameSize(hwnd, fw, fh);
                const double a = (double)g_bbW / g_bbH;
                int cw = std::max(1, (int)(r->right - r->left) - fw), ch = std::max(1, (int)(r->bottom - r->top) - fh);
                if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) {
                    r->right = r->left + (int)std::lround(ch * a) + fw;
                } else {
                    ch = (int)std::lround(cw / a);
                    if (wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - ch - fh;
                    else r->bottom = r->top + ch + fh;
                }
                g_userSized = true;
                return TRUE;
            }
            break;
        case WM_GETMINMAXINFO: {   // not smaller than 320 x 180 (or the game's shape at that width)
            auto* mm = (MINMAXINFO*)lp;
            int fw, fh;
            FrameSize(hwnd, fw, fh);
            int minH = g_bbW && g_bbH ? (int)(320.0 * g_bbH / g_bbW) : 180;
            mm->ptMinTrackSize.x = 320 + fw;
            mm->ptMinTrackSize.y = minH + fh;
            return 0;
        }
        case WM_EXITSIZEMOVE:
            if (g_userSized && !IsZoomed(hwnd) && !IsIconic(hwnd)) {
                RECT c;
                GetClientRect(hwnd, &c);
                char s[32];
                std::snprintf(s, sizeof s, "%ldx%ld", c.right, c.bottom);
                g_size = s;
                Log("display: window resized to %s", s);
                SettingsWindowResized(g_size);
            }
            g_userSized = false;
            break;
        case WM_SIZE:
            g_barsAge = 1000;   // repaint the bars on the next frame
            break;
        }
    }
    if (msg == WM_ERASEBKGND && g_mode != Mode::Fullscreen) {   // black behind the picture (bars, resizing)
        RECT c;
        GetClientRect(hwnd, &c);
        FillRect((HDC)wp, &c, (HBRUSH)GetStockObject(BLACK_BRUSH));
        return 1;
    }
    return CallWindowProcA(g_gameProc, hwnd, msg, wp, lp);
}

void Subclass(HWND hwnd) {
    if (g_mode == Mode::Fullscreen || g_gameProc || !hwnd) return;
    g_gameProc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)&WindowProc);
    if (!g_gameProc) Log("display: could not subclass the game window (%lu)", GetLastError());
    else if (g_test.on) SetTimer(hwnd, kTestTimer, 500, nullptr);
}

// Client size for [Display] WindowSize at the game's resolution w x h, at most maxW x maxH (the work area less the
// frame). fit = as large as fits, never above 1:1; 720p etc. = that height at the game's aspect ratio; WxH as given.
// A size that doesn't fit is scaled down to fit, keeping its shape.
void WantedClient(UINT w, UINT h, int maxW, int maxH, int& cw, int& ch) {
    int pw = 0, ph = 0;
    const std::string& s = g_size;
    if (s.size() > 1 && s.back() == 'p') { ph = std::atoi(s.c_str()); pw = (int)std::lround(ph * (double)w / h); }
    else if (std::sscanf(s.c_str(), "%dx%d", &pw, &ph) != 2) pw = ph = 0;
    if (pw < 160 || ph < 90) { pw = (int)w; ph = (int)h; }   // fit
    double k = std::min({1.0, (double)maxW / pw, (double)maxH / ph});
    cw = std::max(1, (int)(pw * k)); ch = std::max(1, (int)(ph * k));
}

// Size and style the game window for the chosen mode (back buffer w x h).
void PlaceWindow(UINT w, UINT h) {
    if (g_mode == Mode::Fullscreen || !g_hwnd || !w || !h) return;
    if (IsZoomed(g_hwnd) || IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    Subclass(g_hwnd);
    if (g_test.on) { TestPlaceWindow(g_hwnd, 1280, 720); return; }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    LONG ex = GetWindowLongA(g_hwnd, GWL_EXSTYLE) & ~(WS_EX_TOPMOST | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE);
    if (g_mode == Mode::Borderless) {
        const RECT& m = mi.rcMonitor;
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(g_hwnd, GWL_EXSTYLE, ex);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        return;
    }
    const RECT& wa = mi.rcWork;
    RECT frame{0, 0, 0, 0};
    AdjustWindowRectEx(&frame, kWindowStyle, FALSE, ex);
    int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
    int cw, ch;
    WantedClient(w, h, wa.right - wa.left - fw, wa.bottom - wa.top - fh, cw, ch);
    int ww = cw + fw, wh = ch + fh;
    int x = wa.left + (wa.right - wa.left - ww) / 2, y = wa.top + (wa.bottom - wa.top - wh) / 2;
    SetWindowLongA(g_hwnd, GWL_STYLE, kWindowStyle);
    SetWindowLongA(g_hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(g_hwnd, HWND_NOTOPMOST, x, y, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

const char* ModeName(Mode m) { return m == Mode::Windowed ? "windowed" : m == Mode::Borderless ? "borderless" : "fullscreen"; }

// Frame pacing (perf.cpp) follows the screen's refresh when the game presents with vsync on a ~60 Hz screen.
void TellPacing(const D3DPRESENT_PARAMETERS* pp) {
    if (!pp) return;
    DEVMODEA dm{};
    dm.dmSize = sizeof dm;
    HMONITOR mon = MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXA mi{};
    mi.cbSize = sizeof mi;
    const char* dev = mon && GetMonitorInfoA(mon, &mi) ? mi.szDevice : nullptr;
    unsigned hz = EnumDisplaySettingsA(dev, ENUM_CURRENT_SETTINGS, &dm) ? dm.dmDisplayFrequency : 0;
    if (!pp->Windowed && pp->FullScreen_RefreshRateInHz) hz = pp->FullScreen_RefreshRateInHz;
    static bool vs = false, fs = false;
    static unsigned lastHz = ~0u;
    const bool vsync = pp->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
    const bool exclusive = !pp->Windowed;
    if (vsync == vs && hz == lastHz && exclusive == fs) return;
    vs = vsync;
    fs = exclusive;
    lastHz = hz;
    PerfSetDisplay(vsync, hz, exclusive);
}

HRESULT STDMETHODCALLTYPE ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    PhotoDeviceLost();   // its render targets live in the default pool: they must go before a reset
    RideBlurDeviceLost();
    Adjust(pp, nullptr);
    if (pp && !pp->Windowed && g_hwnd) {   // exclusive fullscreen wants a plain popup window
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    }
    const bool fromFullscreen = g_fs.valid && pp && pp->Windowed && g_resetFrom == Mode::Fullscreen && g_secondReset == 0 && !g_afterFirst;
    HRESULT hr = g_reset(dev, pp);
    g_afterFirst = false;
    if (SUCCEEDED(hr) && fromFullscreen) { g_secondReset = 3; g_afterFirst = true; }
    if (SUCCEEDED(hr)) g_resetFrom = g_mode;   // a later reset (alt-tab) isn't a switch from fullscreen
    // Only a change of mode places the window. Resets also happen when the game loses the focus (clicking another
    // program, minimizing): placing it then restored a minimized window, undid a move and raised it again.
    static Mode placed = Mode::Fullscreen;
    static bool placedOnce = false;
    if (SUCCEEDED(hr) && pp && (!placedOnce || placed != g_mode)) {
        placedOnce = true;
        placed = g_mode;
        PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
        if (g_mode != Mode::Fullscreen) CheckFocusSoon();
    }
    if (SUCCEEDED(hr)) TellPacing(pp);
    static Mode logged = g_mode;
    if (SUCCEEDED(hr) && logged != g_mode) { Log("display: now %s", ModeName(g_mode)); logged = g_mode; }
    if (FAILED(hr) && g_mode != g_resetFrom) {   // the new mode didn't work: the game retries with the old one
        Log("display: %s failed (0x%08lX), back to %s", ModeName(g_mode), (unsigned long)hr, ModeName(g_resetFrom));
        g_mode = g_resetFrom;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE TclHook(IDirect3DDevice9* dev) {
    if (g_forceReset.exchange(false)) return D3DERR_DEVICENOTRESET;
    return g_tcl(dev);
}

// In a window whose client area isn't the game's shape (maximized, resized by Windows): the picture keeps its
// shape, centred, black bars around it.
void PumpMessages();
// The game also empties its message queue only now and then, not every frame (0x460FB0 is called while it's paused,
// from the video player, from some pad reads): in a window only a few messages a second got through, so Windows
// showed the loading spinner and clicks went nowhere (user 2026-12-19). Every frame in window modes the queue is
// emptied here too, on the game's thread, before the frame is shown.
HRESULT PresentInner(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty);
HRESULT STDMETHODCALLTYPE PresentHook(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    const int64_t t0 = PerfNow();
    HRESULT hr = PresentInner(dev, src, dst, wnd, dirty);
    PerfPresent(t0, PerfNow());
    return hr;
}
HRESULT PresentInner(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    if (g_mode != Mode::Fullscreen && g_hwnd) PumpMessages();

    if (g_secondReset > 0 && --g_secondReset == 0 && g_mode != Mode::Fullscreen) {   // see g_secondReset
        Log("display: second reset after leaving fullscreen");
        g_forceReset = true;
        *(volatile uint8_t*)0x765558 = 1;
    }
    if (g_mode != Mode::Fullscreen && !src && !dst && !wnd && g_hwnd && g_bbW && g_bbH) {
        RECT c;
        if (GetClientRect(g_hwnd, &c) && c.right > 0 && c.bottom > 0) {
            const int cw = c.right, ch = c.bottom;
            int w = cw, h = (int)std::lround(cw * (double)g_bbH / g_bbW);
            if (h > ch) { h = ch; w = (int)std::lround(ch * (double)g_bbW / g_bbH); }
            if (cw - w > 1 || ch - h > 1) {
                RECT d{(cw - w) / 2, (ch - h) / 2, (cw - w) / 2 + w, (ch - h) / 2 + h};
                if (!EqualRect(&d, &g_dest) || ++g_barsAge > 30) { g_barsAge = 0; g_dest = d; PaintBars(c, d); }
                return g_present(dev, nullptr, &d, nullptr, nullptr);
            }
            g_dest = {};
        }
    }
    return g_present(dev, src, dst, wnd, dirty);
}

HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                           D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    Adjust(pp, focus);
    if (g_mode != Mode::Fullscreen && pp) PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
    HRESULT hr = g_createDevice(d3d, adapter, type, focus, flags, pp, out);
    if (SUCCEEDED(hr) && out && *out) {
        PatchVtbl(*out, 16, (void*)&ResetHook, (void**)&g_reset);
        PatchVtbl(*out, 3, (void*)&TclHook, (void**)&g_tcl);
        PatchVtbl(*out, 17, (void*)&PresentHook, (void**)&g_present);
        if (pp) {
            Log("display: %s %ux%u, present interval 0x%X, %u back buffer(s)", ModeName(g_mode), pp->BackBufferWidth,
                pp->BackBufferHeight, pp->PresentationInterval, pp->BackBufferCount);
            TellPacing(pp);
        }
    } else if (g_mode != Mode::Fullscreen) {
        Log("display: windowed device failed (0x%08lX)", (unsigned long)hr);
    }
    return hr;
}

IDirect3D9* WINAPI Create9Hook(UINT sdk) {
    if (!g_create9) g_create9 = *(Create9_t*)0x6162AC;   // thunk path: the IAT slot is bound by now
    IDirect3D9* d3d = g_create9(sdk);
    if (d3d) PatchVtbl(d3d, 16, (void*)&CreateDeviceHook, (void**)&g_createDevice);
    return d3d;
}


// The game's message loop (0x460FB0, called every frame) asks only for its main window's messages:
// PeekMessage(&m, [0x79CC68], 0, 0, PM_REMOVE). Everything else Windows posts to the game's thread (to the input
// method and text-service windows every program gets, or with no window) stays in the queue for ever. Windows then
// treats the game as still starting up: in a window the pointer showed the loading spinner and no click anywhere on
// the screen got through, not even on the game's own title bar (user 2026-12-19; capture and clip were clear and the
// frame never saw a click). This loop takes every message of the thread, like a normal program. WM_QUIT is dropped:
// the game quits on its own flag, set when its window is destroyed.
void PumpMessages() {
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) continue;
        TranslateMessage(&m);

        DispatchMessageA(&m);
    }
}

void __cdecl GamePump() {
    PumpMessages();
}

}  // namespace

void InstallDisplayMode() {
    const std::string& m = g_cfg.windowMode;
    g_mode = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
    if (g_test.on) g_mode = Mode::Windowed;   // background test: always a window (off-screen, test.cpp)
    g_size = g_cfg.windowSize;
    // Import thunk 0x5BFFC6: jmp [0x6162AC]. Works with renamed/proxy d3d9 imports (modded exes, wrappers).
    DWORD old;
    if (!HookImportThunk(0x5BFFC6, 0x6162AC, (void*)&Create9Hook)) {
        void** iat = (void**)0x6162AC;
        HMODULE d3d9 = GetModuleHandleA("d3d9.dll");
        void* real = d3d9 ? (void*)GetProcAddress(d3d9, "Direct3DCreate9") : nullptr;
        if (!real || *iat != real) { Log("display: Direct3DCreate9 import not found, window mode left alone"); return; }
        g_create9 = (Create9_t)real;
        VirtualProtect(iat, sizeof(void*), PAGE_READWRITE, &old);
        *iat = (void*)&Create9Hook;
        VirtualProtect(iat, sizeof(void*), old, &old);
    }
    // call dword ptr [0x6161D4] (ShowWindow) in the WM_ACTIVATE handler and device setup -> call GameShowWindow; nop
    int patched = 0;
    for (uintptr_t site : {(uintptr_t)0x460E82, (uintptr_t)0x460EB6, (uintptr_t)0x5B8D40}) {
        if (std::memcmp((void*)site, "\xFF\x15\xD4\x61\x61\x00", 6)) continue;
        uint8_t b[6] = {0xE8, 0, 0, 0, 0, 0x90};
        int32_t rel = (int32_t)((uintptr_t)&GameShowWindow - (site + 5));
        std::memcpy(b + 1, &rel, 4);
        VirtualProtect((void*)site, 6, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)site, b, 6);
        VirtualProtect((void*)site, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)site, 6);
        ++patched;
    }
    // Message loop 0x460FB0: mov eax,[0x79CC68]; sub esp,0x1C; push esi; mov esi,[0x6161FC] (PeekMessageA) -> jmp GamePump
    if (!std::memcmp((void*)0x460FB0, "\xA1\x68\xCC\x79\x00\x83\xEC\x1C\x56\x8B\x35\xFC\x61\x61\x00", 15)) {
        uint8_t b[5] = {0xE9, 0, 0, 0, 0};
        int32_t rel = (int32_t)((uintptr_t)&GamePump - (0x460FB0 + 5));
        std::memcpy(b + 1, &rel, 4);
        VirtualProtect((void*)0x460FB0, 5, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)0x460FB0, b, 5);
        VirtualProtect((void*)0x460FB0, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)0x460FB0, 5);
    } else {
        Log("display: message loop bytes differ, left alone");
    }    Log("display: %s mode requested, window size %s (window min/max calls patched: %d/3)", ModeName(g_mode), g_size.c_str(), patched);
}

void DisplaySetMode(const std::string& m) {
    Mode want = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
    if (want == g_mode) return;
    if (!g_reset || !g_tcl || !g_hwnd) { Log("display: no device hooks, %s mode after a restart", m.c_str()); return; }
    Mode was = g_mode;
    g_mode = want;
    ShowPointer(want == Mode::Windowed);
    CheckFocusSoon();
    if (was != Mode::Fullscreen && want != Mode::Fullscreen) {   // window <-> borderless: no reset needed
        PlaceWindow(g_bbW, g_bbH);
        Log("display: now %s", ModeName(want));
        return;
    }
    g_resetFrom = was;
    g_forceReset = true;
    *(volatile uint8_t*)0x765558 = 1;   // the game's device-lost flag: its main loop resets the device
    Log("display: switching %s -> %s", ModeName(was), ModeName(want));
}

void DisplaySetWindowSize(const std::string& size) {
    if (size == g_size) return;
    g_size = size;
    if (g_mode == Mode::Windowed && g_hwnd && g_bbW) {
        PlaceWindow(g_bbW, g_bbH);
        CheckFocusSoon();
        Log("display: window size %s", size.c_str());
    }
}
