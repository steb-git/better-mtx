// Key / mouse button state for the game thread without asking the kernel every frame.
//
// GetKeyboardState and GetAsyncKeyState usually take ~15 us, but a few calls in ten thousand wait 2-10 ms on the
// window manager (2026-12-19 measurement on the user's PC); called every frame from the game thread (F9 dump, button
// prompt source, controller popup) they showed up as late frames. A WH_GETMESSAGE hook on the game window's thread
// sees every key and mouse button message the game takes off its queue (the same messages GetKeyboardState is built
// from) and keeps a table. Works in every display mode (the window procedure is only subclassed in a window).
// Key-ups that never arrive (released while another program was in front) are cleared when the game loses the front.
#include "keys.h"

#include <atomic>

#include "log.h"

namespace {

std::atomic<uint8_t> g_down[256];
HHOOK g_hook = nullptr;
std::atomic<bool> g_front{false};

void Set(int vk, bool down) {
    if (vk > 0 && vk < 256) g_down[vk].store(down ? 1 : 0, std::memory_order_relaxed);
}

void ClearAll() {
    for (auto& d : g_down) d.store(0, std::memory_order_relaxed);
}

// Mouse movement (photo mode): screen positions of the game's mouse messages, summed into deltas until taken.
// Game thread only (the hook runs on the thread that takes the messages off its queue).
POINT g_last{};
bool g_lastValid = false;
int g_dx = 0, g_dy = 0, g_wheel = 0;

LRESULT CALLBACK GetMsgHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == PM_REMOVE) {
        const MSG* m = (const MSG*)lp;
        if (m->message == WM_MOUSEMOVE) {
            if (g_lastValid) { g_dx += m->pt.x - g_last.x; g_dy += m->pt.y - g_last.y; }
            g_last = m->pt;
            g_lastValid = true;
        } else if (m->message == WM_MOUSEWHEEL) {
            g_wheel += GET_WHEEL_DELTA_WPARAM(m->wParam);
        }
        switch (m->message) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: Set((int)m->wParam, true); break;
        case WM_KEYUP: case WM_SYSKEYUP: Set((int)m->wParam, false); break;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: Set(VK_LBUTTON, true); break;
        case WM_LBUTTONUP: Set(VK_LBUTTON, false); break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: Set(VK_RBUTTON, true); break;
        case WM_RBUTTONUP: Set(VK_RBUTTON, false); break;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: Set(VK_MBUTTON, true); break;
        case WM_MBUTTONUP: Set(VK_MBUTTON, false); break;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: Set(HIWORD(m->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, true); break;
        case WM_XBUTTONUP: Set(HIWORD(m->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, false); break;
        }
        // Shift / Ctrl / Alt arrive as the generic key; the left / right ones follow it.
        if (m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST) {
            const bool down = m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN;
            const bool ext = (m->lParam >> 24) & 1;
            switch (m->wParam) {
            case VK_SHIFT: Set(((m->lParam >> 16) & 0xFF) == 0x36 ? VK_RSHIFT : VK_LSHIFT, down); break;
            case VK_CONTROL: Set(ext ? VK_RCONTROL : VK_LCONTROL, down); break;
            case VK_MENU: Set(ext ? VK_RMENU : VK_LMENU, down); break;
            }
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

}  // namespace

void KeysInstall(HWND w) {
    if (g_hook || !w) return;
    const DWORD tid = GetWindowThreadProcessId(w, nullptr);
    g_hook = SetWindowsHookExA(WH_GETMESSAGE, &GetMsgHook, nullptr, tid);
    Log(g_hook ? "keys: message hook on the game thread" : "keys: message hook failed (%lu)", GetLastError());
}

bool KeysFront() {
    // GetForegroundWindow is a cheap read (~0.2 us; max 0.6 ms in 40000 calls, against 2-10 ms for the key calls).
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    const bool front = fg && (GetWindowThreadProcessId(fg, &pid), pid == GetCurrentProcessId());
    if (!front) {
        if (g_front.exchange(false, std::memory_order_relaxed)) ClearAll();
        return false;
    }
    g_front.store(true, std::memory_order_relaxed);
    return true;
}

bool KeyDown(int vk) { return vk > 0 && vk < 256 && g_down[vk].load(std::memory_order_relaxed); }

bool KeyHeld(int vk) { return KeysFront() && KeyDown(vk); }

void KeysTakeMouse(int& dx, int& dy, int& wheel) {
    dx = g_dx; dy = g_dy; wheel = g_wheel;
    g_dx = g_dy = g_wheel = 0;
}

void KeysMouseRecenter(int x, int y) {
    g_last = {x, y};
    g_lastValid = true;
    SetCursorPos(x, y);
}
