#pragma once
#include <cstdint>

// Frame pacing and frame-time statistics (perf.cpp).
void InstallFrameLimiter();                     // the game's 60 fps limiter (0x56BBC0): precise wait
void PerfPresent(int64_t begin, int64_t end);   // from the Present hook: QPC before / after the real Present
void PerfSetDisplay(bool vsync, unsigned hz, bool exclusive);   // device created / reset: vsync on?, screen refresh, exclusive fullscreen?
int64_t PerfHandOver();                         // window: the moment in this frame to give the picture to the compositor (0: now)
void PerfHandedOver(int64_t t, int64_t pump);   // ... when that was, and how long the window's messages took before
bool PerfGameSlow();                            // the processor's work alone is longer than a frame: no effect less would help
bool PerfCardFull();                            // window: handing a picture over waits for the card, which hasn't done the ones before it
float PerfCardBusy();                           // the share of the time the card worked, for any program, since the last call (Windows' own account); -1: not known
double PerfFrameMs();                           // how long a picture stays up now: 16.7, longer with [Display] FrameRate (24: 41.7 on the average), any with the FPS unlock
double PerfTargetMs();                          // how long it may take for the 60 fps guard: the same, but 16.7 with the FPS unlock (it guards 60, not 144)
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
