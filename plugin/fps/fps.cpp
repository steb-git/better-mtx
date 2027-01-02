// Every frame is simulated with the time that really passed. The bike's forces keep the 1/60 s they were tuned with
// and only their integration takes the real step. Whatever the game counts in frames advances 60 times a second.
// At 60 (and for Better MTX's 24 and 30) the game's own code and limiter are put back: no difference to a player without this.
#include "engine.h"
#include "fps.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {
#include "fps_menu.h"

constexpr int displayRate = 1, originalRate = 60;
constexpr int longestFrame = 4; // in 1/60 s; the game slows down below 15 fps, as it always did

volatile bool& SkipDrawing() { return At<volatile bool>(0x735448); }
int64_t& StepStart() { return At<int64_t>(0x735490); }
float& StepScale() { return At<float>(0x7353f0); } // game time of this frame, in 1/60 s

int64_t frequency, deadline, frameTime;
extern "C" {
float frame = 1;     // length of this frame in 1/60 s
void ScaleSteering();
float pitchShare;
void BlendRiderPitch();
void RemoteSpeed();
void LocalFade();
void RemoteFade();
int clockAdvance = 16; // whole milliseconds the game clock moved this frame
uint32_t OriginalTime();
uintptr_t clockBody = 0x56bed7;
void RewindRemote();
bool controlTick;
void AgeThrottle();
void AgeBrake();
float bikeStep = 1 / 60.f;
void BrakeKick();
void AgeLean();
void AgeTurn();
}
#ifdef _MSC_VER
// Match the original x87/register/stack contracts exactly. Only the compiler syntax differs.
__declspec(naked) void ScaleSteering() {
    __asm {
        fld dword ptr [esp+28]
        fmul dword ptr [frame]
        fstp dword ptr [esp+28]
        fld dword ptr [esi+318h]
        ret
    }
}
__declspec(naked) void BlendRiderPitch() {
    __asm {
        cmp dword ptr [esi+0a1ch], 0
        jg absolutePose
        fmul dword ptr [pitchShare]
        ret
        absolutePose:
        fmul dword ptr ds:[616f54h]
        ret
    }
}
__declspec(naked) void RemoteSpeed() {
    __asm {
        fdiv dword ptr [frame]
        fild dword ptr ds:[65e750h]
        ret
    }
}
__declspec(naked) void LocalFade() {
    __asm {
        fld dword ptr [esi+554h]
        fmul dword ptr [frame]
        fsubp st(1), st(0)
        ret
    }
}
__declspec(naked) void RemoteFade() {
    __asm {
        fld dword ptr [esi+25ch]
        fmul dword ptr [frame]
        fsubp st(1), st(0)
        ret
    }
}
__declspec(naked) void RewindRemote() {
    __asm {
        mov eax, dword ptr [clockAdvance]
        neg eax
        ret
    }
}
__declspec(naked) uint32_t OriginalTime() {
    __asm {
        push ecx
        fld dword ptr ds:[616f58h]
        jmp dword ptr [clockBody]
    }
}
__declspec(naked) void AgeThrottle() {
    __asm {
        cmp byte ptr [controlTick], 0
        je done
        inc dword ptr [esi+2772]
        done:
        ret
    }
}
__declspec(naked) void AgeBrake() {
    __asm {
        cmp byte ptr [controlTick], 0
        je done
        inc dword ptr [esi+2780]
        done:
        ret
    }
}
// Consume age zero only when the kick fires. A press can start in the
// donut branch and reach the kick later in the same tick. Release resets age.
__declspec(naked) void BrakeKick() {
    __asm {
        fdiv dword ptr [bikeStep]
        inc dword ptr [esi+2780]
        ret
    }
}
__declspec(naked) void AgeLean() {
    __asm {
        cmp byte ptr [controlTick], 0
        je done
        inc dword ptr [esi+2648]
        done:
        ret
    }
}
__declspec(naked) void AgeTurn() {
    __asm {
        cmp byte ptr [controlTick], 0
        je done
        inc dword ptr [esi+2656]
        done:
        ret
    }
}
#else
// At 4BC920 both the normal and capped steering increments are on the stack.
// Scale before the native add/subtract and target clamp, then replay the displaced load.
asm(".text\n_ScaleSteering:\n flds 28(%esp)\n fmuls _frame\n fstps 28(%esp)\n flds 0x318(%esi)\n ret\n");
// 4BC4F0 clears pitch every update in this mode: the following multiply
// sets an absolute pose rather than blending from the previous one.
asm(".text\n_BlendRiderPitch:\n cmpl $0,0xa1c(%esi)\n jg 1f\n fmuls _pitchShare\n ret\n1: fmuls 0x616f54\n ret\n");
// Convert distance since the last packet interpolation to distance per native tick.
asm(".text\n_RemoteSpeed:\n fdivs _frame\n fildl 0x65e750\n ret\n"
    "_LocalFade:\n flds 0x554(%esi)\n fmuls _frame\n fsubrp %st,%st(1)\n ret\n"
    "_RemoteFade:\n flds 0x25c(%esi)\n fmuls _frame\n fsubrp %st,%st(1)\n ret\n");
// Replaces -1000 / 60: a remote rider out of packets waits by giving back the time that passed.
asm(".text\n_RewindRemote:\n movl _clockAdvance,%eax\n negl %eax\n ret\n");
// The instructions the jump at 0x56bed0 replaces.
asm(".text\n_OriginalTime:\n push %ecx\n flds 0x616f58\n jmp *_clockBody\n");
// Both control paths read these ages before returning. Replace only INC [esi+field],
// not the resets on a button edge or a change of steering state.
asm(".text\n"
    "_AgeThrottle:\n cmpb $0,_controlTick\n je 1f\n incl 2772(%esi)\n1: ret\n"
    "_AgeBrake:\n cmpb $0,_controlTick\n je 1f\n incl 2780(%esi)\n1: ret\n"
    "_BrakeKick:\n fdivs _bikeStep\n incl 2780(%esi)\n ret\n"
    "_AgeLean:\n cmpb $0,_controlTick\n je 1f\n incl 2648(%esi)\n1: ret\n"
    "_AgeTurn:\n cmpb $0,_controlTick\n je 1f\n incl 2656(%esi)\n1: ret\n");
#endif
int countSteps = 1;
float previousFrame = 1;
double sinceTick;    // part of a 1/60 s tick that has passed
constexpr double tickTolerance = 0.0001;
bool ticked = true;  // this frame completes one
int64_t ticksSeen;   // the game's tick counter as this frame left it
float drawnFrame = 1; // time since the last drawn frame in 1/60 s
float stepSeconds = 1 / 60.f;
float garageCameraStep = 0.08f;
int undrawn;         // steps left of a frame longer than 1/60 s
float bikeRate = 60;
float leanReleaseStep = 1 / 60.f; // how long the turn is braked for after a lean
float pathSpeedStep; // how fast riders on their racing line change speed
float wholeMilliseconds = 0.016f;

int64_t Now() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

void WaitUntil(int64_t target) {
    constexpr DWORD highResolution = 2;
    static const HANDLE precise = CreateWaitableTimerExW(nullptr, nullptr, highResolution, TIMER_ALL_ACCESS);
    static const HANDLE timer = precise ? precise : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    const int64_t rest = target - Now() - frequency / (precise ? 4000 : 500);
    LARGE_INTEGER due;
    due.QuadPart = -(rest * 10000000 / frequency);
    if (due.QuadPart < 0 && timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
    while (Now() < target) YieldProcessor();
}

FpsHost host{};
char status[96] = "installed";

void Tell(const char* text) {
    if (host.log) host.log(text);
}

bool installed;
bool menuReady;         // Setup wrote both native Camera rows and lists
bool menuRegistered;    // the game's ordinary MTXE_GetOption/SetOption commands have been registered

// 60 stands for the original limiter, which Better MTX's also makes 24 and 30 of.
int FrameRate() {
    if (!FpsMenuAvailable() || !host.cap || host.cap() < originalRate) return originalRate;
    const int limit = host.fpsLimit();
    if (limit != displayRate) return limit == 0 || (limit >= originalRate && limit <= 1000) ? limit : originalRate;
    static int rate;
    static DWORD checked;
    if (rate && GetTickCount() - checked < 1000) return rate;
    checked = GetTickCount();
    MONITORINFOEXA monitor{};
    monitor.cbSize = sizeof(monitor);
    DEVMODEA mode{};
    mode.dmSize = sizeof(mode);
    GetMonitorInfoA(MonitorFromWindow(GetActiveWindow(), MONITOR_DEFAULTTOPRIMARY), &monitor);
    EnumDisplaySettingsA(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode);
    // A 59.94 Hz screen reports 59 or 60: leave those to the original limiter.
    rate = std::max(originalRate, int(mode.dmDisplayFrequency));
    if (rate == originalRate + 1) rate = originalRate;
    return rate;
}

int64_t& Ticks() { return At<int64_t>(0x735450); }

// Loading screens run the game's own limiter, where every frame is a tick.
bool Ticked() { return ticked || Ticks() != ticksSeen; }

// What an amount meant for 1/60 s comes to in this frame.
enum Kind { Step, Decay, Blend, DrawnStep, TickStep, PerTick, TickImpulse };

float Scale(float amount, Kind kind) {
    switch (kind) {
    case Decay: return std::pow(amount, frame);
    case Blend: return amount <= 0 || amount >= 1 ? amount : 1 - std::pow(1 - amount, frame);
    case DrawnStep: return amount * drawnFrame;
    case TickStep: return Ticked() ? amount : 0;
    case PerTick: return amount / frame;
    case TickImpulse: return Ticked() ? amount / frame : 0;
    default: return amount * frame;
    }
}

// Instructions reading an amount per frame. Each gets its own copy, scaled anew every frame.
struct Amount {
    uintptr_t address;
    BYTE opcode, mode;
    uintptr_t source;
    Kind kind;
};
constexpr Amount amounts[] = {
    // Primary and partial clips store speed per tick. Scale playback, not explicit seeks.
    {0x56c292, 0xd9, 0x05, 0x616350, Step}, {0x56c29a, 0xd9, 0x05, 0x61dddc, Step}, // forward
    {0x56c31d, 0xd9, 0x05, 0x616350, Step}, {0x56c325, 0xd9, 0x05, 0x61dddc, Step}, // reverse
    {0x4bb777, 0xd8, 0x0d, 0x617818, Blend}, {0x4bb8c9, 0xd8, 0x0d, 0x617818, Blend}, // wheelie poses
    // Tail-whip poses seek directly into the left/right clips, bypassing normal playback.
    {0x4c01b1, 0xd8, 0x0d, 0x6d3d34, Blend}, {0x4c01f2, 0xd8, 0x0d, 0x6d3d34, Blend},
    // Rider roll, pitch and reach must be scaled before the pose is sent to the skeleton.
    {0x4bc437, 0xd8, 0x25, 0x6d3d14, Blend}, {0x4bc445, 0xd8, 0x0d, 0x6d3d14, Blend},
    {0x4bf867, 0xd8, 0x05, 0x617598, TickStep}, // grow an invalid landing search by 0.2 per tick
    // Donuts check yaw before adding a full tick of torque. Fractional pushes
    // stall at the threshold instead of carrying the bike through it.
    {0x4babe7, 0xd9, 0x05, 0x6d3dc4, TickImpulse},
    {0x4c1d0c, 0xd8, 0x0d, 0x61de38, Decay}, {0x4c1d5a, 0xd8, 0x0d, 0x61de38, Decay},
    {0x4b9796, 0xd8, 0x25, 0x6d3da4, Step}, {0x4b979e, 0xd9, 0x05, 0x6d3da0, Step}, // whoops
    {0x4bfe5e, 0xd9, 0x05, 0x6d3d84, Step}, {0x4bfe6e, 0xd9, 0x05, 0x6d3d80, Step}, // wheelie balance
    {0x4ee38f, 0xd9, 0x05, 0x6d3c18, Step}, {0x4ee3c9, 0xd9, 0x05, 0x6d3c14, Step}, // AI line recovery
    {0x4a9bc0, 0xd8, 0x0d, 0x6d3d78, Step}, {0x4a9c02, 0xd9, 0x05, 0x616f54, Step}, // AI steering, capped too
    {0x4aa180, 0xd8, 0x0d, 0x6d3c5c, Step}, {0x4aa1b6, 0xd8, 0x0d, 0x6d3c58, Step}, // AI whoops correction
    {0x4aa67b, 0xd8, 0x25, 0x6d3c68, Step}, {0x4aa6ad, 0xd9, 0x05, 0x6d3c68, Step}, // avoid other riders
    {0x4aa857, 0xd8, 0x25, 0x616350, TickStep}, // AI brake duration must reach exactly zero
    // Slip torque changes wheel speed by torque / (wheel inertia * 5000) per tick.
    {0x4f07da, 0xd8, 0x0d, 0x61635c, PerTick},
    // Remote movement: sample speed in tick units, apply the averaged correction in frame units.
    {0x4b6c56, 0xd8, 0x0d, 0x616f58, PerTick}, {0x5386cf, 0xd8, 0x0d, 0x617224, PerTick},
    {0x4b6d64, 0xd8, 0x3d, 0x616350, Step}, {0x4b730b, 0xd8, 0x3d, 0x616350, Step},
    {0x538830, 0xd8, 0x3d, 0x616350, Step}, {0x4b70b8, 0xd8, 0x3d, 0x616f58, TickStep}, // startup delay
    // Things knocked over and crashed riders: slowing down
    {0x4ace32, 0xd8, 0x0d, 0x6163e0, Decay}, {0x4ace3f, 0xd8, 0x0d, 0x6163e0, Decay},
    {0x4ace4b, 0xd8, 0x0d, 0x6163e0, Decay}, {0x4ace65, 0xd8, 0x0d, 0x6163e0, Decay},
    {0x4ace8a, 0xd8, 0x0d, 0x6163e0, Decay}, {0x4ace96, 0xd8, 0x0d, 0x6163e0, Decay},
    {0x4acea2, 0xd8, 0x0d, 0x6163e0, Decay}, {0x4acebc, 0xd8, 0x0d, 0x6163e0, Decay},
    {0x4d6d19, 0xd8, 0x0d, 0x61cc98, Decay}, {0x4d6d25, 0xd8, 0x0d, 0x61cc98, Decay},
    {0x4d6d31, 0xd8, 0x0d, 0x61cc98, Decay}, {0x4d6d4b, 0xd8, 0x0d, 0x61cc98, Decay},
    {0x4d6d73, 0xd8, 0x0d, 0x61cc98, Decay}, {0x4d6d7f, 0xd8, 0x0d, 0x61cc98, Decay},
    {0x4d6d8b, 0xd8, 0x0d, 0x61cc98, Decay}, {0x4d6da5, 0xd8, 0x0d, 0x61cc98, Decay},
    {0x4d67c5, 0xd8, 0x1d, 0x65a93c, Step},  // shortest part of a step worth a collision
    {0x4abec1, 0xd8, 0x05, 0x616f54, Step},  // a rider off the bike turning to the ground
    // Riders and scenery adapting to the light around them, one model at a time and all together
    {0x576eb5, 0xd8, 0x05, 0x61de40, Step}, {0x576ed9, 0xd8, 0x25, 0x61de40, Step},
    {0x577310, 0xd8, 0x05, 0x61de40, Step}, {0x577344, 0xd8, 0x25, 0x61de40, Step},
    // Race camera
    {0x4b7b16, 0xd8, 0x0d, 0x61cc98, Blend}, {0x4b7b35, 0xd8, 0x0d, 0x61cc98, Decay}, // shake
    {0x4c5d2c, 0xd8, 0x0d, 0x617040, Step}, {0x4c5d36, 0xd8, 0x0d, 0x617040, Step},   // stick
    {0x4c5d40, 0xd8, 0x0d, 0x617040, Step}, {0x4c5d4a, 0xd8, 0x0d, 0x617040, Step},
    {0x4c6337, 0xd8, 0x0d, 0x6d3eec, Blend}, {0x4c634b, 0xd8, 0x25, 0x6d3eec, Blend}, // pitch
    {0x4c6387, 0xd8, 0x0d, 0x617048, Blend},
    {0x44d56a, 0xd8, 0x0d, 0x618400, Decay}, {0x44d5c7, 0xd8, 0x0d, 0x618400, Decay}, // closing in on the rider
    // Camera following the track from above
    {0x43e674, 0xd8, 0x05, 0x65a048, Step}, {0x43e808, 0xd8, 0x0d, 0x617b2c, Blend},
    {0x43e9d8, 0xd8, 0x05, 0x617fb4, Step}, {0x43ea66, 0xd8, 0x05, 0x617fb0, Step},
    {0x43eb84, 0xd8, 0x25, 0x617fb0, Step},
    {0x51b5a6, 0xd8, 0x05, 0x62ae98, Step}, {0x51b5de, 0xd8, 0x25, 0x62ae98, Step}, // held editor altitude
    // Park cursor: move X/Z and consume the same fraction of the grid move, then turn toward the selected angle.
    {0x519df9, 0xd8, 0x0d, 0x62aea0, Step}, {0x519e0e, 0xd8, 0x0d, 0x62aea0, Step},
    {0x519e23, 0xd8, 0x25, 0x62aea0, Step},
    {0x519e6a, 0xd8, 0x05, 0x62aea4, Step}, {0x519e92, 0xd8, 0x25, 0x62aea4, Step},
    {0x4d8f21, 0xd8, 0x25, 0x61e61c, Step}, // time left before scenery is removed
    {0x4eba8b, 0xd8, 0x25, 0x6d402c, Step}, {0x4ebaa8, 0xd9, 0x05, 0x6d402c, Step}, // riders catching up
    {0x4ebbeb, 0xd9, 0x05, 0x6d402c, Step},
    {0x5a4346, 0xd8, 0x05, 0x617b2c, DrawnStep}, {0x5a65a1, 0xd8, 0x0d, 0x617b2c, DrawnStep}, // new particles
};
float scaled[std::size(amounts)];

void ScaleAmounts() {
    pitchShare = Scale(At<float>(0x616f54), Blend);
    for (size_t i = 0; i < std::size(amounts); ++i) scaled[i] = Scale(At<float>(amounts[i].source), amounts[i].kind);
}

bool variable; // our timing is in place of the game's

uint32_t GameTime() {
    if (!variable) return OriginalTime();
    return uint32_t((double(Ticks()) + sinceTick) * 1000 / originalRate);
}

void Advance(float length) {
    const uint32_t clockBefore = GameTime();
    previousFrame = frame;
    frame = StepScale() = length;
    stepSeconds = length / originalRate;
    garageCameraStep = 0.08f * length;
    bikeRate = originalRate / length;
    sinceTick += length;
    ticked = sinceTick >= 1 - tickTolerance;
    if (ticked) {
        sinceTick = std::max(0.0, sinceTick - 1);
        ++Ticks();
        ++At<int64_t>(0x735458);
        CdeclCall<void>(0x56baf0);
    }
    // Race and menu timers add whole milliseconds a frame, 16 in the original. Carry the rest over.
    static float carried;
    carried += length * At<float>(0x65ec14) * 16;
    const float whole = std::floor(carried);
    carried -= whole;
    wholeMilliseconds = (whole + 0.25f) / 1000;
    ticksSeen = Ticks();
    clockAdvance = int(GameTime() - clockBefore);
    ScaleAmounts();
}

float FrameMilliseconds() { return Ticks() == ticksSeen ? wholeMilliseconds : CdeclCall<float>(0x56c070); }

// This timer converts seconds with 60 * (1000 / 60), not 1000.
float TaskTime() {
    return Ticks() == ticksSeen ? wholeMilliseconds * (1000.f / 960) : CdeclCall<float>(0x56c070);
}

// Keep the native integration counts intact. The scheduler needs the number of
// unpaused updates in each of the two ticks covered by its safety checks.
uint32_t bikeTick, updatesInTick, lastTickUpdates;
uint32_t BikeTick() { return bikeTick; }
uint32_t inputMilliseconds;
double inputTicks;
bool newInputTick;
uint32_t InputTime() { return At<uint32_t>(0x6d2c4c) ? inputMilliseconds : 0; }

uint32_t InputAge(uint32_t start) { return InputTime() - start; }

float AdvanceInputTime() {
    // Called just before the native increment, never while paused.
    if (!At<uint32_t>(0x6d2c4c)) {
        inputTicks = 0;
        bikeTick = updatesInTick = lastTickUpdates = 1;
    } else if (newInputTick) {
        ++bikeTick;
        lastTickUpdates = updatesInTick;
        updatesInTick = 1;
    } else {
        ++updatesInTick;
    }
    newInputTick = Ticked();
    inputTicks += Ticks() == ticksSeen ? frame : 1;
    inputMilliseconds = uint32_t(uint64_t(inputTicks * 1000 / originalRate));
    return FrameMilliseconds();
}

void StartFrame(float passed) {
    // Allow small limiter jitter without splitting every late 60 Hz frame.
    // Each step can dispatch only one tick, including ticks due from accumulated carry.
    const int due = int(sinceTick + passed + tickTolerance);
    const int steps = std::max({1, due, int(std::ceil(passed - 0.02f))});
    undrawn = steps - 1;
    SkipDrawing() = undrawn > 0;
    drawnFrame = passed;
    if (host.frame) host.frame(passed * 1000 / originalRate);
    Advance(passed / steps);
}

// Everything that differs from the original while our timing runs.
struct Patch {
    uintptr_t address;
    std::vector<BYTE> original, changed;
};
std::vector<Patch> patches;
std::vector<BYTE*> landings; // bikes whose landing the dirt has not seen yet

// Only between two frames, when none of the changed code is running.
void SetVariable(bool on) {
    if (on == variable) return;
    if (on) {
        for (const Patch& patch : patches) WriteBytes(patch.address, patch.changed.data(), patch.changed.size());
        frameTime = deadline = StepStart();
        // The input clock went by the game's own counter so far
        bikeTick = At<uint32_t>(0x6d2c4c);
        inputTicks = bikeTick;
        inputMilliseconds = uint32_t(uint64_t(inputTicks * 1000 / originalRate));
        updatesInTick = lastTickUpdates = 1;
        newInputTick = true;
    } else {
        for (auto patch = patches.rbegin(); patch != patches.rend(); ++patch) // some lie within others
            WriteBytes(patch->address, patch->original.data(), patch->original.size());
        frame = StepScale() = 1;
        ticked = true; // sinceTick stays, for when we are back: dropping it would lose time
        landings.clear();
        if (host.frame) host.frame(0);
    }
    variable = on;
}

void EndFrame() {
    if (undrawn) {
        SkipDrawing() = --undrawn > 0;
        Advance(frame);
        return;
    }
    const int rate = FrameRate();
    SetVariable(rate != originalRate);
    if (!variable) return host.limiter ? host.limiter() : CdeclCall<void>(0x56bbc0);
    deadline += rate ? frequency / rate : 0;
    if (deadline > Now()) WaitUntil(deadline);
    else deadline = Now();
    const int64_t now = Now();
    const float passed = std::clamp(float(double(now - frameTime) * originalRate / frequency), 0.001f, float(longestFrame));
    frameTime = StepStart() = now;
    StartFrame(passed);
}

// Fields of the bike that change by a fixed amount a step.
constexpr int counters[] = {2552, 2600};

int Counted(int before, int after) {
    const bool counting = before && after && (before > 0) == (after > 0) && std::abs(after - before) <= 5;
    return counting && !Ticked() ? before : after; // anything else is a change of state
}

void NoteLanding(BYTE* bike, int airBefore) {
    const int air = *reinterpret_cast<int*>(bike + 2600);
    const bool landed = airBefore > 0 && air == 0;
    if (landed && std::find(landings.begin(), landings.end(), bike) == landings.end()) landings.push_back(bike);
}

// Dirt runs on ticks and only accepts a landing of age 0, which that tick may already have aged.
bool __fastcall LandingImpact(BYTE* bike, int, float* impact) {
    const int air = *reinterpret_cast<int*>(bike + 2600);
    const auto landing = std::find(landings.begin(), landings.end(), bike);
    const bool unseen = landing != landings.end();
    if (unseen) landings.erase(landing);
    const bool justLanded = unseen && air < 0 && air >= -4; // older ones were left by a rider who crashed
    if (air != 0 && !justLanded) return false;
    *impact = *reinterpret_cast<float*>(bike + 2808);
    return true;
}

int __fastcall StepBike(BYTE* bike) {
    const int airBefore = *reinterpret_cast<int*>(bike + 2600);
    int count[std::size(counters)];
    for (size_t i = 0; i < std::size(counters); ++i) count[i] = *reinterpret_cast<int*>(bike + counters[i]);
    const int result = ThisCall<int>(0x4c4430, bike);
    for (size_t i = 0; i < std::size(counters); ++i) {
        int& now = *reinterpret_cast<int*>(bike + counters[i]);
        now = Counted(count[i], now);
    }
    NoteLanding(bike, airBefore);
    return result;
}

// Grip and pitch read both wheel ages before StepBike returns. Keep transitions
// immediate (1 airborne, 0 grounded), but don't advance an age between ticks.
void __fastcall StepSuspension(int* wheel) {
    int& age = wheel[188 / 4];
    const int before = age;
    ThisCall<void>(0x4f0140, wheel);
    if (!Ticked()) age = age > 0 ? std::max(before, 1) : std::min(before, 0);
}

void __fastcall LocalCollisions(BYTE* rider, int, int first) {
    // When protected, the only native work is the immunity countdown.
    if (!Ticked() && (rider[940] || *reinterpret_cast<int*>(rider + 944))) return;
    ThisCall<void>(0x4b05b0, rider, first);
}

// Still sample input every update. Only cancel the increment belonging to the current
// preload state, before the game's timeout comparison can disarm a valid jump.
void __fastcall Preload(int* state) {
    const int mode = state[5];
    if (Ticked() || mode < 2 || mode == 5 || mode > 7) return ThisCall<void>(0x4becd0, state);
    int& count = state[mode == 2 ? 3 : (mode == 3 || mode == 6) ? 4 : 2];
    const int before = count;
    --count;
    ThisCall<void>(0x4becd0, state);
    count = before;
}

void __fastcall ChargeClutch(int* bike) {
    if (!Ticked()) return;
    int& charge = bike[0xae0 / 4];
    charge = bike[0xa28 / 4] > 0 ? std::max(0, charge - 5) : std::min(60, charge + 1);
}

void __fastcall AIControls(int* bike) {
    // Recovery mode 3 increments before comparing its timeout, even from zero.
    controlTick = Ticked();
    if (!controlTick && bike[2696 / 4] == 3) --bike[2700 / 4];
    ThisCall<void>(0x4aa6e0, bike);
}

void __fastcall Wheelie(int* bike) {
    // The negative lockout must not reach zero early and re-arm a trick.
    const int mode = bike[1188 / 4];
    int& age = bike[2588 / 4];
    if (!Ticked() && !(bike[2684 / 4] & 1) && ((mode == 0 && age < 0) || mode == 2 || mode == 3))
        --age;
    ThisCall<void>(0x4bfbc0, bike);
}

float StepRate(uint32_t name, int required) {
    return CdeclCall<float>(0x4136c0, name, required) * frame;
}

// This torque is proportional to the change in pose, not the pose itself.
// Integration already multiplies by the timestep; convert the change back to a rate.
float WhipCoupling(const char* name, int required) {
    return CdeclCall<float>(0x4136f0, name, required) / frame;
}

void TurnHead(float* current, const float* target, const float* speed) {
    const float step = *speed * frame;
    CdeclCall<void>(0x4eb530, current, target, &step);
}

void ScheduleBike() {
    // EndFrame already accounts for elapsed time. Leave recorded replay flags alone.
    At<BYTE>(0x6d3e85) = 0;
}

int __fastcall FullBikeStep(uint32_t* bike) {
    const uint32_t now = bike[1232 / 4];
    uint32_t& lastFull = bike[1236 / 4];
    // Never skip two whole ticks or reduce physics in the tick after impact.
    if (now - lastFull > updatesInTick || now - bike[1240 / 4] < updatesInTick + lastTickUpdates)
        return 1;
    // The native one-update guard would otherwise interrupt a reduced tick.
    // Keep its rider, landing, suspension, recovery and braking checks.
    if (now - lastFull <= 1) return ThisCall<int>(0x4bd570, bike);
    const uint32_t saved = lastFull;
    lastFull = now - 1;
    const int full = ThisCall<int>(0x4bd570, bike);
    lastFull = saved;
    return full;
}

int __fastcall StartBikeStep(BYTE* bike, int edx, int steps) {
    int& air = *reinterpret_cast<int*>(bike + 0xa28);
    const int before = air;
    float& interval = *reinterpret_cast<float*>(bike + 1220);
    const float skipped = bike[1461] ? interval : 0;
    const int result = reinterpret_cast<int(__fastcall*)(BYTE*, int, int)>(0x4bd710)(bike, edx, steps);
    countSteps = Ticked() ? steps : 0;
    if (!countSteps) air = before; // steering and take-off checks read this before StepBike returns
    leanReleaseStep = *reinterpret_cast<float*>(bike + 1216);
    bikeStep = leanReleaseStep * frame;
    pathSpeedStep = At<float>(0x6d3ba4) * frame;
    // A reduced step integrates motion without sampling suspension. Its duration
    // need not match the previous one, so don't multiply the latest dt by a count.
    if (bike[1461] && *reinterpret_cast<int*>(bike + 1228) > 1)
        interval = skipped + previousFrame * *reinterpret_cast<float*>(bike + 1356) / originalRate;
    else
        interval *= previousFrame;
    return result;
}

struct LandingPrediction {
    int age;
    BYTE valid;
    float remaining, horizon;
    float point[4], normal[4];
};

void __fastcall PredictLanding(LandingPrediction* state, int, float* position, float* velocity, float gravity, int steps) {
    const int before = state->age;
    // Native tests age before incrementing. The refresh is due on tick five,
    // not on the first render after tick four. Keep time-to-impact moving.
    if (!Ticked() && state->valid && before >= 4) {
        state->remaining = std::max(0.f, state->remaining - stepSeconds * steps);
        return;
    }
    ThisCall<void>(0x4bf7d0, state, position, velocity, gravity, steps);
    if (!Ticked() && state->age > before) state->age = before;
}

float StopTurnFactor(const char* name, int required) {
    return Scale(CdeclCall<float>(0x4136f0, name, required), Decay);
}

void __fastcall SteerBike(BYTE* bike, int, int steps) { // stopping at the finish shortens the step
    int* locks = reinterpret_cast<int*>(bike + 0xa44);
    const int before[] = {locks[0], locks[1]};
    const int& leanEdges = *reinterpret_cast<int*>(bike + 2648);
    const int edgesBefore = leanEdges;
    controlTick = Ticked();
    ThisCall<void>(0x4c28b0, bike, steps);
    // Positive locks count down through 1 -> 0. Negative throttle lock ends on release.
    if (!controlTick)
        for (int i = 0; i < 2; ++i)
            if (before[i] > 0 && locks[i] == before[i] - 1) locks[i] = before[i];
    const float nativeStep = *reinterpret_cast<float*>(bike + 1216);
    bikeStep = nativeStep * frame;
    leanReleaseStep = leanEdges > edgesBefore ? bikeStep : nativeStep; // an edge lasts one update, the AI's lean age whole ticks
}

// Two components fade a pair of values by a fixed amount a step.
template<uintptr_t update>
void __fastcall Fade(BYTE* component) {
    float* const values = reinterpret_cast<float*>(component + 184);
    const float before[] = {values[0], values[1], values[3], values[4]};
    ThisCall<void>(update, component);
    for (int i = 0; i < 2; ++i) {
        const float left = before[2 * i + 1];
        if (left <= 0) continue;
        const float elapsed = std::min(left, stepSeconds);
        values[3 * i] = before[2 * i] + values[3 * i + 2] * (elapsed * originalRate);
        values[3 * i + 1] = left - elapsed;
    }
}

void __fastcall HudFade(int offset, int, int first, int second) {
    for (int i = 0; i < 2; ++i) {
        int& hold = At<int>(0x73e730 + offset + 4 * i);
        float& alpha = At<float>(0x73e73c + offset + 4 * i);
        // Native code decrements before fading, so the last held tick fades out.
        const bool forced = i ? second : first;
        float down = 0;
        if (!forced && hold <= 1) down = frame;
        else if (!forced && hold == 2 && Ticked()) down = sinceTick;
        if (hold > 0 && Ticked()) --hold;
        const float rate = At<float>(0x617040);
        alpha = std::min(1.f, alpha + (frame - down) * rate);
        alpha = std::max(0.f, alpha - down * rate);
    }
}

// Work that belongs to a 60 Hz tick: frame counters, spray thrown a fixed amount at a time.
template<uintptr_t function, class... Arguments>
int __fastcall OnTick(void* object, int edx, Arguments... arguments) {
    if (!Ticked()) return 0;
    const float length = StepScale();
    StepScale() = 1;
    const int result = reinterpret_cast<int(__fastcall*)(void*, int, Arguments...)>(function)(object, edx, arguments...);
    StepScale() = length;
    return result;
}

struct RoostArguments { int values[20]; };

template<uintptr_t function, int field>
int __fastcall CountIn(BYTE* object) {
    int& counter = *reinterpret_cast<int*>(object + field);
    const int before = counter;
    const int result = ThisCall<int>(function, object);
    // Camera and prop timers expire by writing zero; the race counter can be reset by input.
    if constexpr (function == 0x4898a0) counter = Counted(before, counter);
    else if (before > 0 && !Ticked()) counter = before;
    return result;
}

int __fastcall Walk(BYTE* pedestrian) {
    // Unlike bike state changes, the first 0 -> 1 is also a timed increment.
    int& turn = *reinterpret_cast<int*>(pedestrian + 132);
    const int before = turn;
    const int result = ThisCall<int>(0x446d80, pedestrian);
    if (!Ticked() && turn > before) turn = before;
    return result;
}

void __fastcall ScrollList(BYTE* list) {
    float& speed = *reinterpret_cast<float*>(list + 400);
    const float saved = speed;
    if (speed != 10000.f) speed *= frame; // Native default snaps to the selection.
    ThisCall<void>(0x597fc0, list);
    speed = saved;
}

// 3D screen elements include the quest sign. Hover already uses the millisecond clock.
void __fastcall RotateElement(BYTE* element) {
    float* velocity = reinterpret_cast<float*>(element + 0x3c8);
    const float saved[] = {velocity[0], velocity[1], velocity[2]};
    for (int i = 0; i < 3; ++i) velocity[i] *= frame;
    ThisCall<void>(0x58ded0, element);
    std::memcpy(velocity, saved, sizeof(saved));
}

// Decode the same sample until the tick completes. Only a consumed sample may be
// rewound on pause, and its recorded extra-step flag must only fire once.
void __fastcall PlayInput(BYTE* replay, int, void* input) {
    auto& cursor = *reinterpret_cast<uintptr_t*>(replay + 0x30);
    const auto before = cursor;
    ThisCall<void>(0x4eacb0, replay, input);
    if (!Ticked() && cursor != before) {
        cursor = before;
        replay[0x34] = 0;
        At<BYTE>(0x6d3e85) = 0;
    }
}

void __fastcall InstantReplay(BYTE* replay) {
    // The analog scrub speed is in samples per tick. The native button overrides
    // for stepping either way and toggling playback must still run between ticks.
    float& speed = *reinterpret_cast<float*>(replay + 0x378);
    const float saved = speed;
    if (!Ticked()) speed = 0;
    ThisCall<void>(0x4eeda0, replay);
    speed = saved;
}

// Three callers run one script to completion without returning to EndFrame.
// A sub-millisecond frame or a non-tick would otherwise repeat forever.
BYTE* blockingScript;
int __fastcall RunBlockingScript(BYTE* script) {
    BYTE* outer = blockingScript;
    blockingScript = script;
    const int result = ThisCall<int>(0x40ef10, script);
    blockingScript = outer;
    return result;
}

float ScriptMilliseconds() {
    if (blockingScript && blockingScript == At<BYTE*>(0x66bbf4)) return 1.f / originalRate;
    return FrameMilliseconds();
}

void __fastcall WaitInScript(BYTE* script) {
    int& kind = *reinterpret_cast<int*>(script + 156);
    if (kind == 1 || kind == 10) {
        if (script == blockingScript) {
            // The once-per-frame latch is only reset by the outer scheduler.
            kind = 1;
        } else if (!Ticked()) return;
    }
    ThisCall<void>(0x40d560, script);
}

float* Fields(BYTE* object, int offset) { return reinterpret_cast<float*>(object + offset); }

// Capture just the native feedback impulses, before other torques are added.
// Like the original FILD, each replacement leaves one extra value on the x87 stack.
extern "C" {
float pitchRate = originalRate, yawRate = originalRate;
volatile float pitchImpulse, yawImpulse;
void LoadPitchRate();
void LoadYawRate();
}
#ifdef _MSC_VER
__declspec(naked) void LoadPitchRate() {
    __asm { fst dword ptr [pitchImpulse] }
    __asm { fld dword ptr [pitchRate] }
    __asm { ret }
}
__declspec(naked) void LoadYawRate() {
    __asm { fst dword ptr [yawImpulse] }
    __asm { fld dword ptr [yawRate] }
    __asm { ret }
}
#else
asm(".text\n_LoadPitchRate:\n fsts _pitchImpulse\n flds _pitchRate\n ret\n"
    "_LoadYawRate:\n fsts _yawImpulse\n flds _yawRate\n ret\n");
#endif

struct Feedback {
    float rate = originalRate;
    float meanOffset = 0;
};

Feedback IntegrateFeedback(double damping, double length) {
    if (length == 1 || length <= 0 || damping <= 0 || damping >= 1) return {};
    // Sum the original tick's midpoint angles as a geometric series, extended
    // to fractional ticks. Native rotation already includes half the speed change.
    const double share = -std::expm1(length * std::log1p(-damping)) / (length * damping);
    return {float(originalRate * share), float((1 - share) / damping + (1 - length) * share / 2)};
}

BYTE* rotatingBike;
float meanOffset[3];

int __fastcall BikeForces(BYTE* bike) {
    const int air = *reinterpret_cast<int*>(bike + 2600);
    const bool alternate = bike[2568] != 0;
    rotatingBike = nullptr;
    Feedback pitch, yaw;
    const float* axis = Fields(bike, 136);
    const float* inertia = Fields(bike, 228);
    if (frame != 1 && air >= (alternate ? 2 : 7) && !bike[2612] && *reinterpret_cast<int*>(bike + 2588) <= 0) {
        const float length = bikeStep * originalRate;
        if (!bike[2284]) {
            // Pitch torque is along the bike's right axis, then divided by world-axis inertias.
            const float gain = air < 45 ? air * At<float>(0x61dde4) : 0.125f;
            float response = 0;
            for (int i = 0; i < 3; ++i) response += axis[i] * axis[i] / inertia[i];
            pitch = IntegrateFeedback(gain * inertia[2] * response, length);
        }
        if (*Fields(bike, 1428) > 5)
            yaw = IntegrateFeedback(At<float>(alternate ? 0x6d3dcc : 0x6d3dd4), length);
    }
    pitchRate = pitch.rate;
    yawRate = yaw.rate;
    pitchImpulse = 0;
    yawImpulse = 0;
    const int result = ThisCall<int>(0x4be130, bike);
    const float x = pitchImpulse * pitch.meanOffset, y = yawImpulse * yaw.meanOffset;
    if (x || y) {
        for (int i = 0; i < 3; ++i) meanOffset[i] = x * axis[i] * inertia[2] / inertia[i];
        meanOffset[1] += y;
        rotatingBike = bike;
    }
    return result;
}

// Prediction and movement must see the same angle. A collision splits the
// step and changes the forces, so leave those partial moves to the game.
template<uintptr_t function, class... Args>
void __fastcall RotateBike(BYTE* bike, int, Args... args, float seconds) {
    if (bike != rotatingBike || seconds != bikeStep)
        return ThisCall<void>(function, bike, args..., seconds);
    float* speed = Fields(bike, 72);
    const float saved[] = {speed[0], speed[1], speed[2]};
    for (int i = 0; i < 3; ++i) speed[i] += meanOffset[i];
    ThisCall<void>(function, bike, args..., seconds);
    std::memcpy(speed, saved, sizeof(saved));
}

template<uintptr_t function>
int __fastcall StepProp(BYTE* prop) {
    *Fields(prop, 372) = stepSeconds;
    return ThisCall<int>(function, prop);
}

// A rider thrown off moves by its velocities once a frame.
int __fastcall StepThrownRider(BYTE* rider) {
    if (frame == 1 || At<BYTE*>(0x6d2c44)[48] || *reinterpret_cast<int*>(rider + 148) != 1)
        return ThisCall<int>(0x4aba70, rider);
    float* const velocity = Fields(rider, 28), * const fall = Fields(rider, 44), * const gravity = Fields(rider, 124);
    const float gravityBefore[] = {gravity[0], gravity[1], gravity[2]};
    // Native order: move before drag, but after gravity. Sum both over a fractional tick.
    const float travel = -std::expm1(frame * std::log(0.99f)) / (1 - 0.99f);
    const float bias = (1 - frame) * 0.5f;
    for (int i = 0; i < 3; ++i) {
        velocity[i] *= travel;
        fall[i] = (fall[i] + gravity[i] * bias) * frame;
        gravity[i] *= frame * frame;
    }
    const int result = ThisCall<int>(0x4aba70, rider);
    const bool hit = *reinterpret_cast<int*>(rider + 4) != 0;
    const float drag = hit ? 0.96f : 0.99f;
    const float restore = Scale(drag, Decay) / (drag * travel);
    const float fallBias = bias * (hit ? At<float>(0x6183b8) : 1.f);
    for (int i = 0; i < 3; ++i) {
        velocity[i] *= restore;
        fall[i] = fall[i] / frame - gravityBefore[i] * fallBias;
        gravity[i] = gravityBefore[i];
    }
    return result;
}

float StepSeconds() { return stepSeconds; }

template<uintptr_t update>
void __fastcall SmoothRemote(BYTE* remote) {
    // Latency is expressed in whole native-frame milliseconds. A real sub-ms
    // interval truncates to zero here, but is still needed for velocity elsewhere.
    int& cursor = *reinterpret_cast<int*>(remote + 528);
    const int before = cursor;
    float& interval = *Fields(remote, 536);
    const float saved = interval;
    interval = 1.f / originalRate;
    ThisCall<void>(update, remote);
    interval = saved;
    if (!Ticked()) cursor = before;
}

int __fastcall RemoteBike(int* bike, int, void* ground) {
    // Remote bikes do not run StartBikeStep; never borrow the last local bike's count.
    int& air = bike[2600 / 4];
    const int before = air;
    const int result = ThisCall<int>(0x4c0780, bike, ground);
    if (!Ticked() && ((before <= 0 && air < 0) || (before > 0 && air > 0))) air = before;
    return result;
}

// Counts packets' worth of time: pending joins, full refreshes and forced sends go by it.
void ReceivePackets(BYTE* task) {
    BYTE* connection = *reinterpret_cast<BYTE**>(task + 28);
    if (!Ticked()) --*reinterpret_cast<int*>(connection + 5136);
    CdeclCall<void>(0x429dc0, task);
}

// A host relays one update per rider a tick. Clients keep only the last 20.
void RelayMovement(void* task) {
    if (Ticked()) CdeclCall<void>(0x48d320, task);
}

void __fastcall TimeLap(BYTE* laps) {
    *Fields(laps, 164) = stepSeconds;
    ThisCall<void>(0x4d4270, laps);
}

// Scale before the viewer wraps the angle and applies it to the model.
float WheelSpeed(const char* name, int required) {
    return Scale(CdeclCall<float>(0x4136f0, name, required), Step);
}

// The race camera. The amounts it keeps in its own fields are lent scaled.
int __fastcall StepRaceCamera(BYTE* camera) {
    float& distance = *Fields(camera, 628), & turn = *Fields(camera, 632), & speedChange = *Fields(camera, 636);
    const float lent[] = {distance, turn, speedChange};
    distance = Scale(distance, Blend);
    turn = Scale(turn, Blend);
    speedChange /= frame;
    const int result = CountIn<0x4c5290, 404>(camera);
    distance = lent[0];
    turn = lent[1];
    speedChange = lent[2];
    return result;
}

float CameraTurnShare(uint32_t name, int required) { return Scale(CdeclCall<float>(0x4136c0, name, required), Blend); }

int __fastcall StepFollowCamera(BYTE* camera) {
    float& lean = *Fields(camera, 232), & zoom = *Fields(camera, 260);
    const float lent[] = {lean, zoom};
    lean = Scale(lean, Blend);
    zoom = Scale(zoom, Blend);
    const int result = ThisCall<int>(0x44c7c0, camera);
    lean = lent[0];
    zoom = lent[1];
    return result;
}

float* TowardsPoint(float* result, float* from, float* to, float share) {
    return CdeclCall<float*>(0x431c80, result, from, to, Scale(share, Blend));
}

float particleDrag, particlePush[3], travelScale, travelPush[3];

void __fastcall UpdateParticles(BYTE* system, int, float seconds) {
    // Fractional iteration of v' = d*v + p, x' = x + v'. Native drag >= 1 means no drag.
    const double d = std::clamp(*Fields(system, 360), 0.f, 1.f);
    const double t = seconds * originalRate;
    const bool damped = d > 0 && d < 1;
    const double decay = damped ? std::pow(d, t) : d;
    const double push = damped ? (1 - decay) / (1 - d) : t;
    const double travel = damped ? d * push / decay : t;
    const double bias = damped ? (t - travel) / (1 - d) : t * (1 - t) / 2;
    particleDrag = t == 0 ? 1 : float(decay);
    travelScale = float(travel);
    for (int i = 0; i < 3; ++i) {
        const float p = Fields(system, 544)[i];
        particlePush[i] = float(p * (d <= 0 && t > 0 ? 1 : push));
        travelPush[i] = d <= 0 ? 0 : float(p * bias);
    }
    ThisCall<void>(0x57d6b0, system, seconds);
}

void __fastcall MoveVertex(void* system, float* velocity, int index) {
    for (int i = 0; i < 3; ++i) velocity[i] = velocity[i] * particleDrag + particlePush[i];
    const auto table = *static_cast<uintptr_t**>(system);
    ThisCall<void>(table[14], system, index, 0, velocity[0] * travelScale + travelPush[0],
                   velocity[1] * travelScale + travelPush[1], velocity[2] * travelScale + travelPush[2]);
}

void Present() {
    // On 60 Hz screens BetterMTX holds a windowed frame back until a point in the 60 fps schedule. Hide it.
    StepStart() = 0;
    CdeclCall<void>(0x59cd70);
    StepStart() = frameTime;
}

extern "C" {
uintptr_t parseBody = 0x40d0a5;
int OriginalParse(const char* path, BYTE* bytes, int reload, int names);
}
// The five bytes the jump at 0x40d0a0 replaces.
#ifdef _MSC_VER
__declspec(naked) int OriginalParse(const char*, BYTE*, int, int) {
    __asm { sub esp, 8 }
    __asm { push ebx }
    __asm { push ebp }
    __asm { jmp dword ptr [parseBody] }
}
#else
asm(".text\n_OriginalParse:\n sub $8, %esp\n push %ebx\n push %ebp\n jmp *_parseBody\n");
#endif

BYTE* ScriptEnd(BYTE* token) {
    while (*token) {
        const auto next = CdeclCall<BYTE*>(0x40a030, token);
        if (next <= token) return nullptr;
        token = next;
    }
    return token + 1;
}

// Setup writes the normal Camera rows to the archive. Observe the actual menu here, never change its bytes.
int ParseMenu(const char* path, BYTE* bytes, int reload, int names) {
    if (!path || lstrcmpiA(path, "scripts\\MotoX\\MotoxMenusMain.qb")) return OriginalParse(path, bytes, reload, names);
    const auto end = bytes ? ScriptEnd(bytes) : nullptr;
    menuReady = end && std::search(bytes, end, std::begin(cameraPage), std::end(cameraPage)) != end &&
        std::search(bytes, end, std::begin(limitList), std::end(limitList)) != end &&
        std::search(bytes, end, std::begin(vsyncList), std::end(vsyncList)) != end;
    if (!menuReady) Tell("Better MTX's Camera page doesn't have the FPS Limit and VSync rows: off, 60 fps as before; run Setup");
    return OriginalParse(path, bytes, reload, names);
}

struct Hook {
    uintptr_t site;
    uintptr_t original;
    void* replacement;
};

template<class Function>
Hook Call(uintptr_t site, uintptr_t original, Function* replacement) {
    return {site, original, reinterpret_cast<void*>(replacement)};
}

template<class Function>
void Jump(uintptr_t address, Function* target, void (*write)(uintptr_t, const void*, size_t) = WriteBytes) {
    BYTE jump[5] = {0xe9};
    const uint32_t offset = reinterpret_cast<uintptr_t>(target) - address - 5;
    std::memcpy(jump + 1, &offset, sizeof(offset));
    write(address, jump, sizeof(jump));
}

// Makes an x87 or mov instruction with a [register+disp32] or absolute operand read one of our floats.
struct Operand {
    uintptr_t address;
    BYTE opcode, mode, newOpcode;
    const void* source;
};
constexpr Operand operands[] = {
    {0x4bc5d5, 0xd8, 0x0d, 0xd8, &pitchShare}, // reach shares the normal pitch blend
    {0x4c03a3, 0x8b, 0x8e, 0x8b, &countSteps}, // airborne and grounded counters
    {0x4c06e3, 0x2b, 0x86, 0x2b, &countSteps},
    {0x4b2245, 0xd9, 0x81, 0xd9, &bikeStep}, // where the bike will be half a step on
    {0x4b9765, 0xd8, 0x89, 0xd8, &bikeStep}, // turn of a rider sliding on the ground
    {0x4b93a3, 0xd9, 0x86, 0xd9, &bikeStep}, // time on the brake
    {0x4baf30, 0xd8, 0xb6, 0xd8, &bikeStep}, // throttle turn kick
    {0x4bb02b, 0xd8, 0xb6, 0xd8, &leanReleaseStep},
    {0x4bb08d, 0xd8, 0xa6, 0xd8, &bikeStep}, // boost time left
    {0x4bb115, 0xd9, 0x86, 0xd9, &bikeStep}, // velocity
    {0x4bb169, 0xd9, 0x86, 0xd9, &bikeStep}, // angular velocity
    {0x4bd693, 0x8b, 0x86, 0x8b, &bikeStep}, // riders far away: all four integrations
    {0x4bd69f, 0x8b, 0x8e, 0x8b, &bikeStep},
    {0x4bd6e3, 0x8b, 0x8e, 0x8b, &bikeStep},
    {0x4bd6f1, 0x8b, 0x96, 0x8b, &bikeStep},
    {0x4bf419, 0xd9, 0x86, 0xd9, &bikeStep}, // a hard landing takes the last move back
    {0x4c2027, 0xd8, 0x8e, 0xd8, &bikeStep}, // slide lean
    {0x4c2054, 0xd8, 0x8e, 0xd8, &bikeStep},
    {0x4c30ad, 0xd8, 0x8e, 0xd8, &bikeStep}, // lateral velocity from local roll rate
    {0x4c3225, 0x8b, 0x86, 0x8b, &bikeStep}, // position, rotation and collision
    {0x4c0afb, 0xd9, 0x05, 0xd9, &pathSpeedStep}, // riders on their racing line
    {0x4c0b0f, 0xd8, 0x25, 0xd8, &pathSpeedStep},
    {0x4c0b23, 0xd8, 0x0d, 0xd8, &bikeStep},
    {0x4bf82b, 0xdb, 0x05, 0xd9, &bikeRate}, // time left in the air
    {0x4d5eb7, 0xd9, 0x82, 0xd9, &stepSeconds}, // crashed riders and bikes
    {0x4d5ef5, 0x8b, 0x88, 0x8b, &stepSeconds},
    {0x4d5f13, 0xd9, 0x81, 0xd9, &stepSeconds},
    {0x4d5f42, 0x8b, 0x88, 0x8b, &stepSeconds},
    {0x4d6b83, 0x8b, 0x91, 0x8b, &stepSeconds},
    {0x53c8a9, 0xdc, 0x05, 0xd8, &garageCameraStep},
    {0x53c8c5, 0xdc, 0x05, 0xd8, &garageCameraStep},
    {0x53c8e1, 0xdc, 0x05, 0xd8, &garageCameraStep},
};

const char* Unexpected(uintptr_t address) {
    std::snprintf(status, sizeof(status), "off: unexpected bytes at 0x%X (another mod or game version?)", unsigned(address));
    return status;
}

void Change(uintptr_t address, const void* bytes, size_t size) {
    const BYTE* const original = &At<BYTE>(address), * const changed = static_cast<const BYTE*>(bytes);
    patches.push_back({address, {original, original + size}, {changed, changed + size}});
}

template<class Function>
void ChangeCall(uintptr_t site, Function* replacement) {
    const uint32_t offset = reinterpret_cast<uintptr_t>(replacement) - site - 5;
    Change(site + 1, &offset, sizeof(offset));
}

// Checks everything first; returns what stopped it, or null. The timing itself waits for SetVariable.
const char* Install() {
    const auto hostLimiter = reinterpret_cast<uintptr_t>(host.limiter);
    constexpr uintptr_t site = 0x422b0c;
    const auto target = site + 5 + At<int32_t>(site + 1);
    if (At<BYTE>(site) != 0xe8 || (target != 0x56bbc0 && (!hostLimiter || target != hostLimiter))) return Unexpected(site);
    const Hook hooks[] = {
        Call(0x4b2398, 0x4bd850, ScheduleBike),
        Call(0x57f9f0, 0x57d6b0, UpdateParticles),
        Call(0x57913f, 0x56c070, FrameMilliseconds),    // marks on the ground
        Call(0x574ed0, 0x578650, OnTick<0x578650>),     // scenery loaded a part at a time
        Call(0x574ea0, 0x59cd70, Present),
        Call(0x59cb92, 0x450f00, OnTick<0x450f00, float>), // rain is counted but never drawn
        Call(0x59cb9d, 0x47b930, OnTick<0x47b930>),
        Call(0x4b23f6, 0x4c4430, StepBike),
        Call(0x4dad23, 0x4b7be0, LandingImpact),
        Call(0x4c35a1, 0x4f0140, StepSuspension),
        Call(0x4c35ac, 0x4f0140, StepSuspension),
        Call(0x4c346c, 0x4b05b0, LocalCollisions),
        Call(0x4b082e, 0x4adde0, OnTick<0x4adde0, void*, int>),
        Call(0x4c4463, 0x4bd710, StartBikeStep),
        Call(0x4c447a, 0x4bd570, FullBikeStep),
        Call(0x4bd5af, 0x494190, BikeTick),
        Call(0x4c3e47, 0x4bd710, StartBikeStep),
        Call(0x4c3606, 0x4c28b0, SteerBike),
        Call(0x4c2931, 0x4136f0, StopTurnFactor),
        Call(0x4c294c, 0x4136f0, StopTurnFactor),
        Call(0x4c35e0, 0x4aa6e0, AIControls),
        Call(0x4c3615, 0x4bfbc0, Wheelie),
        Call(0x4b7766, 0x4c0780, RemoteBike),
        Call(0x4b7779, 0x4c0780, RemoteBike),
        Call(0x4c0441, 0x4bf7d0, PredictLanding),
        Call(0x4c2d94, 0x4becd0, Preload),
        Call(0x4bff82, 0x4136c0, StepRate),
        Call(0x4bff99, 0x4136c0, StepRate),
        Call(0x4c5434, 0x4136c0, StepRate), // camera roll and push, before applying the pose
        Call(0x4c545a, 0x4136c0, StepRate),
        Call(0x4c0208, 0x4136f0, WhipCoupling),
        Call(0x4c0270, 0x4136f0, WhipCoupling),
        Call(0x4ef2e5, 0x4eb530, TurnHead),
        Call(0x4ef32c, 0x4eb530, TurnHead),
        Call(0x4ee4e3, 0x4ecd40, OnTick<0x4ecd40>), // respot and wrong-way checks
        Call(0x4ee50f, 0x4ecd40, OnTick<0x4ecd40>),
        Call(0x43993e, 0x4eab60, OnTick<0x4eab60, void*>),
        Call(0x4398cb, 0x4eacb0, PlayInput),
        Call(0x48b867, 0x4eeda0, InstantReplay),
        Call(0x4eeb23, 0x4ee630, OnTick<0x4ee630>),
        Call(0x4eeb2a, 0x4ee530, OnTick<0x4ee530>),
        Call(0x4c365a, 0x4be130, BikeForces),
        Call(0x4c7e26, 0x4d54c0, RotateBike<0x4d54c0, void*>),
        Call(0x4c8366, 0x4d54c0, RotateBike<0x4d54c0, void*>),
        Call(0x4c7fe6, 0x4d56b0, RotateBike<0x4d56b0>),
        Call(0x4c8753, 0x4d56b0, RotateBike<0x4d56b0>),
        Call(0x40fd52, 0x40ef10, RunBlockingScript),
        Call(0x46e872, 0x40ef10, RunBlockingScript),
        Call(0x574e19, 0x40ef10, RunBlockingScript),
        Call(0x40ef40, 0x40d560, WaitInScript),
        Call(0x40d5c2, 0x56c070, ScriptMilliseconds),
        Call(0x4acf90, 0x4acd50, StepProp<0x4acd50>),
        Call(0x4acf97, 0x4accd0, StepProp<0x4accd0>),
        Call(0x4b2778, 0x4aba70, StepThrownRider),
        Call(0x4a84e5, 0x4136f0, WheelSpeed),
        Call(0x434241, 0x4321a0, OnTick<0x4321a0>), // model phases truncate to 12 bits after each add
        Call(0x48b872, 0x4ab4f0, OnTick<0x4ab4f0>), // track oscillators reverse by a whole phase step
        Call(0x57250f, 0x56c070, TaskTime),
        Call(0x4c5efb, 0x4136c0, CameraTurnShare),
        Call(0x43e95d, 0x431c80, TowardsPoint),
        Call(0x4c443f, 0x4ef150, OnTick<0x4ef150>),     // flashing after a respot
        Call(0x4beac3, 0x4efa60, OnTick<0x4efa60, RoostArguments>), // spraying the crowd
        Call(0x48a578, 0x4b08c0, OnTick<0x4b08c0, int>), // riders colliding
        Call(0x5370e5, 0x4ae0a0, OnTick<0x4ae0a0>),
        Call(0x5370ed, 0x536c80, OnTick<0x536c80>),     // sending the local rider's movement
        Call(0x42c5f3, 0x42bdb0, OnTick<0x42bdb0, int>), // sending queued packets; forced sends stay immediate
        Call(0x53ae8e, 0x4e0b50, OnTick<0x4e0b50>),     // sounds fading
        Call(0x5287cb, 0x4a3490, OnTick<0x4a3490, int, int>), // direction of a shadow
        Call(0x48b7d3, 0x4898a0, CountIn<0x4898a0, 192>),
        Call(0x447025, 0x446d80, Walk),
        Call(0x4472c2, 0x446d80, Walk),
        Call(0x4d4289, 0x56be90, StepSeconds),          // network laps overwrite +A4h before adding it
        Call(0x4b755d, 0x56be90, StepSeconds),          // riders of other players
        Call(0x539d52, 0x56be90, StepSeconds),
        Call(0x47b806, 0x56c070, FrameMilliseconds),
        Call(0x47c30f, 0x56c070, FrameMilliseconds),
        Call(0x47c322, 0x56c070, FrameMilliseconds),
        Call(0x47c403, 0x56c070, FrameMilliseconds),
        Call(0x48b949, 0x56c070, FrameMilliseconds),
        Call(0x48ba41, 0x56c070, FrameMilliseconds),
        Call(0x48badb, 0x56c070, FrameMilliseconds),
        Call(0x493628, 0x56c070, FrameMilliseconds),
        Call(0x494054, 0x56c070, FrameMilliseconds),
        Call(0x49496a, 0x56c070, FrameMilliseconds),
        Call(0x494980, 0x56c070, AdvanceInputTime),
        // These three trick checks subtract an input timestamp from the global clock.
        Call(0x452e7a, 0x56bed0, InputTime),
        Call(0x45450a, 0x56bed0, InputTime),
        Call(0x456026, 0x56bed0, InputTime),
    };
    const Hook slots[] = { // the same, for stored function pointers
        Call(0x63474c, 0x58ded0, RotateElement),
        Call(0x6349fc, 0x597fc0, ScrollList),
        Call(0x634a30, 0x597fc0, ScrollList),
        Call(0x634a64, 0x597fc0, ScrollList),
        Call(0x61d224, 0x4b7790, SmoothRemote<0x4b7790>),
        Call(0x61d228, 0x4b6ad0, SmoothRemote<0x4b6ad0>),
        Call(0x62bd88, 0x5384b0, SmoothRemote<0x5384b0>),
        Call(0x61df54, 0x4c4780, Fade<0x4c4780>),
        Call(0x618350, 0x44b750, Fade<0x44b750>),
        Call(0x61df2c, 0x4c5290, StepRaceCamera),
        Call(0x618328, 0x44c7c0, StepFollowCamera),
        Call(0x61c554, 0x497450, CountIn<0x497450, 336>),
        Call(0x61e670, 0x4dc0d0, OnTick<0x4dc0d0>), // dirt, dust and exhaust
        Call(0x61e840, 0x4de500, OnTick<0x4de500>), // engine popping
        Call(0x61e4b0, 0x4d4270, TimeLap),
        Call(0x61ee38, 0x4ea460, OnTick<0x4ea460>), // crowd excitement
    };
    const Hook tasks[] = { // copied when a network game starts, so these stay. Every original frame is a tick to them
        Call(0x42c755, 0x429dc0, ReceivePackets),
        Call(0x4911bb, 0x48d320, RelayMovement),
    };
    // All or nothing: half of these would run parts of the game too fast.
    // Sound delays use the 60 Hz clock, not the bike's integration counter (+4D0).
    constexpr uintptr_t soundTimes[] = {
        0x4cb379, 0x4cc221, 0x4cc274, 0x4cc413, 0x4cc473, 0x4cc499, 0x4cc4ba, 0x4cc4ea,
        0x4cc50e, 0x4cc671, 0x4cc6eb, 0x4cc72a, 0x4cc7aa, 0x4cc86d, 0x4cc8b7, 0x4cc941, 0x4cc9cb
    };
    for (auto site : soundTimes)
        if (At<BYTE>(site) != 0x8b || (At<BYTE>(site + 1) & 0xc0) != 0x80 || At<int>(site + 2) != 0x4d0) return Unexpected(site);
    if (std::memcmp(reinterpret_cast<void*>(0x4b0835), "\x8b\x87\x8c\x02\x00\x00\x8b\x94\x86\x58\x03\x00\x00", 13)) return Unexpected(0x4b0835);
    if (std::memcmp(reinterpret_cast<void*>(0x4c2b85), "\x39\x9e\x28\x0a\x00\x00\x7f\x20\x8b", 9)) return Unexpected(0x4c2b85);
    if (At<uint32_t>(0x4bc5d7) != 0x616f54) return Unexpected(0x4bc5d7);
    struct Load { Hook hook; uint16_t opcode; };
    const Load loads[] = {
        {Call(0x4c2e46, 2772, AgeThrottle), 0x86ff}, {Call(0x4aaab0, 2772, AgeThrottle), 0x86ff},
        {Call(0x4c2f09, 2780, AgeBrake), 0x86ff},    {Call(0x4aaacd, 2780, AgeBrake), 0x86ff},
        {Call(0x4bad7e, 1216, BrakeKick), 0xb6d8},
        {Call(0x4aab94, 2648, AgeLean), 0x86ff}, // player 4C303A counts edges, not elapsed time
        {Call(0x4c3056, 2656, AgeTurn), 0x86ff},     {Call(0x4aabb1, 2656, AgeTurn), 0x86ff},
        {Call(0x4be62a, 0x65e750, LoadPitchRate), 0x05db},
        {Call(0x4be745, 0x65e750, LoadYawRate), 0x05db},
        {Call(0x4bc920, 0x318, ScaleSteering), 0x86d9},
        {Call(0x4bc5fe, 0x616f54, BlendRiderPitch), 0x0dd8},
        {Call(0x4b6447, 0x65e750, RewindRemote), 0x3df7}, {Call(0x538bf5, 0x65e750, RewindRemote), 0x3df7},
        {Call(0x4b705e, 0x65e750, RemoteSpeed), 0x05db},
        {Call(0x4b270e, 0x554, LocalFade), 0xa6d8}, // camera target moves from bike to thrown rider
        {Call(0x4b766b, 0x25c, RemoteFade), 0xa6d8},
    };
    for (const auto& [hook, opcode] : loads)
        if (At<uint16_t>(hook.site) != opcode || At<uint32_t>(hook.site + 2) != hook.original) return Unexpected(hook.site);
    for (const Hook& hook : hooks) // a call or a jump
        if ((At<BYTE>(hook.site) & 0xfe) != 0xe8 || hook.site + 5 + At<int32_t>(hook.site + 1) != hook.original) return Unexpected(hook.site);
    for (const Operand& operand : operands)
        if (At<BYTE>(operand.address) != operand.opcode || At<BYTE>(operand.address + 1) != operand.mode) return Unexpected(operand.address);
    if (std::memcmp(reinterpret_cast<void*>(0x59463c), "\x8b\x81\x30\xe7\x73\x00\x3b\xc3\x7e\x07\x48\x89", 12)) return Unexpected(0x59463c);
    if (std::memcmp(reinterpret_cast<void*>(0x57d80a), "\xd9\x85\x68\x01\x00\x00", 6)) return Unexpected(0x57d80a);
    if (std::memcmp(reinterpret_cast<void*>(0x57d8c1), "\xd9\x44\x24\x10\x8b\x55\x00\xd8\x4e\x08\x83\xec", 12)) return Unexpected(0x57d8c1);
    for (uintptr_t site : {0x494130, 0x494160})
        if (std::memcmp(reinterpret_cast<void*>(site), "\x51\xa1\x4c\x2c\x6d\x00", 6)) return Unexpected(site);
    constexpr uintptr_t clock = 0x56bed0;
    if (std::memcmp(reinterpret_cast<void*>(clock), "\x51\xd9\x05\x58\x6f", 5)) return Unexpected(clock);
    constexpr uintptr_t parse = 0x40d0a0;
    if (std::memcmp(reinterpret_cast<void*>(parse), "\x83\xec\x08\x53\x55", 5)) return Unexpected(parse);
    for (const Hook& slot : slots)
        if (At<uint32_t>(slot.site) != slot.original) return Unexpected(slot.site);
    for (const Hook& task : tasks)
        if (At<uint32_t>(task.site) != task.original) return Unexpected(task.site);
    for (const Amount& amount : amounts)
        if (At<BYTE>(amount.address) != amount.opcode || At<BYTE>(amount.address + 1) != amount.mode ||
            At<uint32_t>(amount.address + 2) != amount.source) return Unexpected(amount.address);
    for (const auto& load : loads) {
        const Hook& rate = load.hook;
        BYTE call[6] = {0xe8, 0, 0, 0, 0, 0x90};
        const uint32_t offset = reinterpret_cast<uintptr_t>(rate.replacement) - rate.site - 5;
        std::memcpy(call + 1, &offset, sizeof(offset));
        Change(rate.site, call, sizeof(call));
    }
    for (const Hook& hook : hooks) ChangeCall(hook.site, static_cast<BYTE*>(hook.replacement));
    for (const Operand& operand : operands) {
        BYTE bytes[6] = {operand.newOpcode, BYTE((operand.mode & 0x38) | 5)};
        std::memcpy(bytes + 2, &operand.source, sizeof(operand.source));
        Change(operand.address, bytes, sizeof(bytes));
    }
    for (auto site : soundTimes) {
        const BYTE load[] = {BYTE((At<BYTE>(site + 1) & 0x38) | 5), 0x50, 0x54, 0x73, 0}; // mov reg,[735450]
        Change(site + 1, load, sizeof(load));
    }
    // Separation inlines the same pair-counter halving as 4ADDE0(false).
    // push 0; push esi; mov ecx,edi; call; jmp 4B085A. Contact impulses still run every step.
    const BYTE separate[] = {0x6a, 0, 0x56, 0x8b, 0xcf, 0xe8, 0, 0, 0, 0, 0xeb, 0x19};
    Change(0x4b0835, separate, sizeof(separate));
    ChangeCall(0x4b083a, OnTick<0x4adde0, void*, int>);
    // Held clutch only: mov ecx,esi; call ChargeClutch; jmp 4C2BBC. Release remains immediate.
    const BYTE clutch[] = {0x8b, 0xce, 0xe8, 0, 0, 0, 0, 0xeb, 0x2e};
    Change(0x4c2b85, clutch, sizeof(clutch));
    ChangeCall(0x4c2b87, ChargeClutch);
    // HUD: ECX is the player's byte offset. Pass both visibility flags, then resume at the script checks.
    const BYTE hud[] = {0x57, 0x56, 0xe8, 0, 0, 0, 0, 0xe9, 0xba, 0, 0, 0};
    Change(0x59463c, hud, sizeof(hud));
    ChangeCall(0x59463e, HudFade);
    // Skip native acceleration, keeping age, trail copies and expiration in the engine.
    const BYTE skipAcceleration[] = {0x8b, 0xcd, 0xeb, 0x61}; // mov ecx,ebp; jmp 57D86F
    Change(0x57d80a, skipAcceleration, sizeof(skipAcceleration));
    // push ebx; mov edx,esi; mov ecx,ebp; call MoveVertex; skip the native vertex call.
    const BYTE move[] = {0x53, 0x8b, 0xd6, 0x8b, 0xcd, 0xe8, 0, 0, 0, 0, 0xeb, 0x21};
    Change(0x57d8c1, move, sizeof(move));
    ChangeCall(0x57d8c6, MoveVertex);
    Jump(0x494130, InputTime, Change);
    Jump(0x494160, InputAge, Change);
    for (const Hook& slot : slots) Change(slot.site, &slot.replacement, sizeof(slot.replacement));
    for (size_t i = 0; i < std::size(amounts); ++i) {
        const float* const copy = &scaled[i];
        Change(amounts[i].address + 2, &copy, sizeof(copy));
    }

    for (const Hook& task : tasks) WriteBytes(task.site, &task.replacement, sizeof(task.replacement));
    Jump(clock, GameTime);
    Jump(parse, ParseMenu);
    RedirectCall(site, EndFrame);
    installed = true;
    std::strcpy(status, "installed; defaults to original 60 fps timing");
    return nullptr;
}
}

void InstallFpsUnlock(const FpsHost& callbacks) {
    host = callbacks;
    LARGE_INTEGER ticks;
    if (!QueryPerformanceFrequency(&ticks) || ticks.QuadPart <= 0) {
        Tell("off: no high-resolution performance counter");
        return;
    }
    frequency = ticks.QuadPart;
    if (SupportedGame()) Install();
    else std::strcpy(status, "off: not the MTX.exe it is made for");
    Tell(status);
}

bool FpsLegacyPresent(const char* installDir) {
    if (GetModuleHandleA("MTXFPSUnlock.asi")) return true;
    if (!installDir || !*installDir) return false;
    const DWORD attrs = GetFileAttributesA((std::string(installDir) + "\\MTXFPSUnlock.asi").c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}
unsigned FpsTickCount() { return unsigned(Ticks()); }
void FpsMenuRegistered() { menuRegistered = true; }
bool FpsMenuAvailable() { return installed && menuReady && menuRegistered && host.fpsLimit; }
int FpsVSyncChoice(int configuredAtStartup) {
    return FpsMenuAvailable() && (configuredAtStartup == 1 || configuredAtStartup == 2) ? configuredAtStartup : 0;
}
