// Window mode override. MTX.exe always creates an exclusive-fullscreen D3D9 device (Windowed is hard-coded 0
// in the present parameters at 0x765520). We wrap Direct3DCreate9 (IAT 0x6162AC), then IDirect3D9::CreateDevice
// and IDirect3DDevice9::Reset (vtable slot 16 on both), and switch the parameters to windowed. The back buffer
// keeps the game's resolution (the widescreen fix's); Present stretches it to the window's client area.
//   windowed   = normal window with a title bar: [Display] WindowSize (fit / 720p ... 2160p / WxH), resizable by
//                its edges (the game's aspect ratio is kept), minimize and maximize buttons
//   borderless = borderless window covering the whole monitor
//   fullscreen = unchanged
// A window of another shape (maximized, a monitor of another aspect ratio) gets the picture centred with black bars: its client area is cut to
// the picture (WM_NCCALCSIZE). Present is never given a place in the window: with more than one back buffer Windows refuses that
// (D3DERR_INVALIDCALL), and nothing was shown at all (user 2026-12-30: "supersampling makes the display disappear").
// The hooks are always installed, so the mode can change while the game runs (DisplaySetMode): windowed <->
// borderless only moves the window; to or from fullscreen sets the game's device-lost flag [0x765558] and makes
// TestCooperativeLevel (device vtable slot 3) report D3DERR_DEVICENOTRESET once. The game's handler (0x422890,
// called from the main loop) then releases its video memory, calls Reset with its parameters at 0x765520 (our
// ResetHook switches them) and restores everything.
#include "gpu_prof.h"
#include "surface.h"
#include "display.h"
#include "../fps/fps.h"
#include "flip.h"
#include "brightness.h"
#include "camera.h"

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
#include "mouse.h"
#include "log.h"
#include "patches.h"
#include "perf.h"
#include "precise_wait.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "settings_menu.h"
#include "sharpen.h"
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
UINT g_goodW = 0, g_goodH = 0;           // the last size the device was made or reset at (ResetUntilDone)
// Supersampling (from Tsune-Reient's MTXSupersampling plugin, pull request #2; built in 2026-12-30): the back buffer is made 2 to 4 times the game's
// size each way and shrunk when it is shown (sharpen.cpp, or Present itself). Live: the game's own device-lost handler frees everything, resets the
// device and makes its render targets again from the parameters, whose size ResetHook has changed. Not in exclusive fullscreen, where the back buffer is
// the screen's resolution: borderless then.
UINT g_baseW = 0, g_baseH = 0;           // the game's own size
UINT g_mostW = 8192, g_mostH = 8192;     // the largest the card can do
int g_scale = 1, g_scaleWant = 1;        // what the device has, and what was picked
std::atomic<bool> g_forceReset{false};   // a mode change waits for the game's reset
Mode g_resetFrom = Mode::Fullscreen;     // mode before that change (back to it if the reset fails)
std::string g_size = "fit";              // window size (DisplaySetWindowSize); game thread
bool g_userSized = false;                // the window edges were dragged (saved when the drag ends)
// Leaving exclusive fullscreen: the first Reset to a window leaves the screen frozen on the last fullscreen frame and
// the desktop unclickable until alt-tab (user's screen recording 2026-12-19). Alt-tab makes the game's WM_ACTIVATE
// handler flag a lost device, and that second Reset (window to window) brings everything back: asked for here a few
// frames after the first one.
int g_secondReset = 0;
bool g_afterFirst = false;   // the next Reset is that second one (not another switch from fullscreen)
// Going to fullscreen while playing (user 2026-12-28: "when I switch to fs, the inputs and sounds still work but the display is frozen"): that way
// there was one Reset only, with a window that wasn't topmost and one row too tall. Now the window is first made what it is at a start in
// fullscreen (FullscreenWindow), and a second Reset follows here too. Until that one is done g_resetFrom stays the old mode: the way back.
bool g_entering = false;
DWORD g_reportAt = 0;        // when to write down how the window stands after a change of mode (0: nothing to report)
unsigned g_shown = 0;        // pictures handed over since that change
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

void ScaledSize(int scale, UINT& w, UINT& h) {
    const double k = std::min({(double)scale, (double)g_mostW / g_baseW, (double)g_mostH / g_baseH});   // (both sides alike: the shape stays)
    w = g_baseW; h = g_baseH;
    if (scale > 1 && k > 1) { w = (UINT)(g_baseW * k) & ~1u; h = (UINT)(g_baseH * k) & ~1u; }
}
// The game works out its picture's size once, at the start (width, height, two scales and two more sizes): told of the new one before it goes on.
void TellGameSize(UINT w, UINT h) {
    auto &gw = *(volatile int*)0x765710, &gh = *(volatile int*)0x765714, &x = *(volatile int*)0x76572C, &y = *(volatile int*)0x765730;
    auto &sx = *(volatile float*)0x765724, &sy = *(volatile float*)0x765728;
    if (gw <= 0 || gh <= 0 || (gw == (int)w && gh == (int)h)) return;
    const double kx = (double)w / gw, ky = (double)h / gh;
    sx = (float)(sx * kx); sy = (float)(sy * ky);
    x = (int)std::lround(x * kx); y = (int)std::lround(y * ky);
    gw = (int)w; gh = (int)h;
}

bool g_plainBuffers = false;   // the card refused the spare pictures: the game's own count
void Adjust(D3DPRESENT_PARAMETERS* pp, HWND focus) {
    if (!pp) return;
    HWND w = pp->hDeviceWindow ? pp->hDeviceWindow : focus;
    if (w) { g_hwnd = w; KeysInstall(w); }
    g_bbW = pp->BackBufferWidth; g_bbH = pp->BackBufferHeight;
    // Vsync in every mode. The game asks for DEFAULT (vsync, the runtime's coarse wait); ONE is the documented
    // "wait for every refresh" value. Explicit VSync Off may tear in borderless (Windows shows a window covering the whole
    // screen directly, without the compositor: user 2026-12-19).
    // In a normal window it is the other way round (user 2026-12-27: "it stutters and im having immense dips"): Windows' compositor shows
    // the window and it can't tear, but Present with ONE waited up to two refreshes more, 28 ms a frame on the average with the game's
    // work at 4 ms: 30 fps. There Present doesn't wait; the 60 fps limiter paces it, in step with the screen (perf.cpp).
    // Borderless had the same (user's log 2026-12-27: 30-45 fps, Present 20-28 ms with the card's work at 5-7). It goes through the compositor too
    // now: its window is one row taller than the screen (PlaceWindow), so Windows doesn't show it directly and it can't tear.
    static UINT own = pp->PresentationInterval;
    // Capture the chosen INI value independently of the menu gate: device creation may precede QB parsing.
    // Until the native Camera page is verified, use Auto. A later device reset can apply the captured choice.
    static const int syncAtStart = g_cfg.vsync;   // at startup only (restart for VSync)
    const int syncChoice = FpsVSyncChoice(syncAtStart);
    static_assert(FpsPresentationInterval(1, 0) == D3DPRESENT_INTERVAL_ONE &&
                  FpsPresentationInterval(2, 0) == D3DPRESENT_INTERVAL_IMMEDIATE);
    if (syncChoice) pp->PresentationInterval = FpsPresentationInterval(syncChoice, pp->PresentationInterval);
    else if (g_cfg.preciseFrameLimiter && own == D3DPRESENT_INTERVAL_DEFAULT)
        pp->PresentationInterval = g_mode != Mode::Fullscreen && !(g_test.on && g_test.oldSync) ? D3DPRESENT_INTERVAL_IMMEDIATE : D3DPRESENT_INTERVAL_ONE;
    // Spare pictures: with one, Present waited up to 50 ms for the card to be done with it while the desktop or another program had the
    // card. Measured with such a load: 50 of 600 pictures late with 1, 1-3 with 3 (and the even hand-over in perf.cpp).
    static UINT ownCount = pp->BackBufferCount;
    // Borderless and fullscreen too (user 2026-12-27: "when I do a race, the starting gave me frame slowdowns"): with one, a picture a
    // millisecond late waited for the next refresh, and the game with it, so 17 ms of work made 33.
    const UINT spare = g_mode != Mode::Fullscreen ? 3 : 2;
    pp->BackBufferCount = g_cfg.preciseFrameLimiter && !g_plainBuffers && !(g_test.on && g_test.oldSync) ? std::max(spare, ownCount) : ownCount;
    if (pp->BackBufferCount > 1) pp->SwapEffect = D3DSWAPEFFECT_DISCARD;   // (COPY allows only one)
    if (g_test.on && g_test.backBuffers) pp->BackBufferCount = g_test.backBuffers;
    if (g_test.on && g_test.cost) pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;   // cost=: as fast as it goes
    if (!pp->Windowed) g_fs = {pp->FullScreen_RefreshRateInHz, pp->BackBufferFormat, pp->SwapEffect, true};
    if (g_mode == Mode::Fullscreen) {
        if (pp->Windowed && g_fs.valid) {   // back from a window: the game's own values again
            pp->Windowed = FALSE;
            pp->FullScreen_RefreshRateInHz = g_fs.refresh;
            pp->BackBufferFormat = g_fs.format;
            pp->SwapEffect = g_fs.swap;
        }
        if (pp->SwapEffect == D3DSWAPEFFECT_FLIPEX) pp->BackBufferCount = std::max<UINT>(pp->BackBufferCount, 2);
        return;
    }
    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    pp->BackBufferFormat = D3DFMT_UNKNOWN;   // desktop format
    pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    if (FlipOn()) {
        pp->SwapEffect = D3DSWAPEFFECT_FLIPEX;
        pp->BackBufferCount = std::max<UINT>(pp->BackBufferCount, 2);
        pp->MultiSampleType = D3DMULTISAMPLE_NONE;
        pp->MultiSampleQuality = 0;
        pp->Flags &= ~(DWORD)D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    }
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

// The game sizes its window right after it has settled on the size it draws at (0x65FDCC x 0x65FDD0, the widescreen fix's) and before it
// makes the device from that. User 2026-12-27: "i am having dips": they play in a 720p window, and the game drew 1920x1080 for it, more
// than twice the pixels that can be seen. Drawing at the window's own size takes half the time (measured on their Radeon 610M: 5.5 ms
// a frame instead of 11.6 with everything on) and needs no shrinking. [Display] RenderSize=full: as before.
void WantedClient(UINT w, UINT h, int maxW, int maxH, int& cw, int& ch);
constexpr DWORD kFrameStyle = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
BOOL WINAPI GameSizeWindow(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) {
    auto &w = *(volatile UINT*)0x65FDCC, &h = *(volatile UINT*)0x65FDD0;
    // Borderless too (the picked WindowSize, stretched over the screen): user 2026-12-27: "borderless ran smoothly near 60", drawn at 720p
    if (g_mode != Mode::Fullscreen && g_cfg.renderWindow && w >= 640 && h >= 360 && (!g_test.on || g_test.renderWindow)) {
        MONITORINFO mi{sizeof mi};
        RECT f{0, 0, 0, 0};
        AdjustWindowRectEx(&f, kFrameStyle, FALSE, 0);
        int cw = 0, ch = 0;
        if (GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            if (g_mode == Mode::Borderless) WantedClient(w, h, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, cw, ch);
            else WantedClient(w, h, mi.rcWork.right - mi.rcWork.left - (f.right - f.left), mi.rcWork.bottom - mi.rcWork.top - (f.bottom - f.top), cw, ch);
            // never more than before, never under 640 x 360 (the menus' small print)
            const double k = std::max(std::min((double)cw / w, (double)ch / h), std::max(640.0 / w, 360.0 / h));
            if (k < 0.99) {
                const UINT nw = ((UINT)std::lround(w * k) + 1) & ~1u, nh = ((UINT)std::lround(h * k) + 1) & ~1u;
                Log("display: drawn at the window's size, %ux%u instead of %ux%u", nw, nh, w, h);
                w = nw; h = nh;
                cx = (int)nw; cy = (int)nh;
            }
        }
    }
    return SetWindowPos(hwnd, after, x, y, cx, cy, flags);
}

void FrameSize(HWND hwnd, int& fw, int& fh) {
    RECT f{0, 0, 0, 0};
    AdjustWindowRectEx(&f, (DWORD)GetWindowLongA(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongA(hwnd, GWL_EXSTYLE));
    fw = f.right - f.left; fh = f.bottom - f.top;
}

// The client area is the picture's place: less the row below the screen (OneRowMore), and in the picture's shape.
bool OneRowMore();
void CutToPicture(RECT& c) {
    const int cw = c.right - c.left, ch = c.bottom - c.top - (OneRowMore() ? 1 : 0);
    if (cw < 2 || ch < 2 || !g_bbW || !g_bbH) return;
    int w = cw, h = (int)std::lround(cw * (double)g_bbH / g_bbW);
    if (h > ch) { h = ch; w = (int)std::lround(ch * (double)g_bbW / g_bbH); }
    if (cw - w <= 1 && ch - h <= 1) { w = cw; h = ch; }
    c.left += (cw - w) / 2; c.top += (ch - h) / 2;
    c.right = c.left + w; c.bottom = c.top + h;
}
// Black between the window's frame and the picture.
void PaintBars(HWND hwnd) {
    RECT w, c, f{0, 0, 0, 0};
    POINT o{0, 0};
    if (!GetWindowRect(hwnd, &w) || !GetClientRect(hwnd, &c) || !ClientToScreen(hwnd, &o)) return;
    AdjustWindowRectEx(&f, (DWORD)GetWindowLongA(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongA(hwnd, GWL_EXSTYLE));
    OffsetRect(&c, o.x - w.left, o.y - w.top);
    const RECT in{-f.left, -f.top, w.right - w.left - f.right, w.bottom - w.top - f.bottom};
    const RECT bars[4] = {{in.left, in.top, in.right, c.top}, {in.left, c.bottom, in.right, in.bottom}, {in.left, c.top, c.left, c.bottom}, {c.right, c.top, in.right, c.bottom}};
    HDC dc = GetWindowDC(hwnd);
    if (!dc) return;
    for (const RECT& r : bars) if (r.right > r.left && r.bottom > r.top) FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    ReleaseDC(hwnd, dc);
}

// The game hides the cursor once (ShowCursor(FALSE) at 0x5B8E8F, its only call) and never reads the mouse. Windowed:
// the pointer is shown on the title bar and the frame, and over the picture only in the menus while the mouse is used, as in borderless and fullscreen
// (user 2026-12-28: "hide the mouse in game and loading"), or while another program is in front.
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
        const bool pointer = MouseInMenu() || (windowed && !KeysFront());
        ShowPointer(windowed || pointer);
        if (LOWORD(lp) != HTCLIENT) return DefWindowProcA(hwnd, msg, wp, lp);   // arrow / resize cursors on the frame
        SetCursor(pointer ? MousePointer() : nullptr);         // the game's class has no cursor
        return TRUE;
    }
    if (inWindow && !FlipOn()) {
        if (msg == WM_NCCALCSIZE && wp) {
            const LRESULT r = DefWindowProcA(hwnd, msg, wp, lp);
            CutToPicture(((NCCALCSIZE_PARAMS*)lp)->rgrc[0]);
            return r;
        }
        if (msg == WM_NCPAINT || msg == WM_NCACTIVATE) {
            const LRESULT r = CallWindowProcA(g_gameProc, hwnd, msg, wp, lp);
            PaintBars(hwnd);
            return r;
        }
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

// borderless without the wait in Present: see Adjust
bool OneRowMore() { return g_mode == Mode::Borderless && g_cfg.preciseFrameLimiter && (!g_test.on || g_test.bars) && !FlipOn(); }
void LogWindow(const char* when);
// Size and style the game window for the chosen mode (back buffer w x h).
void PlaceWindow(UINT w, UINT h) {
    if (g_mode == Mode::Fullscreen || !g_hwnd || !w || !h) return;
    if (g_baseW) { w = g_baseW; h = g_baseH; }   // supersampled: the window stays the size it would be
    if (IsZoomed(g_hwnd) || IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    Subclass(g_hwnd);
    if (g_test.on) { TestPlaceWindow(g_hwnd, 1280, g_test.bars ? 720 + g_test.bars : 720); LogWindow("test"); return; }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    LONG ex = GetWindowLongA(g_hwnd, GWL_EXSTYLE) & ~(WS_EX_TOPMOST | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE);
    if (g_mode == Mode::Borderless) {
        const RECT& m = mi.rcMonitor;
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(g_hwnd, GWL_EXSTYLE, ex);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top + (OneRowMore() ? 1 : 0), SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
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

// The window as the game makes it for fullscreen (0x5F4FA0): a topmost popup, exactly the screen.
void FullscreenWindow(IDirect3DDevice9* dev) {
    if (IsZoomed(g_hwnd) || IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    MONITORINFO mi{sizeof mi};
    HMONITOR mon = nullptr;   // the device's screen: the window can stand on another
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (IDirect3D9* d3d = nullptr; dev && SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(dev->GetDirect3D(&d3d)) && d3d) {
        mon = d3d->GetAdapterMonitor(cp.AdapterOrdinal);
        d3d->Release();
    }
    const bool known = GetMonitorInfoA(mon ? mon : MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi) != 0;
    const RECT& m = mi.rcMonitor;
    SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(g_hwnd, HWND_TOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | (known ? 0 : SWP_NOMOVE | SWP_NOSIZE));
}
void LogWindow(const char* when) {
    RECT r{};
    GetWindowRect(g_hwnd, &r);
    RECT c{};
    GetClientRect(g_hwnd, &c);
    Log("display: %s: window %ld,%ld %ldx%ld, picture %ldx%ld, style %08lX/%08lX, %s, game %s", when, r.left, r.top, r.right - r.left, r.bottom - r.top, c.right, c.bottom,
        (unsigned long)GetWindowLongA(g_hwnd, GWL_STYLE), (unsigned long)GetWindowLongA(g_hwnd, GWL_EXSTYLE),
        GetForegroundWindow() == g_hwnd ? "in front" : "not in front", *kGameActive ? "running" : "stopped");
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
    static bool vs = false, fs = true;
    static unsigned lastHz = ~0u;
    const bool vsync = pp->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
    const bool exclusive = !pp->Windowed;
    if (vsync == vs && hz == lastHz && exclusive == fs) return;
    vs = vsync;
    fs = exclusive;
    lastHz = hz;
    PerfSetDisplay(vsync, hz, exclusive);
}

IDirect3DQuery9* g_flush = nullptr;
void PumpMessages();
bool g_noFullscreen = false;   // refused since it was picked: not asked for again until another mode has been
// The screen the device belongs to, in real pixels (its window can stand on another, and Windows' scaling makes a monitor look smaller to the game)
bool ScreenOf(IDirect3DDevice9* dev, D3DDISPLAYMODE& m) {
    D3DDEVICE_CREATION_PARAMETERS cp{};
    IDirect3D9* d3d = nullptr;
    if (!dev || FAILED(dev->GetCreationParameters(&cp)) || FAILED(dev->GetDirect3D(&d3d)) || !d3d) return false;
    const bool ok = SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &m)) && m.Width && m.Height;
    d3d->Release();
    return ok;
}
HRESULT TryReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    if (g_test.on && g_test.resetFail > 0) { --g_test.resetFail; Log("test: reset refused"); return D3DERR_DEVICELOST; }
    if (!pp || pp->Windowed) return g_reset(dev, pp);
    if (g_test.on && g_test.fakeFs) {   // the same steps, in a window
        D3DPRESENT_PARAMETERS w = *pp;
        w.Windowed = TRUE;
        w.FullScreen_RefreshRateInHz = 0;
        Log("test: fullscreen, in a window");
        return g_reset(dev, &w);
    }
    if (g_test.on) { Log("test: real fullscreen, refused"); return D3DERR_INVALIDCALL; }   // (never on the user's screen)
    IDirect3DDevice9Ex* ex = nullptr;
    if (!FlipOn() || FAILED(dev->QueryInterface(__uuidof(IDirect3DDevice9Ex), (void**)&ex)) || !ex) return g_reset(dev, pp);
    // Real fullscreen on a window's device (flip.cpp; user 2026-12-28: "if I go to switch to fs from windowed/borderless, it doesnt switch to there"):
    // the picture is as large as the screen (DisplaySetMode), so its resolution stays as it is.
    if (D3DDISPLAYMODE dm; ScreenOf(dev, dm)) pp->FullScreen_RefreshRateInHz = dm.RefreshRate;
    D3DDISPLAYMODEEX m{sizeof m, pp->BackBufferWidth, pp->BackBufferHeight, pp->FullScreen_RefreshRateInHz, pp->BackBufferFormat, D3DSCANLINEORDERING_PROGRESSIVE};
    HRESULT hr = ex->ResetEx(pp, &m);
    if (FAILED(hr) && hr != D3DERR_DEVICELOST && pp->SwapEffect != D3DSWAPEFFECT_FLIPEX) {
        const D3DPRESENT_PARAMETERS was = *pp;
        pp->SwapEffect = D3DSWAPEFFECT_FLIPEX;
        pp->BackBufferCount = std::max<UINT>(pp->BackBufferCount, 2);
        const HRESULT first = hr;
        hr = ex->ResetEx(pp, &m);
        Log("display: fullscreen 0x%08lX, by flipping 0x%08lX", (unsigned long)first, (unsigned long)hr);
        if (FAILED(hr)) *pp = was;
    }
    ex->Release();
    return hr;
}
// A 9Ex device in fullscreen is never "lost" to the game, though it is when the player goes to another program: told apart here, in the words the game knows.
HRESULT Cooperative(IDirect3DDevice9* dev) {
    HRESULT hr = g_tcl(dev);
    IDirect3DDevice9Ex* ex = nullptr;
    if (!FlipOn() || g_mode != Mode::Fullscreen || g_resetFrom != Mode::Fullscreen || FAILED(hr) || FAILED(dev->QueryInterface(__uuidof(IDirect3DDevice9Ex), (void**)&ex)) || !ex) return hr;
    const HRESULT st = ex->CheckDeviceState(g_hwnd);
    ex->Release();
    static DWORD last = 0;
    if (st == S_PRESENT_OCCLUDED) return D3DERR_DEVICELOST;
    if ((st == S_PRESENT_MODE_CHANGED || FAILED(st)) && GetTickCount() - last > 2000) { last = GetTickCount(); return D3DERR_DEVICENOTRESET; }
    return hr;
}
// The game (0x422890) frees everything it has on the card and then resets the device once. If Windows says no, it goes on drawing with what it has
// just freed, and frees it a second time a frame later: a crash (user 2026-12-27: "the game crashes when switching window modes"). So it never hears
// a no: asked again here until it works, and when real fullscreen isn't to be had, the whole screen without a border.
HRESULT ResetUntilDone(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp, HRESULT hr) {
    if (g_test.on && g_test.oldReset) return hr;
    Log("display: the reset was refused (0x%08lX), trying again", (unsigned long)hr);
    const DWORD start = GetTickCount();
    DWORD from = start, limit = start;   // 1.5 s for fullscreen, 30 s in all, not counting the time the player is in another program
    int tries = 0;
    while (FAILED(hr) && GetTickCount() - limit < 30000 && IsWindow(g_hwnd)) {
        PumpMessages();   // (the screen comes back through a message)
        Sleep(30);
        if (IsIconic(g_hwnd)) from = GetTickCount();
        if (GetTickCount() - from > (hr == D3DERR_INVALIDCALL ? 300u : 1500u) && g_mode == Mode::Fullscreen && g_resetFrom != Mode::Fullscreen) {
            Log("display: no fullscreen (0x%08lX), borderless instead", (unsigned long)hr);
            g_mode = Mode::Borderless;
            g_noFullscreen = true;
            Adjust(pp, nullptr);
        }
        // supersampling: up to four times the size, which the card can lack the memory for: the size that worked before
        if (GetTickCount() - from > (hr == D3DERR_DEVICELOST ? 1500u : 300u) && g_mode != Mode::Fullscreen && g_goodW && (pp->BackBufferWidth != g_goodW || pp->BackBufferHeight != g_goodH)) {
            Log("display: no %ux%u (0x%08lX), %ux%u as before", pp->BackBufferWidth, pp->BackBufferHeight, (unsigned long)hr, g_goodW, g_goodH);
            pp->BackBufferWidth = g_goodW;
            pp->BackBufferHeight = g_goodH;
            Adjust(pp, nullptr);
        }
        if (Cooperative(dev) == D3DERR_DEVICELOST) { hr = D3DERR_DEVICELOST; limit = GetTickCount(); continue; }
        ++tries;
        hr = TryReset(dev, pp);
    }
    Log("display: reset %s after %lu ms, %d more tries (0x%08lX)", SUCCEEDED(hr) ? "done" : "NOT done", GetTickCount() - start, tries, (unsigned long)hr);
    return hr;
}
HRESULT STDMETHODCALLTYPE ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    PhotoDeviceLost();   // its render targets live in the default pool: they must go before a reset
    RideBlurDeviceLost();
    SharpenRelease();
    if (g_flush) { g_flush->Release(); g_flush = nullptr; }
    ProfRelease();
    if (pp && g_baseW && g_scaleWant != g_scale) ScaledSize(g_scaleWant, pp->BackBufferWidth, pp->BackBufferHeight);
    Adjust(pp, nullptr);
    static Mode placed = Mode::Fullscreen;   // the mode the window stands in
    const bool entering = pp && !pp->Windowed && g_resetFrom != Mode::Fullscreen, second = g_entering;
    if (pp && !pp->Windowed && g_hwnd) {   // exclusive fullscreen wants a plain popup window
        if (entering && !g_test.on) FullscreenWindow(dev);
        else {
            SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(g_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | (g_test.on ? SWP_NOACTIVATE : 0));
        }
        placed = Mode::Fullscreen;   // (refused and back to borderless: placed again)
    }
    const bool fromFullscreen = g_fs.valid && pp && pp->Windowed && g_resetFrom == Mode::Fullscreen && g_secondReset == 0 && !g_afterFirst;
    HRESULT hr = TryReset(dev, pp);
    if (FAILED(hr) && hr != D3DERR_DEVICELOST && pp && !g_plainBuffers && pp->BackBufferCount > 1 && (pp->Windowed || !FlipOn())) {
        Log("display: %u back buffers refused (0x%08lX), the game's own count", pp->BackBufferCount, (unsigned long)hr);
        g_plainBuffers = true;
        Adjust(pp, nullptr);
        hr = TryReset(dev, pp);
    }
    if (FAILED(hr) && pp) hr = ResetUntilDone(dev, pp, hr);
    g_afterFirst = false;
    if (SUCCEEDED(hr) && fromFullscreen) { g_secondReset = 3; g_afterFirst = true; }
    g_entering = false;
    if (SUCCEEDED(hr) && entering) {
        if (g_mode == Mode::Fullscreen && !second) { g_secondReset = 3; g_entering = true; }   // the first of two
        else if (g_mode == Mode::Fullscreen) g_secondReset = 0;
        else if (second) { g_secondReset = 3; g_afterFirst = true; }   // had been in fullscreen, and out again
    }
    if (SUCCEEDED(hr) && !g_entering) g_resetFrom = g_mode;   // a later reset (alt-tab) isn't a switch from fullscreen
    // Only a change of mode places the window. Resets also happen when the game loses the focus (clicking another
    // program, minimizing): placing it then restored a minimized window, undid a move and raised it again.
    static bool placedOnce = false;
    if (SUCCEEDED(hr) && pp && (!placedOnce || placed != g_mode)) {
        placedOnce = true;
        placed = g_mode;
        PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
        if (g_mode != Mode::Fullscreen) CheckFocusSoon();
    }
    if (SUCCEEDED(hr) && pp) {
        if (g_goodW && (pp->BackBufferWidth != g_goodW || pp->BackBufferHeight != g_goodH)) {
            Log("display: now drawn at %ux%u", pp->BackBufferWidth, pp->BackBufferHeight);
            TellGameSize(pp->BackBufferWidth, pp->BackBufferHeight);
        }
        if (g_baseW && g_scaleWant != g_scale) {
            UINT w, h;
            ScaledSize(g_scaleWant, w, h);
            if (pp->BackBufferWidth == w && pp->BackBufferHeight == h) g_scale = g_scaleWant;
            else { Log("display: %dx supersampling refused, %dx stays", g_scaleWant, g_scale); SettingsSupersampling(g_scaleWant = g_scale); }
        }
        g_goodW = pp->BackBufferWidth; g_goodH = pp->BackBufferHeight;
    }
    if (SUCCEEDED(hr)) TellPacing(pp);
    static Mode logged = g_mode;
    if (SUCCEEDED(hr) && logged != g_mode) {
        Log("display: now %s", ModeName(g_mode));
        logged = g_mode;
        g_shown = 0;
        g_reportAt = GetTickCount() + 1500;
    }
    if (FAILED(hr) && g_mode != g_resetFrom) {   // the new mode didn't work: the game retries with the old one
        Log("display: %s failed (0x%08lX), back to %s", ModeName(g_mode), (unsigned long)hr, ModeName(g_resetFrom));
        g_mode = g_resetFrom;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE TclHook(IDirect3DDevice9* dev) {
    if (g_forceReset) {
        if (g_mode == Mode::Fullscreen && IsIconic(g_hwnd)) return D3DERR_DEVICELOST;   // the player is in another program: when they are back
        g_forceReset = false;
        return D3DERR_DEVICENOTRESET;
    }
    return Cooperative(dev);
}

void PumpMessages();
void PumpBeforePresent();
// The game also empties its message queue only now and then, not every frame (0x460FB0 is called while it's paused,
// from the video player, from some pad reads): in a window only a few messages a second got through, so Windows
// showed the loading spinner and clicks went nowhere (user 2026-12-19). Every frame in window modes the queue is
// emptied here too, on the game's thread, before the frame is shown.
HRESULT PresentInner(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty);
HRESULT STDMETHODCALLTYPE PresentHook(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    if ((g_scale > 1 || g_cfg.sharpening > 0) && !src && !dst && !wnd) SharpenFrame(dev, g_hwnd);
    if (g_test.on) BrightnessTestPresent(dev);
    if (g_test.on && g_test.modeAt) {
        static int step = 0;
        const int t = (int)((GetTickCount() - g_test.t0) / 1000);
        static const char* const kModes[] = {"borderless", "fullscreen", "windowed", "fullscreen", "windowed"};
        if (step < 5 && t >= g_test.modeAt + 4 * step) DisplaySetMode(kModes[step++]);
    }
    CameraFrameDone();
    SurfaceIdle(dev);
    ProfFrame(dev);
    const int64_t t0 = PerfNow();
    HRESULT hr = PresentInner(dev, src, dst, wnd, dirty);
    PerfPresent(t0, PerfNow());
    ProfMark(dev, "");
    static HRESULT was = S_OK;
    static int changes = 0;
    if (hr != was && changes < 40) { ++changes; Log("display: Present says 0x%08lX (before: 0x%08lX)", (unsigned long)hr, (unsigned long)was); }
    was = hr;
    ++g_shown;
    if (g_reportAt && (LONG)(GetTickCount() - g_reportAt) >= 0 && g_hwnd) {
        g_reportAt = 0;
        char s[80];
        std::snprintf(s, sizeof s, "%s for 1.5 s, %u pictures", ModeName(g_mode), g_shown);
        LogWindow(s);
    }
    // The screen can be taken away without the window losing the focus (a change of mode: user 2026-12-27, windowed -> fullscreen). The
    // game only looks for that after losing the focus and went on drawing into nothing: told here, it resets the device itself.
    if (hr == D3DERR_DEVICELOST || hr == D3DERR_DEVICENOTRESET || (FlipOn() && g_mode == Mode::Fullscreen && g_resetFrom == Mode::Fullscreen && (hr == S_PRESENT_OCCLUDED || hr == S_PRESENT_MODE_CHANGED))) {
        static int told = 0;
        if (told < 20) { ++told; Log("display: the screen was taken away (0x%08lX), the game gets it back", (unsigned long)hr); }
        *(volatile uint8_t*)0x765558 = 1;
    }
    return hr;
}
extern "C" volatile int g_bmtxInPresent = 0;   // for cpupair (tests)
HRESULT PresentInner(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    struct In { In() { g_bmtxInPresent = 1; } ~In() { g_bmtxInPresent = 0; } } in;
    // fullscreen: only while the mouse is used in a menu
    const int64_t m0 = PerfNow();
    if ((g_mode != Mode::Fullscreen || MouseInMenu()) && g_hwnd) PumpBeforePresent();
    const int64_t m1 = PerfNow();
    if (const int64_t at = PerfHandOver()) {
        // the card starts on the frame now, not when Present is called
        if (!g_flush && FAILED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &g_flush))) g_flush = nullptr;
        if (g_flush) { g_flush->Issue(D3DISSUE_END); g_flush->GetData(nullptr, 0, D3DGETDATA_FLUSH); }
        PreciseWaitUntil(at);
    }
    PerfHandedOver(PerfNow(), m1 - m0);
    if (g_mode == Mode::Borderless && !g_test.on) {   // the pointer comes and goes without the mouse moving (controller used)
        static bool was = false;
        if (const bool now = MouseInMenu(); now != was) { was = now; ShowPointer(now); if (now) SetCursor(MousePointer()); }
    } else if (g_mode == Mode::Windowed && g_hwnd) {
        static bool was = true;
        if (const bool now = MouseInMenu(); now != was && (KeysFront() || g_test.on)) {
            was = now;
            if (g_test.on) Log("mouse test: pointer %s", now ? "shown" : "hidden");
            POINT p; RECT c;
            if (!g_test.on && GetCursorPos(&p) && WindowFromPoint(p) == g_hwnd && ScreenToClient(g_hwnd, &p) && GetClientRect(g_hwnd, &c) && PtInRect(&c, p)) SetCursor(now ? MousePointer() : nullptr);
        }
    }

    if (g_secondReset > 0 && !IsIconic(g_hwnd) && --g_secondReset == 0 && (g_mode != Mode::Fullscreen || g_entering)) {   // see g_secondReset, g_entering (minimized: when it is back)
        Log("display: second reset after %s fullscreen", g_mode == Mode::Fullscreen ? "going to" : "leaving");
        g_forceReset = true;
        *(volatile uint8_t*)0x765558 = 1;
    }
    if (g_mode != Mode::Fullscreen || FlipOn()) return g_present(dev, nullptr, nullptr, nullptr, nullptr);   // (always the whole client area)
    return g_present(dev, src, dst, wnd, dirty);
}

HRESULT MakeDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    Adjust(pp, focus);
    if (g_mode != Mode::Fullscreen && pp) PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
    HRESULT hr = E_FAIL;
    if (FlipOn()) {
        IDirect3D9Ex* ex = nullptr;
        IDirect3DDevice9Ex* dev = nullptr;
        bool fits = !(g_test.on && g_test.flipBad);   // a screen of another shape needs bars at the sides, which flip can't do
        MONITORINFO mi{sizeof mi};
        if (g_mode == Mode::Borderless && pp && g_bbW && g_bbH && GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            const double w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
            if (std::fabs(w / h - (double)g_bbW / g_bbH) > 0.01) fits = false;
        }
        if (fits && g_mode != Mode::Fullscreen && SUCCEEDED(d3d->QueryInterface(__uuidof(IDirect3D9Ex), (void**)&ex)) && ex) {
            hr = ex->CreateDeviceEx(adapter, type, focus, flags, pp, nullptr, &dev);
            ex->Release();
        }
        if (SUCCEEDED(hr) && dev) { *out = dev; dev->SetMaximumFrameLatency(3); FlipInstall(dev); }
        else { Log("display: no flip device (0x%08lX), the usual way", (unsigned long)hr); FlipFailed(); Adjust(pp, focus); PlaceWindow(g_bbW, g_bbH); }
        if (!FlipOn()) if (IDirect3D9* plain = g_create9(D3D_SDK_VERSION)) {   // a 9Ex object's devices have no managed textures
            hr = g_createDevice(plain, adapter, type, focus, flags, pp, out);
            plain->Release();   // (the device keeps it)
        }
    }
    if (!FlipOn() && FAILED(hr)) hr = g_createDevice(d3d, adapter, type, focus, flags, pp, out);
    if (FAILED(hr) && pp && !g_plainBuffers && pp->BackBufferCount > 1) {
        Log("display: %u back buffers refused (0x%08lX), the game's own count", pp->BackBufferCount, (unsigned long)hr);
        g_plainBuffers = true;
        Adjust(pp, focus);
        hr = g_createDevice(d3d, adapter, type, focus, flags, pp, out);
    }
    if (SUCCEEDED(hr) && out && *out) {
        if (g_test.on && g_test.gpuPriority >= 0) {
            using Set_t = LONG(APIENTRY*)(HANDLE, int);
            auto set = (Set_t)GetProcAddress(GetModuleHandleA("gdi32.dll"), "D3DKMTSetProcessSchedulingPriorityClass");
            Log("display: queue place %d: 0x%08lX", g_test.gpuPriority, set ? (unsigned long)set(GetCurrentProcess(), g_test.gpuPriority) : ~0ul);
        }
        PatchVtbl(*out, 16, (void*)&ResetHook, (void**)&g_reset);
        PatchVtbl(*out, 3, (void*)&TclHook, (void**)&g_tcl);
        PatchVtbl(*out, 17, (void*)&PresentHook, (void**)&g_present);
        if (pp) {
            g_goodW = pp->BackBufferWidth; g_goodH = pp->BackBufferHeight;
            Log("display: %s %ux%u, present interval 0x%X, %u back buffer(s)%s", ModeName(g_mode), pp->BackBufferWidth,
                pp->BackBufferHeight, pp->PresentationInterval, pp->BackBufferCount, FlipOn() ? ", flip" : "");
            TellPacing(pp);
        }
    } else if (g_mode != Mode::Fullscreen) {
        Log("display: windowed device failed (0x%08lX)", (unsigned long)hr);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                           D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    if (!pp || !pp->BackBufferWidth || !pp->BackBufferHeight) return MakeDevice(d3d, adapter, type, focus, flags, pp, out);
    g_baseW = pp->BackBufferWidth; g_baseH = pp->BackBufferHeight;
    if (D3DCAPS9 caps{}; SUCCEEDED(d3d->GetDeviceCaps(adapter, type, &caps)) && caps.MaxTextureWidth && caps.MaxTextureHeight) {
        g_mostW = std::min<UINT>(caps.MaxTextureWidth, 16384);
        g_mostH = std::min<UINT>(caps.MaxTextureHeight, 16384);
    }
    if (g_scaleWant > 1 && g_mode != Mode::Fullscreen) {
        const D3DPRESENT_PARAMETERS own = *pp;
        ScaledSize(g_scaleWant, pp->BackBufferWidth, pp->BackBufferHeight);
        const HRESULT hr = MakeDevice(d3d, adapter, type, focus, flags, pp, out);
        if (SUCCEEDED(hr)) { g_scale = g_scaleWant; return hr; }
        Log("display: %dx supersampling refused at the start (0x%08lX), off", g_scaleWant, (unsigned long)hr);
        *pp = own;
        SettingsSupersampling(g_scaleWant = 1);
    }
    return MakeDevice(d3d, adapter, type, focus, flags, pp, out);
}

IDirect3D9* WINAPI Create9Hook(UINT sdk) {
    if (!g_create9) g_create9 = *(Create9_t*)0x6162AC;   // thunk path: the IAT slot is bound by now
    // a start in a window or borderless: the way without a copy (flip.cpp).
    IDirect3D9* d3d = nullptr;
    if (g_mode != Mode::Fullscreen && g_cfg.flipPresent && !(g_test.on && g_test.noFlip)) d3d = FlipCreate9(sdk);
    if (!d3d) d3d = g_create9(sdk);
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

// Typed characters (user 2026-12-28: "keyboard presses take some effort to press for textfields (eg: cheats)"). The window procedure puts them in a list
// (0x7350A0, how many at 0x7352E8, 15 at most) that every frame empties first (0x422A4F), then the game takes its messages (GamePump), then the menus
// read the list. What came in with the pump before Present was thrown away unread: most key presses. They are kept for the next frame.
bool g_gamePumps = false;   // GamePump is in place
uint32_t g_typed[15];
uint32_t g_typedN = 0;
DWORD g_typedAt = 0;
void PumpBeforePresent() {
    auto* list = (uint32_t*)0x7350A0;
    auto* n = (volatile uint32_t*)0x7352E8;
    if (!g_gamePumps || (g_test.on && g_test.typing == 2)) { PumpMessages(); return; }
    const uint32_t was = *n;
    PumpMessages();
    for (uint32_t i = was; i < *n && i < 15 && g_typedN < 15; ++i) { g_typed[g_typedN++] = list[i]; g_typedAt = GetTickCount(); }
    if (*n > was) *n = was;
}
void __cdecl GamePump() {
    auto* list = (uint32_t*)0x7350A0;
    auto* n = (volatile uint32_t*)0x7352E8;
    if (g_gamePumps && g_typedN) {
        if (GetTickCount() - g_typedAt < 500)   // (older: typed before something loaded)
            for (uint32_t i = 0; i < g_typedN && *n < 15; ++i) { list[*n] = g_typed[i]; *n = *n + 1; }
        g_typedN = 0;
    }
    PumpMessages();
    if (g_test.on && g_test.typing && *n) { g_test.typed += (int)*n; Log("typing test: %d characters so far", g_test.typed); }
}

}  // namespace

void InstallDisplayMode() {
    const std::string& m = g_cfg.windowMode;
    g_mode = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
    if (g_test.on) g_mode = Mode::Windowed;   // background test: always a window (off-screen, test.cpp)
    g_size = g_cfg.windowSize;
    g_scaleWant = g_cfg.supersampling;
    if (g_scaleWant > 1 && g_mode == Mode::Fullscreen) {
        Log("display: %dx supersampling: borderless instead of fullscreen", g_scaleWant);
        g_mode = Mode::Borderless;
    }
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
    if (!std::memcmp((void*)0x5B8E00, "\xFF\x15\xE4\x61\x61\x00", 6)) {   // call [SetWindowPos] with the new size
        uint8_t b[6] = {0xE8, 0, 0, 0, 0, 0x90};
        int32_t rel = (int32_t)((uintptr_t)&GameSizeWindow - (0x5B8E00 + 5));
        std::memcpy(b + 1, &rel, 4);
        VirtualProtect((void*)0x5B8E00, 6, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)0x5B8E00, b, 6);
        VirtualProtect((void*)0x5B8E00, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)0x5B8E00, 6);
    } else Log("display: the size call's bytes differ, drawn at the full size");
    // Message loop 0x460FB0: mov eax,[0x79CC68]; sub esp,0x1C; push esi; mov esi,[0x6161FC] (PeekMessageA) -> jmp GamePump
    if (!std::memcmp((void*)0x460FB0, "\xA1\x68\xCC\x79\x00\x83\xEC\x1C\x56\x8B\x35\xFC\x61\x61\x00", 15)) {
        uint8_t b[5] = {0xE9, 0, 0, 0, 0};
        int32_t rel = (int32_t)((uintptr_t)&GamePump - (0x460FB0 + 5));
        std::memcpy(b + 1, &rel, 4);
        VirtualProtect((void*)0x460FB0, 5, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)0x460FB0, b, 5);
        g_gamePumps = true;
        VirtualProtect((void*)0x460FB0, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)0x460FB0, 5);
    } else {
        Log("display: message loop bytes differ, left alone");
    }
    Log("display: %s mode requested, window size %s (window min/max calls patched: %d/3)", ModeName(g_mode), g_size.c_str(), patched);
}

void DisplayPictureSize(unsigned& w, unsigned& h) { w = g_bbW; h = g_bbH; }
HWND DisplayWindow() { return g_hwnd; }
bool DisplayExclusive() { return g_mode == Mode::Fullscreen; }
bool DisplayToPicture(POINT p, float& u, float& v) {
    RECT c;
    if (!g_hwnd || !ScreenToClient(g_hwnd, &p) || !GetClientRect(g_hwnd, &c)) return false;
    if (c.right <= c.left || c.bottom <= c.top) return false;
    u = (float)(p.x - c.left) / (c.right - c.left);
    v = (float)(p.y - c.top) / (c.bottom - c.top);
    return u >= 0 && u < 1 && v >= 0 && v < 1;
}

void DisplaySetMode(const std::string& m) {
    Mode want = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
    // Drawn smaller than the screen: exclusive fullscreen would change the screen's resolution in the middle of the game, and the screen was
    // lost for good (user 2026-12-27: "fullscreen just crashed"). The whole screen without a border now, real fullscreen from the next start.
    if (want == Mode::Fullscreen) {
        D3DDISPLAYMODE dm{};
        const UINT w = g_scaleWant != g_scale ? g_baseW : g_bbW, h = g_scaleWant != g_scale ? g_baseH : g_bbH;   // (supersampling just turned off: the size it will have)
        if (g_noFullscreen || g_scaleWant > 1) {
            if (g_mode != Mode::Borderless) Log("display: %s: borderless instead of fullscreen", g_noFullscreen ? "fullscreen was refused" : "supersampling");
            want = Mode::Borderless;
        } else if ((g_test.on && !FlipOn() && !g_test.fakeFs) || (g_mode != Mode::Fullscreen && w && ScreenOf(*(IDirect3DDevice9**)0x79CC4C, dm) && (w != dm.Width || h != dm.Height))) {
            Log("display: drawn at %ux%u, another size than the screen: borderless now, fullscreen from the next start", w, h);
            want = Mode::Borderless;
        }
    } else {
        g_noFullscreen = false;
    }
    if (want == g_mode) return;
    if (!g_reset || !g_tcl || !g_hwnd) { Log("display: no device hooks, %s mode after a restart", m.c_str()); return; }
    Mode was = g_mode;
    g_mode = want;
    ShowPointer(want == Mode::Windowed);
    CheckFocusSoon();
    if (was != Mode::Fullscreen && want != Mode::Fullscreen && !g_cfg.preciseFrameLimiter) {   // window <-> borderless: no reset needed
        PlaceWindow(g_bbW, g_bbH);
        Log("display: now %s", ModeName(want));
        return;
    }
    if (!g_forceReset) g_resetFrom = was;   // (two changes before the device was reset: it is still in the first mode)
    g_secondReset = 0;   // whatever the last change still wanted
    g_afterFirst = g_entering = false;
    g_forceReset = true;
    *(volatile uint8_t*)0x765558 = 1;   // the game's device-lost flag: its main loop resets the device
    Log("display: switching %s -> %s", ModeName(was), ModeName(want));
}

void DisplaySetSupersampling(int scale) {
    scale = std::clamp(scale, 1, 4);
    if (scale == g_scaleWant) return;
    if (!g_reset || !g_tcl || !g_hwnd || !g_baseW) { Log("display: no device hooks, %dx supersampling after a restart", scale); return; }
    if (scale > 1 && g_mode == Mode::Fullscreen) DisplaySetMode("borderless");   // one reset for both
    else if (!g_forceReset) g_resetFrom = g_mode;   // (not a change of mode)
    g_scaleWant = scale;
    // Off again: back to the fullscreen it had to leave (user 2026-12-30: "we are having dips"; it stayed borderless, where Windows draws the picture once
    // more: the same menus went from 53 fps to 39 on their Radeon 610M). One reset for both here too.
    if (scale == 1 && g_mode == Mode::Borderless && g_cfg.windowMode == "fullscreen") DisplaySetMode("fullscreen");
    g_forceReset = true;
    *(volatile uint8_t*)0x765558 = 1;
    Log("display: supersampling %dx -> %dx", g_scale, scale);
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
