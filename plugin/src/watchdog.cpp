// Hang watchdog: the game draws a frame many times a second (WatchdogBeat from the 2D draw hook). If frames stop
// for kStallMs and the game isn't just idling in the background (see MayIdle), write one minidump with every
// thread's stack
// (BetterMTX-hang.dmp next to the log) so a freeze can be traced to the thread and call it is stuck in.
// 2026-12-19: the game froze after replugging a DualShock 4 and Windows kept no dump of the hang.
#include "watchdog.h"
#include <windows.h>
#include <dbghelp.h>
#include <atomic>
#include <string>
#include "config.h"
#include "log.h"
#include "names.h"

namespace {

constexpr DWORD kStallMs = 10000;
std::atomic<DWORD> g_lastBeat{0};
std::atomic<DWORD> g_gameThread{0};
std::atomic<HWND> g_gameWnd{nullptr};

// Whether no frames is fine: the game is minimised, or another program is in front and the game still answers
// its window messages. Not fine: the window is gone (quitting) or Windows marks it hung (no messages handled
// for 5 s), wherever it is. 2026-12-19: the game froze after Quit while the player had alt-tabbed away, so the
// old foreground-only rule wrote no dump.
bool MayIdle(const char** why) {
    HWND w = g_gameWnd;
    if (!w || !IsWindow(w)) { *why = "the game window is gone"; return false; }
    if (IsHungAppWindow(w)) { *why = "the game window is not responding"; return false; }
    if (IsIconic(w)) return true;
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &pid);
    *why = "the game is in front";
    return pid != GetCurrentProcessId();
}

void WriteDump() {
    using Dump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                 PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    auto dump = dbg ? (Dump_t)GetProcAddress(dbg, "MiniDumpWriteDump") : nullptr;
    if (!dump) { Log("watchdog: dbghelp not available, no dump"); return; }
    std::string path = SettingsDir(g_cfg.gameDir) + "\\" BMTX_FILE "-hang.dmp";
    HANDLE f = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) { Log("watchdog: cannot write %s", path.c_str()); return; }
    BOOL ok = dump(GetCurrentProcess(), GetCurrentProcessId(), f,
                   (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules), nullptr, nullptr, nullptr);
    CloseHandle(f);
    Log("watchdog: %s %s", ok ? "wrote" : "could not write", path.c_str());
    LogFlush();
}

DWORD WINAPI Thread(LPVOID) {
    bool dumped = false;
    for (;;) {
        Sleep(1000);
        DWORD beat = g_lastBeat;
        if (!beat || dumped) continue;
        DWORD stalled = GetTickCount() - beat;
        const char* why = "";
        if (stalled < kStallMs || MayIdle(&why)) continue;
        Log("watchdog: no frame drawn for %lu s (game thread %lu, %s), writing a dump", stalled / 1000,
            (unsigned long)g_gameThread, why);
        WriteDump();
        dumped = true;   // once per session
    }
}

}  // namespace

void WatchdogBeat() {
    g_lastBeat = GetTickCount();
    if (!g_gameThread) g_gameThread = GetCurrentThreadId();
    if (!g_gameWnd) {   // the game thread's own window (it draws, so it has one)
        GUITHREADINFO gi{sizeof gi};
        if (GetGUIThreadInfo(GetCurrentThreadId(), &gi) && gi.hwndActive) g_gameWnd = gi.hwndActive;
        else if (HWND a = GetActiveWindow()) g_gameWnd = a;
    }
}

void WatchdogStart() {
    static bool started = false;
    if (started) return;
    started = true;
    if (HANDLE h = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(h);
}
