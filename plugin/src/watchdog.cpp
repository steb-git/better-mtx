// Hang watchdog: the game draws a frame many times a second (WatchdogBeat from the 2D draw hook). If frames stop
// for kStallMs while the game window is not minimised, write one minidump with every thread's stack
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

bool WindowMinimised() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    // a minimised game, or another program in front: the game may legitimately stop drawing
    if (!w) return true;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return true;
    return IsIconic(w) != FALSE;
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
}

DWORD WINAPI Thread(LPVOID) {
    bool dumped = false;
    for (;;) {
        Sleep(1000);
        DWORD beat = g_lastBeat;
        if (!beat || dumped) continue;
        DWORD stalled = GetTickCount() - beat;
        if (stalled < kStallMs || WindowMinimised()) continue;
        Log("watchdog: no frame drawn for %lu s (game thread %lu), writing a dump", stalled / 1000, (unsigned long)g_gameThread);
        WriteDump();
        dumped = true;   // once per session
    }
}

}  // namespace

void WatchdogBeat() {
    g_lastBeat = GetTickCount();
    if (!g_gameThread) g_gameThread = GetCurrentThreadId();
}

void WatchdogStart() {
    static bool started = false;
    if (started) return;
    started = true;
    if (HANDLE h = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(h);
}
