// Window mode override. MTX.exe always creates an exclusive-fullscreen D3D9 device (Windowed is hard-coded 0
// in the present parameters at 0x765520). We wrap Direct3DCreate9 (IAT 0x6162AC), then IDirect3D9::CreateDevice
// and IDirect3DDevice9::Reset (vtable slot 16 on both), and switch the parameters to windowed. The back buffer
// keeps the game's resolution; Present stretches it to the window's client area.
//   windowed   = normal window with a title bar, as large as fits the screen at the game's aspect ratio
//   borderless = borderless window covering the whole monitor
//   fullscreen = unchanged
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
#include <cstring>

#include "config.h"
#include "log.h"
#include "patches.h"

namespace {

enum class Mode { Fullscreen, Windowed, Borderless };
Mode g_mode = Mode::Fullscreen;

using Create9_t = IDirect3D9*(WINAPI*)(UINT);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                    IDirect3DDevice9**);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Tcl_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
Create9_t g_create9 = nullptr;
CreateDevice_t g_createDevice = nullptr;
Reset_t g_reset = nullptr;
Tcl_t g_tcl = nullptr;
HWND g_hwnd = nullptr;
UINT g_bbW = 0, g_bbH = 0;               // back buffer size (the game's resolution)
std::atomic<bool> g_forceReset{false};   // a mode change waits for the game's reset
Mode g_resetFrom = Mode::Fullscreen;     // mode before that change (back to it if the reset fails)
// The game's own fullscreen parameters (it always asks for fullscreen; we change them in place for a window).
struct { UINT refresh; D3DFORMAT format; D3DSWAPEFFECT swap; bool valid; } g_fs{};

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
    if (w) g_hwnd = w;
    g_bbW = pp->BackBufferWidth; g_bbH = pp->BackBufferHeight;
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
// clicking another program would hide the game, and coming back would stretch it over the desktop.
BOOL WINAPI GameShowWindow(HWND hwnd, int cmd) {
    if (g_mode != Mode::Fullscreen && (cmd == SW_MINIMIZE || cmd == SW_MAXIMIZE)) return TRUE;
    return ShowWindow(hwnd, cmd);
}

// The game hides the cursor (ShowCursor(FALSE) at 0x5B8E8F). In windowed mode show it over the title bar and
// frame so the window can be moved and closed, and hide it again over the picture.
WNDPROC g_gameProc = nullptr;
bool g_cursorShown = false;
LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SETCURSOR && (HWND)wp == hwnd && g_mode == Mode::Windowed) {
        bool client = LOWORD(lp) == HTCLIENT;
        if (!client && !g_cursorShown) { while (ShowCursor(TRUE) < 0) {} g_cursorShown = true; }
        if (client && g_cursorShown) { while (ShowCursor(FALSE) >= 0) {} g_cursorShown = false; }
        if (!client) return DefWindowProcA(hwnd, msg, wp, lp);   // arrow / resize cursors
    }
    return CallWindowProcA(g_gameProc, hwnd, msg, wp, lp);
}

void Subclass(HWND hwnd) {
    if (g_mode != Mode::Windowed || g_gameProc || !hwnd) return;
    g_gameProc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)&WindowProc);
    if (!g_gameProc) Log("display: could not subclass the game window (%lu)", GetLastError());
}

// Size and style the game window for the chosen mode (back buffer w x h).
void PlaceWindow(UINT w, UINT h) {
    if (g_mode == Mode::Fullscreen || !g_hwnd || !w || !h) return;
    if (IsZoomed(g_hwnd) || IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    Subclass(g_hwnd);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    LONG ex = GetWindowLongA(g_hwnd, GWL_EXSTYLE) & ~(WS_EX_TOPMOST | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE);
    if (g_mode == Mode::Borderless) {
        const RECT& m = mi.rcMonitor;
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(g_hwnd, GWL_EXSTYLE, ex);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    const RECT& wa = mi.rcWork;
    // Largest client size at the game's aspect ratio that fits the work area with the frame, never larger than 1:1.
    RECT frame{0, 0, 0, 0};
    AdjustWindowRectEx(&frame, style, FALSE, ex);
    int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
    double s = std::min({1.0, double(wa.right - wa.left - fw) / w, double(wa.bottom - wa.top - fh) / h});
    int cw = (int)(w * s), ch = (int)(h * s);
    int ww = cw + fw, wh = ch + fh;
    int x = wa.left + (wa.right - wa.left - ww) / 2, y = wa.top + (wa.bottom - wa.top - wh) / 2;
    SetWindowLongA(g_hwnd, GWL_STYLE, style);
    SetWindowLongA(g_hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(g_hwnd, HWND_NOTOPMOST, x, y, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

const char* ModeName(Mode m) { return m == Mode::Windowed ? "windowed" : m == Mode::Borderless ? "borderless" : "fullscreen"; }

HRESULT STDMETHODCALLTYPE ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    Adjust(pp, nullptr);
    if (pp && !pp->Windowed && g_hwnd) {   // exclusive fullscreen wants a plain popup window
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    }
    HRESULT hr = g_reset(dev, pp);
    if (SUCCEEDED(hr) && pp) PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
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

HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                           D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    Adjust(pp, focus);
    if (g_mode != Mode::Fullscreen && pp) PlaceWindow(pp->BackBufferWidth, pp->BackBufferHeight);
    HRESULT hr = g_createDevice(d3d, adapter, type, focus, flags, pp, out);
    if (SUCCEEDED(hr) && out && *out) {
        PatchVtbl(*out, 16, (void*)&ResetHook, (void**)&g_reset);
        PatchVtbl(*out, 3, (void*)&TclHook, (void**)&g_tcl);
        if (pp) Log("display: %s %ux%u", ModeName(g_mode), pp->BackBufferWidth, pp->BackBufferHeight);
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

}  // namespace

void InstallDisplayMode() {
    const std::string& m = g_cfg.windowMode;
    g_mode = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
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
    Log("display: %s mode requested (window min/max calls patched: %d/3)", ModeName(g_mode), patched);
}

void DisplaySetMode(const std::string& m) {
    Mode want = m == "windowed" ? Mode::Windowed : m == "borderless" ? Mode::Borderless : Mode::Fullscreen;
    if (want == g_mode) return;
    if (!g_reset || !g_tcl || !g_hwnd) { Log("display: no device hooks, %s mode after a restart", m.c_str()); return; }
    Mode was = g_mode;
    g_mode = want;
    if (g_cursorShown) { while (ShowCursor(FALSE) >= 0) {} g_cursorShown = false; }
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
