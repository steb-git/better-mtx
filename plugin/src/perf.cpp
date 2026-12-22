// Frame pacing and frame-time statistics.
//
// The game's frame limiter (0x56BBC0, called once per main loop pass at 0x422B0C; also tail-jumped from 0x57257A) keeps 60 frames a second with
// QueryPerformanceCounter: the frame's scheduled start is [0x735490] (64-bit ticks; only the limiter and its set-up
// 0x56BF1D use it), the frame length [0x735488] (= frequency / 60). Early: it works out the time left in whole
// milliseconds (truncated) and calls Sleep(ms) at 0x56BC75. Late by a frame or more: no wait; after 4 late frames
// in a row it steps game time by the frames missed. Then the schedule moves on by the frames stepped.
//
// The game presents with vsync. Measured 2026-12-19 on the user's PC (Ryzen 5 7520U, Radeon 610M, 60 Hz screen),
// counting refreshes on screen (below), not CPU frame times:
//  * The game's Sleep(ms) wait ends up to a millisecond early or (timer resolution, truncation) late; with vsync
//    the frame then lands a refresh late now and then. Waiting precisely to the schedule instead: a high-resolution
//    waitable timer for all but the last 0.25 ms, then a short spin (precise_wait.h).
//  * Vsync on in every mode, as present interval ONE (display.cpp). Off, the limiter alone paced evenly but a
//    borderless window tore (Windows shows a window covering the screen directly) and the game's own DEFAULT
//    looked torn in exclusive fullscreen (user). With ONE, Present holds the game to 60 fps by itself (tested with
//    no limiter wait: 60.0 fps in borderless and fullscreen).
//  * Result in the menu demo: borderless 0 stutters in 50 s, fullscreen 0-1 per 10 s. Timing the limiter by
//    Present's return (moving the schedule when Present had waited for a refresh) gave nothing more (fullscreen
//    0-2) and was dropped.
//  * Left: hitches of 50-400 ms when the game loads (menus, demo, streams): the game's own work, not the pacing.
//// Statistics every 10 s while the game is active: fps, frame times, frames over 18 / 34 ms, and where the time
// went: the game's own work, Present (GPU and waiting for the refresh), the limiter's wait, Better MTX's own
// per-frame work (by section) and sound calls waiting for the speaker mixer. A frame over 50 ms is logged on its
// own (5 per 10 s at most).
#include "perf.h"

#include <windows.h>
#include <timeapi.h>
#include <dwmapi.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "config.h"
#include "discord.h"
#include "log.h"
#include "precise_wait.h"

namespace {

int64_t g_freq = 1;
bool g_limiterOn = false;

std::atomic<DWORD> g_gameThread{0};
// per frame (game thread)
int64_t g_own[kPerfSections] = {}, g_audioFrame = 0, g_limitFrame = 0;
int64_t g_prevBegin = 0, g_prevPresent = 0, g_prevEnd = 0;
int64_t g_refresh = 0;               // one screen refresh in QPC ticks (0: unknown)

// Smoothness as seen on screen: the time between two Presents in whole refreshes. 1 = a new picture every refresh;
// 2-4 = the last picture stayed up for 1-3 extra refreshes (a visible stutter); 0 = two pictures in one refresh
// (one never shown). Longer gaps are hitches (loading), counted apart. With vsync Present returns on a refresh, so
// the rounding is exact; frames over 18 ms of CPU time alone also count jitter that never reaches the screen.
struct Window {
    int frames = 0, over18 = 0, over34 = 0;
    int stutters = 0, extraRefreshes = 0, doubled = 0, hitches = 0;
    int64_t start = 0, sum = 0, worst = 0, present = 0, limit = 0, own = 0, audio = 0, ownMax = 0, audioMax = 0;
    int64_t secMax[kPerfSections] = {};
    int64_t wGame = 0, wPresent = 0, wLimit = 0, wOwn = 0, wAudio = 0;   // the worst frame's parts
    int slowLogged = 0;
} g_w;

double Ms(int64_t t) { return t * 1000.0 / g_freq; }

ULONG TimerResolution100ns() {
    using Q_t = LONG(NTAPI*)(PULONG, PULONG, PULONG);
    static Q_t q = (Q_t)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryTimerResolution");
    ULONG mn = 0, mx = 0, cur = 0;
    if (q) q(&mn, &mx, &cur);
    return cur;
}

volatile int64_t& Scheduled() { return *(volatile int64_t*)0x735490; }
int64_t Period() { return *(volatile int64_t*)0x735488; }

// Replaces call [Sleep] at 0x56BC75; ms = the game's own (truncated) wait.
void __stdcall LimiterWait(DWORD ms) {
    const int64_t t0 = PerfNow();
    const int64_t period = Period(), target = Scheduled() + period, rem = target - t0;
    if (period <= 0 || rem > 2 * period) {
        Sleep(ms);
    } else if (rem > 0) {
        PreciseWaitUntil(target);
    }
    g_limitFrame += PerfNow() - t0;
}

void Report(int64_t now) {
    const Window& w = g_w;
    if (w.frames > 0) {
        const double secs = Ms(now - w.start) / 1000.0;
        const double n = w.frames;
        Log("frames (%.0f s): %.1f fps | on screen: %d stutters (%d extra refreshes), %d pictures never shown, %d hitches | "
            "frame time avg %.2f ms, worst %.1f ms, %d over 18 ms, %d over 34 ms | avg: "
            "present %.2f, limiter wait %.2f, Better MTX %.3f (max %.2f: ui %.2f, side fill %.2f, frame end %.2f [watchdog %.2f, F9 %.2f, world %.2f], speed blur %.2f, pad %.2f), "
            "sound lock wait %.3f (max %.2f) | worst: game %.1f, present %.1f, wait %.1f, Better MTX %.2f, sound %.2f | "
            "timer %.1f ms",
            secs, n / secs, w.stutters, w.extraRefreshes, w.doubled, w.hitches,
            Ms(w.sum) / n, Ms(w.worst), w.over18, w.over34, Ms(w.present) / n, Ms(w.limit) / n,
            Ms(w.own) / n, Ms(w.ownMax), Ms(w.secMax[kPerfUi]), Ms(w.secMax[kPerfSideFill]), Ms(w.secMax[kPerfFrameEnd]),
            Ms(w.secMax[kPerfWatchdog]), Ms(w.secMax[kPerfF9]), Ms(w.secMax[kPerfWorld]), Ms(w.secMax[kPerfBlur]), Ms(w.secMax[kPerfPad]), Ms(w.audio) / n, Ms(w.audioMax), Ms(w.wGame), Ms(w.wPresent), Ms(w.wLimit),
            Ms(w.wOwn), Ms(w.wAudio), TimerResolution100ns() / 10000.0);
    }
    g_w = Window{};
    g_w.start = now;
}

void Patch(uintptr_t site, uint8_t op, void* fn, size_t len) {
    uint8_t b[6] = {op, 0, 0, 0, 0, 0x90};
    int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    DWORD old;
    VirtualProtect((void*)site, len, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)site, b, len);
    VirtualProtect((void*)site, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, len);
}

}  // namespace

int64_t PerfNow() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Only the game thread (the one that presents) counts: sound calls also come from the Bink and mixer threads.
void PerfAddOwn(int section, int64_t ticks) {
    if (GetCurrentThreadId() == g_gameThread.load(std::memory_order_relaxed)) g_own[section] += ticks;
}
void PerfAddAudioWait(int64_t ticks) {
    if (GetCurrentThreadId() == g_gameThread.load(std::memory_order_relaxed)) g_audioFrame += ticks;
}

void PerfSetDisplay(bool vsync, unsigned hz, bool exclusive) {
    // The exact refresh from the compositor (a "60 Hz" screen may run at 59.95 or 60.02), else the nominal rate.
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof ti;
    using Dwm_t = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
    static Dwm_t dwm = (Dwm_t)GetProcAddress(LoadLibraryA("dwmapi.dll"), "DwmGetCompositionTimingInfo");
    if (dwm && SUCCEEDED(dwm(nullptr, &ti)) && ti.qpcRefreshPeriod > 0 && ti.qpcRefreshPeriod < (UINT64)g_freq / 20)
        g_refresh = (int64_t)ti.qpcRefreshPeriod;
    else g_refresh = hz ? g_freq / hz : 0;
    Log("frame pacing: %s, vsync %s (%s, screen %u Hz, refresh %.3f ms)", g_limiterOn ? "precise 60 fps wait" : "the game's own",
        vsync ? "on" : "off", exclusive ? "exclusive fullscreen" : "window", hz, Ms(g_refresh));
}

void PerfPresent(int64_t begin, int64_t end) {
    g_gameThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    const bool active = *(volatile uint8_t*)0x6D2A92 != 0;   // the game runs (not paused in the background)
    if (!g_w.start) g_w.start = begin;
    int64_t own = 0;
    for (int64_t t : g_own) own += t;
    if (g_prevBegin && active) {
        Window& w = g_w;
        const int64_t frame = begin - g_prevBegin;
        const int64_t game = std::max<int64_t>(0, frame - g_prevPresent - g_limitFrame - own - g_audioFrame);
        ++w.frames;
        w.sum += frame;
        w.present += g_prevPresent;
        w.limit += g_limitFrame;
        w.own += own;
        w.audio += g_audioFrame;
        w.ownMax = std::max(w.ownMax, own);
        for (int s = 0; s < kPerfSections; ++s) w.secMax[s] = std::max(w.secMax[s], g_own[s]);
        w.audioMax = std::max(w.audioMax, g_audioFrame);
        if (Ms(frame) > 18.0) ++w.over18;
        if (Ms(frame) > 34.0) ++w.over34;
        if (frame > w.worst) {
            w.worst = frame;
            w.wGame = game; w.wPresent = g_prevPresent; w.wLimit = g_limitFrame; w.wOwn = own; w.wAudio = g_audioFrame;
        }
        if (g_refresh && g_prevEnd) {
            const int64_t r = (end - g_prevEnd + g_refresh / 2) / g_refresh;   // refreshes since the last Present
            if (r == 0) ++w.doubled;
            else if (r >= 2 && r <= 4) { ++w.stutters; w.extraRefreshes += (int)r - 1; }
            else if (r > 4) ++w.hitches;
        }
        if (Ms(frame) > 50.0 && w.slowLogged < 5) {
            ++w.slowLogged;
            Log("slow frame: %.1f ms (game %.1f, present %.1f, limiter wait %.1f, Better MTX %.2f, sound lock wait %.2f)%s",
                Ms(frame), Ms(game), Ms(g_prevPresent), Ms(g_limitFrame), Ms(own), Ms(g_audioFrame),
                GameMenuOpen() ? " in a menu" : "");
        }
    }
    g_prevBegin = active ? begin : 0;
    g_prevEnd = active ? end : 0;
    g_prevPresent = end - begin;
    std::fill(std::begin(g_own), std::end(g_own), 0);
    g_audioFrame = g_limitFrame = 0;
    if (Ms(end - g_w.start) >= 10000.0) Report(end);
}

void InstallFrameLimiter() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_freq = f.QuadPart > 0 ? f.QuadPart : 1;
    if (!g_cfg.preciseFrameLimiter) { Log("frame limiter: the game's own (Sleep), [Display] PreciseFrameLimiter=0"); return; }
    // 0x56BC74: push eax; call dword ptr [0x6160B4] (Sleep)
    const uint8_t sleepCall[] = {0x50, 0xFF, 0x15, 0xB4, 0x60, 0x61, 0x00};
    if (std::memcmp((void*)0x56BC74, sleepCall, sizeof sleepCall)) {
        Log("frame limiter: unexpected bytes, left as it is");
        return;
    }
    HANDLE probe = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (probe) CloseHandle(probe);
    else timeBeginPeriod(1);   // older Windows: 1 ms Sleep, then the spin
    Patch(0x56BC75, 0xE8, (void*)&LimiterWait, 6);
    g_limiterOn = true;
    Log("frame limiter: precise wait (%s)", probe ? "high-resolution timer" : "1 ms Sleep");
}
