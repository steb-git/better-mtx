#pragma once
// Waits until QueryPerformanceCounter reaches `target`, without spinning a core for long: a high-resolution
// waitable timer (Windows 10 1803+) for all but the last 0.25 ms, then a short spin. The controller speaker
// threads run at time-critical priority; their old wait (Sleep to 1 ms before, then Sleep(0) until due) kept a core
// busy for 1-2 ms every report, and Sleep(0) never lets a normal-priority thread (the game's) run on that core.
#include <windows.h>
#include <intrin.h>
#include <cstdint>

inline void PreciseWaitUntil(int64_t target) {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const int64_t spin = freq.QuadPart / 4000;   // 0.25 ms
    int64_t rem = target - now.QuadPart;
    if (rem > spin) {
        const int64_t sleepTicks = rem - spin;
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(sleepTicks * 10000000 / freq.QuadPart);   // relative, 100 ns units
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
        } else if (sleepTicks * 1000 / freq.QuadPart >= 1) {
            Sleep((DWORD)(sleepTicks * 1000 / freq.QuadPart));   // timeBeginPeriod(1) is set by these threads
        }
    }
    do {
        _mm_pause();
        QueryPerformanceCounter(&now);
    } while (now.QuadPart < target);
}
