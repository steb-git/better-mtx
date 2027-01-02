# High-FPS timing follow-up

This is a follow-up to the integrated unlock in #5. It does not include
the PS2 rendering changes in #6, the Xbox research in #7, a standalone
companion, or game assets. The original 60 Hz simulation and the original
24/30 riding draw caps remain the default behavior.

## Confirmed engine dependencies

| Original executable VA | Fix |
| --- | --- |
| 0x4BAD7E (brake age +0xADC) | Consume age zero when the reverse-tap kick actually fires, not when a press is first observed. A press can start in a donut and reach the kick later in the same native tick. |
| 0x4BABE7 | Preserve the full native-tick donut impulse. Fractional pushes used to stall at the yaw threshold instead of moving through it. |
| 0x48B872 → 0x4AB4F0 | Run the track oscillator once per native tick, preserving height and discrete direction reversal. |
| 0x597FC0 (slots 0x6349FC, 0x634A30, 0x634A64) | Scale list movement by elapsed game time and keep the original 10000 snap-to-selection sentinel. Restore the original speed field after the call. |
| 0x4B270E | Scale the local crash-camera blend decay by elapsed time, as the remote path already does at 0x4B766B. |

## Frame-dependent BetterMTX systems

- A game-time, time-spaced motion history maintains approximately 80–120 ms
  of camera/rider samples once populated even above 1000 FPS; resets on
  discontinuities. Record the rider's position before advancing its clock.
- Camera, dirt, rain, fog and photo-mode motion no longer discard positive
  sub-millisecond deltas. Remote-rider sampling accumulates time until its
  minimum useful sampling interval instead of losing it.
- Camera warmup, first-person arm visibility, ground fog update phases,
  mouse button repetition and Photo Mode input release use native ticks.
- Rut response loses the artificial half-tick minimum above 120 FPS;
  small horizontal wheel movements accumulate until a meaningful strip,
  and shade smoothing is elapsed-time based.

## Validation

The mapped retail-executable harness now runs real control paths on both sides
with reverse taps during and after a donut. Both old standalone and integrated
implementations produced absolute kicks of 1.5, 15.0 and 34.5 at 60, 700 and
1500 FPS respectively; the corrected impulse is 1.5 at all three rates.
Other checks call the original oscillator, list and crash-camera routines;
test motion history across 24/30/60/144/700/1000/1500 and mixed rates, menu
press repeat/reset/tick wrap, and retain prior scheduler/networking coverage.

In controlled real-game Compound runs using the combined local build,
Proton/DXVK on RX 7800 XT, steady donut angular speed was -4.857,
-4.907 and -4.562 rad/s at 60, 700 and 1500 targets respectively
(approximately 1% and 6% magnitude variance relative to 60). The new
kick path no longer ran away in this scripted scenario. These are not
identical trajectories: manual reverse-tap and mixed-rate parity are open.

Additional smoke tests in the same combined build:
- 1500 target: measured 1063.7 FPS, world photo and normal exit.
- 700 target: measured 697.6 FPS during menu navigation,
  Pause → Trick Book → Pause, normal exit.
- Final native-engine pass: 577.9 FPS measured first ten-second interval
  including loading, Compound ride and world photo, normal exit.

These actual game runs used a local combination with the PS2 preset; the
rendering source stays separate in #6. It is not a claim that every scene
or every high-FPS effect has been verified. At the time of those tests, native Windows and real online multiplayer
were untested; the Windows follow-up is below. Landing animation jitter
remains open.
The native engine scans found candidate patterns, not an exhaustive
proof that every update has been corrected.

The isolated FPS-only branch was cross-built with the MSVC-compatible clang-cl
toolchain. The complete mapped harness passed both loader orders under Wine
on a rerun without parallel compilation. Earlier loaded-machine attempts
failed existing real-time pacing thresholds; no test tolerance was weakened.

## 2027-01-02: native Windows validation

Windows 11 Enterprise build 26300.10253, Ryzen 5 7500F, RX 7800 XT
(driver 32.0.32031.5009, native Direct3D9). Tested the independent FPS
runtime at `156cba0`, not the local combined PS2 build. The x86 ASI and
Setup built with VS2022/MSVC 19.44 and SDK 26100 using an ignored local
`runtimeobject` link override for the older C++/WinRT imports; the
project documents VS2026. No shipping source or linker flags changed.

The original harness was rejected by the native PE loader; the test-only
section reservation now begins at 0x3f1000 with a prefix placing the
retail image at 0x400000, followed immediately by .text at 0x7a8000.
Resolve missing imported system DLLs via `LoadLibraryExA` with
`LOAD_LIBRARY_SEARCH_SYSTEM32`. Both native loader orders passed (exit
0): 266 switchable patches, 60 FPS restoration of original bytes,
actual reverse-tap kick 1.5 at 60/700/1500, donut torque at 60/144/700/1500,
clock, crash camera, oscillator, list scroll, motion history and menu
regression tests. No assertions or tolerances changed. Native retail
Setup install/repeat/uninstall and import/configuration migration passed;
original EXE, menu archive and loader restored byte-for-byte.

Actual native Compound free rides used the same scripted steering and
reverse-tap sequence. Final steady ten-second windows:

| Effects mode | Camera cap | Measured FPS | Game / wall clock (s) |
| --- | --- | ---: | --- |
| 24 | 60 | 24.0 | 10.00 / 10.00 |
| 30 | 60 | 30.0 | 10.00 / 10.00 |
| 60 | 60 | 59.9 | 10.00 / 10.00 |
| 60 | 144 | 143.9 | 10.00 / 10.00 |
| 60 | 700 | 642.3 | 10.00 / 10.00 |
| 60 | Unlimited | 943.2 | 10.00 / 10.00 |

Stationary windows reached 681.5 and 1110.2 FPS for the last two
settings. All six captured actual gameplay and exited via their planned
test shutdown. Normal Pause > Options > Better MTX > Camera navigation
changed 60 to 75 and VSync Off to On; Done saved both values, restart
retained them and applied D3D9 present interval 1. No exception occurred
in this ordinary navigation. These are native gameplay smoke tests, not
exact native yaw/trajectory parity measurements. Subjective landing
animation jitter, real multiplayer, the legacy community archive and
further mixed-rate trajectory comparisons remain open.

The corrected developer harness was also rebuilt with MinGW on Linux
and passed both loader orders under Wine against the same original
retail fixture, with no change to thresholds.
