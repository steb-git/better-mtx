#pragma once
#include <cstdint>

// Frame pacing and frame-time statistics (perf.cpp).
void InstallFrameLimiter();                     // the game's 60 fps limiter (0x56BBC0): precise wait
void PerfPresent(int64_t begin, int64_t end);   // from the Present hook: QPC before / after the real Present
void PerfSetDisplay(bool vsync, unsigned hz, bool exclusive);   // device created / reset: vsync on?, screen refresh, exclusive fullscreen?
int64_t PerfNow();                              // QueryPerformanceCounter

// Better MTX's own per-frame work on the game thread, by section (frame statistics show the largest of each).
enum PerfSection { kPerfUi, kPerfSideFill, kPerfFrameEnd, kPerfPad, kPerfWatchdog, kPerfF9, kPerfWorld, kPerfBlur, kPerfSections };
void PerfAddOwn(int section, int64_t ticks);
void PerfAddAudioWait(int64_t ticks);           // game thread: time a sound call waited for the speaker mixer

// Times the enclosing block as Better MTX's own work (game thread).
struct PerfScope {
    int section;
    int64_t t0;
    explicit PerfScope(int s) : section(s), t0(PerfNow()) {}
    ~PerfScope() { PerfAddOwn(section, PerfNow() - t0); }
};
