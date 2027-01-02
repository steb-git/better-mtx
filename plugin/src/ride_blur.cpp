// Speed Blur while riding (user 2026-12-21: "can we apply the background blur in the gameplay itself like motion
// blur? but lets make it eat less cpu/gpu usage" / "make sure that we can still hit 60"). [Camera] SpeedBlur
// Off / Low / Medium / High (menu: Options > Better MTX Options > Display > Advanced Display, On = Medium).
//  * What (round 2, user 2026-12-21: "more lifelike just like forza horizon 6 did or modern warfare 2 where it just
//    feels smooth"): camera motion blur by reprojection (photo_fx.cpp, PS_RideBlur). Every pixel's position (depth)
//    is projected with the previous frame's camera, so each streaks along its own path on screen: nearer streaks
//    longer, turns and pitch blur too, the sky only on turns. Exposure is a time (Low 1/120 s, Medium 1/80, High
//    1/50), scaled by the real frame time, so the blur looks the same at any frame rate; streaks taper towards a soft
//    limit. The rider stays sharp (ellipsoid round the bike) and doesn't smear into the world. On at any speed (it is
//    the camera's motion: turns blur standing still); camera cuts get no blur. Nearby riders kept sharp (mask).
//  * Cost: half-size streaks in two passes (6 x 4 taps, by streak length), one pass to the game's target, no per-frame
//    allocations (state block captured, render targets kept). Not run when paused, in photo mode, in split
//    screen, in the front end (the main menu's demo ride: its rider isn't player 1, it smeared), when nobody rides, or
//    with no rider. Background test runs log its GPU time (timestamp queries). Radeon 610M at 1080p, round 1 (a third
//    size, 6 taps): ~2 ms (shrink ~1, streaks 0.2, blend 0.8).
//  * 60 fps: the guard (GuardFrame) only gives the blur fewer taps (g_quality) from its first step on; it never switches it off.
#include "ride_blur.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "brightness.h"
#include "camera.h"
#include "config.h"
#include "terrain.h"
#include "perf.h"
#include "lighting.h"
#include "log.h"
#include "looks.h"
#include "photo_engine.h"
#include "discord.h"
#include "photo_fx.h"
#include "patches.h"
#include "photo_mode.h"
#include "test.h"

namespace {

// No speed threshold any more (user 2026-12-21: "fluid i mean the optical flow of the blur, just like how you see on
// forza horizon 6 in 60fps"): the blur follows the camera's real motion whenever you ride, turning included, so each
// frame's smear bridges to the next one at any speed. (Before: none under ~7 mph, fading in up to ~24 mph.)

struct Sample { double t; float p[3]; };
Sample g_hist[16];
int g_histN = 0, g_head = 0;
bool g_want = false;     // this frame gets the blur (decided at the frame start, for the depth buffer)
// Paused (user 2026-12-21: "can we keep the blur even when on pause, and on the main menu?"): the camera stands still,
// so the last moving frame's streaks are kept, frozen, behind the pause menu. The front end's 3D scenes blur by
// their camera's own motion (no rider there: nothing kept sharp but riders found).
bool g_frozen = false;   // this frame: the paused picture with the last streaks
RideBlurParams g_lastParams;
bool g_lastValid = false;
float g_vel[3] = {};
bool g_haveVel = false;
CamView g_prevView{};      // the camera of the frame before (reprojection)
double g_prevViewT = 0;
bool g_havePrevView = false;
// The camera's motion for the streaks, smoothed over ~50 ms (user 2026-12-21: "when I jump from a ramp and land, the
// blur still is noisy and doesnt go smooth"): the landing shakes the camera, and one frame's jump flipped the streaks
// from frame to frame. World velocity (in/s) and turn rate (rad/s); invalid after a cut or a gap.
float g_sVel[3] = {}, g_sTurn[3] = {};
bool g_sValid = false;

double Now() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / f.QuadPart;
}

// the level chosen (ini, menu or test); Level(): what runs
int Chosen() {
    if (TestOff(kOffBlur)) return 0;
    if (g_test.on && g_test.speedBlur >= 0) {
        if (g_test.blurAB) return (GetTickCount() / 1000) % 2 ? g_test.speedBlur : 0;   // background test: on / off by second
        return g_test.speedBlur;
    }
    return std::clamp(g_cfg.speedBlur, 0, 10);
}
int g_step = 0;   // the 60 fps guard (below), see StepName
constexpr int kLastStep = 3;
// No streaks where the rider or the bike is shown close (user 2026-12-27: "the character select also has that motion blur, same goes to trick
// book and bike select, can we turn them off for that scenarios only?")
int Level() { return GameCloseUpMenu() || GameBuildingTrack() || GameTalking() ? 0 : Chosen(); }

// The camera's velocity over about the last 0.1 s, from where it was drawn each frame. A jump (a cut, a respawn)
// starts again.
void TrackCamera(const CamView& v) {
    const double t = CameraGameClock();
    if (g_histN > 0) {
        const Sample& a = g_hist[g_head];
        const double dt = t - a.t;
        const float d[3] = {v.pos[0] - a.p[0], v.pos[1] - a.p[1], v.pos[2] - a.p[2]};
        if (dt <= 0.0005) return;
        if (dt > 0.25 || std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / dt > 3000.0) g_histN = 0;
    }
    g_head = (g_head + 1) % 16;
    g_hist[g_head] = {t, {v.pos[0], v.pos[1], v.pos[2]}};
    g_histN = std::min(g_histN + 1, 16);
    g_haveVel = false;
    for (int i = 2; i < g_histN; ++i) {
        const Sample& b = g_hist[(g_head - i + 16) % 16];
        const double dt = t - b.t;
        if (dt < 0.08 && i < g_histN - 1) continue;
        if (dt <= 0.01) break;
        for (int k = 0; k < 3; ++k) g_vel[k] = (float)((g_hist[g_head].p[k] - b.p[k]) / dt);
        g_haveVel = true;
        break;
    }
}

void ToView(const CamView& v, const float w[3], bool point, float out[3]) {
    float d[3] = {w[0], w[1], w[2]};
    if (point) for (int i = 0; i < 3; ++i) d[i] -= v.pos[i];
    out[0] = d[0] * v.right[0] + d[1] * v.right[1] + d[2] * v.right[2];
    out[1] = d[0] * v.up[0] + d[1] * v.up[1] + d[2] * v.up[2];
    out[2] = d[0] * v.fwd[0] + d[1] * v.fwd[1] + d[2] * v.fwd[2];
}

// ---- GPU time (background tests only): timestamps round the blur, read a few frames later without waiting -------
struct GpuTimer {
    IDirect3DQuery9 *disjoint = nullptr, *freq = nullptr, *t0 = nullptr, *t1 = nullptr, *m[2] = {};
    bool pending = false;
};
GpuTimer g_q[4];
int g_qNext = 0;
bool g_qFail = false;
double g_gpuSum = 0, g_gpuMax = 0, g_cpuSum = 0, g_cpuMax = 0, g_stage[3] = {};
int g_gpuN = 0, g_cpuN = 0, g_frames = 0, g_blurFrames = 0;
// frame times (interval between this hook's calls while riding) by whether the frame before had the blur: for the
// 60 fps guard below and the background tests' A/B report
struct FrameStat { double sum = 0; int n = 0, over18 = 0; } g_ft[2];
double g_lastCall = 0;
bool g_lastBlur = false, g_still = false;   // the frame before: with streaks; standing, without any

// ---- 60 fps guard ----
// What makes the place's look is not the guard's any more (user 2026-12-28: "the guard mode strips out visual features that are important for the lighting
// (eg: rock quarry shaders) so can we make similar shaders persistent while the more minor ones get turned off and on again shortly", "please dont pixellate
// anything ever again"): the lighting, the sun and its shadows, fog, water, the ground's surface, dirt, Speed Blur and Smooth Edges stay whatever the frame
// rate, and nothing is drawn coarser to save time. It only has the few things of StepName, and tries them again soon.
// How it decides:
// - Late = a frame over 25 ms, or an average over 17.7 (in a window a slow picture is 20 ms, and none is "late"). Two windows of 120 frames in a row.
// - Nothing goes while the graphics card has room (kGpuRoom), or the game's own work is what takes too long (PerfGameSlow): it would bring nothing. The
//   first step, which is hardly seen, goes by the late frames alone: the card's timers miss what the desktop takes (user's log 2026-12-27: 35 fps, "4.6 ms").
// - Back up one step after 15 s at 60 fps; a try that fails is made again after 30, 60, then every 90 s.
constexpr float kGpuRoom = 12.0f, kGpuFull = 15.5f;   // ms of the 16.7
// - Nor while the card stands idle for part of every frame (PerfCardBusy under kCardWaits): then it waits
//   for the processor, and its own timers count that wait as work. User's PC 2026-12-30: a minute into a ride the laptop's heat limiter had the processor
//   at 15 % of its speed, 59 fps became 15, and the ambient occlusion and the grain went for nothing. Such windows count as clean for the way back up.
constexpr float kCardWaits = 0.90f;   // (measured: 0.95 to 0.99 with the card as the limit, 0.86 to 0.91 as the limiter sets in, 0.36 to 0.68 with the processor at 15 to 37 %)
double g_gSum = 0;
int g_quality = 0;   // what the blur draws with: 0 all taps, 1 fewer (g_step >= 1)
int g_gN = 0, g_gMiss = 0, g_gBadRun = 0;
// how long the game has to run clean before the step up from step s is tried: for each step by itself, and forgotten on another track
double g_gUpWait[kLastStep + 1] = {15, 15, 15, 15};
int g_gHeld = 0;   // windows of 120 ridden frames since the step up (not time: a pause proves nothing)
double g_gCleanSince = 0;
bool g_gUpTrying = false;   // a step up in its first minute

const char* StepName(int s) {
    static const char* n[] = {"everything on", "everything on, drawn more cheaply", "ambient occlusion off", "ambient occlusion and the ground's finest grain off"};
    return n[std::clamp(s, 0, kLastStep)];
}
double g_rideAt = -1e9;   // when this ride began
void GuardFrame(double ms) {
    if (g_test.on && g_test.noGuard) { g_step = g_quality = 0; return; }
    if (g_test.on && g_test.guardStep >= 0) { g_step = g_test.guardStep; g_quality = g_step >= 1; return; }
    const double now = Now();
    static double last = 0;
    if (now - last > 1) { g_gCleanSince = 0; g_gN = g_gMiss = g_gBadRun = 0; g_gSum = 0; PerfCardBusy(); }   // a pause or a menu in between: it says nothing about the ride
    last = now;
    if (g_still && g_gCleanSince > 0) g_gCleanSince += ms / 1000;   // standing is easy: it says nothing for the step up
    ++g_gN;
    const double full60 = 1000.0 / 60, frame = PerfTargetMs(), k = frame / full60;   // (longer with [Display] FrameRate: more room for everything)
    g_gMiss += ms > (k > 1.1 ? frame + 16 : 25.0);
    g_gSum += std::min(ms, 34.0 + frame - full60);   // (a lone stall is no slow game)
    if (g_gN < 120) return;
    const double mean = g_gSum / g_gN - (frame - full60);
    // In a window a picture doesn't wait for the next refresh: too much work makes every one of them 20 ms, and none is "late" (user's log
    // 2026-12-27: 47 fps for 80 s with everything on, and nothing happened here).
    if (mean > 17.4) g_gMiss = std::max(g_gMiss, 5);
    if (mean > 17.7) g_gMiss = std::max(g_gMiss, 13);
    const double pct = std::max(100.0 * g_gMiss / g_gN, std::min((mean - 16.67) * 12, 100.0));
    g_gSum = 0;
    float gpu = g_test.on && g_test.lagMs ? 14.0f : LightingGpuMs();   // lag= plays a card near its limit
    const bool full = PerfCardFull();
    const float busy = g_test.on && g_test.lagMs ? 1.0f : PerfCardBusy();
    const bool waits = busy >= 0 && busy < kCardWaits;
    if (g_test.on) Log("guard test: step %d, %d of %d frames late, %.1f ms on the average, the card's timers %.1f ms, the card busy %.0f %% of the time", g_step, g_gMiss, g_gN, mean, gpu, busy * 100);
    if (waits && g_gMiss > 12) {
        static double told = -1e9;
        if (now - told > 60) { told = now; Log("60 fps guard: %.0f %% of frames late (%.1f ms on the average), but the graphics card works only %.0f %% of the time: it waits for the processor, the effects stay", pct, mean, busy * 100); }
    }
    if (g_gMiss <= 4 || waits) {
        if (g_gCleanSince == 0) g_gCleanSince = now;
        float at[8][3];   // a race: not before the field has spread out
        const bool crowd = now - g_rideAt < 45 && CameraRiderPositions(at, 8) >= 5;
        if (g_step > 0 && !crowd && !g_still && now - g_gCleanSince > g_gUpWait[g_step]) {
            const double waited = g_gUpWait[g_step];
            --g_step;
            g_gCleanSince = now;
            g_gHeld = 0;
            g_gUpTrying = true;
            Log("60 fps guard: back up to %s (%.0f s at 60 fps)", StepName(g_step), waited);
        }
    } else {
        g_gCleanSince = 0;
    }
    g_gBadRun = g_gMiss > 12 && !waits ? g_gBadRun + 1 : 0;
    if (g_gUpTrying && !g_gBadRun && !g_still && ++g_gHeld >= 30) { g_gUpTrying = false; g_gUpWait[std::min(g_step + 1, kLastStep)] = 15; }   // it held for a minute: back to the short wait
    const bool slow = PerfGameSlow();
    const bool spare = gpu > 0 && gpu < (slow ? kGpuFull : kGpuRoom) * k && !full;   // something else was slow: no failed try
    if (g_gUpTrying && g_gBadRun >= 1 && !spare) {   // the step up didn't hold: wait longer next time
        g_gUpTrying = false;
        g_step = std::min(g_step + 1, kLastStep);
        g_gUpWait[g_step] = std::min(g_gUpWait[g_step] * 2, 90.0);
        g_gBadRun = 0;
        Log("60 fps guard: down to %s again, next try in %.0f s", StepName(g_step), g_gUpWait[g_step]);
    } else if (g_step >= 1 && g_gBadRun >= 2 && spare) {
        static double told = -1e9;
        g_gBadRun = 0;
        if (now - told > 60) { told = now; Log("60 fps guard: %.0f %% of frames late, but the graphics card needs only %.1f ms a frame%s: not the effects, they stay", pct, gpu, slow ? " and the game's own work more than a frame has" : ""); }
    } else if (g_step < kLastStep && g_gBadRun >= 2) {
        ++g_step;
        g_gBadRun = 0;
        g_gCleanSince = 0;
        Log("60 fps guard: %s, the game misses 60 fps (%.0f %% of frames late, %.1f ms on the average, the graphics card %.1f%s)", StepName(g_step), pct, mean, gpu, full ? ", and full with what Windows draws" : "");
    }
    g_quality = g_step >= 1 ? 1 : 0;
    g_gN = g_gMiss = 0;
}
// A ride's first seconds are its heaviest: a race's eight bikes side by side in their own dirt (user 2026-12-27: "the starting gave me frame
// slowdowns"; 41 fps for the ten seconds it took to notice). So every ride starts at the first step, which is hardly seen, and goes up when it runs.
void GuardRideStart() {
    static const PlaceLook* was = nullptr;
    if (const PlaceLook* here = LookHere(); here != was) { was = here; for (double& w : g_gUpWait) w = 15; }   // what failed on one track may well run on another
    if (g_step == 0) g_step = 1;
    g_gCleanSince = 0;   // (the last ride's clean time counted: a new track's first try came after 2 s, failed, and the effects were gone for 4 minutes: user's log 2026-12-28)
    g_rideAt = Now();
    g_quality = 1;
    g_gN = g_gMiss = g_gBadRun = 0;
    g_gSum = 0;
    g_gUpTrying = false;
}
DWORD g_reportAt = 0;

void QueriesRelease() {
    for (GpuTimer& q : g_q) {
        for (IDirect3DQuery9** p : {&q.disjoint, &q.freq, &q.t0, &q.t1, &q.m[0], &q.m[1]}) if (*p) { (*p)->Release(); *p = nullptr; }
        q.pending = false;
    }
}

void QueriesPoll() {
    for (GpuTimer& q : g_q) {
        if (!q.pending) continue;
        BOOL dis = TRUE;
        UINT64 f = 0, a = 0, b = 0, m0 = 0, m1 = 0;
        if (q.disjoint->GetData(&dis, sizeof dis, 0) != S_OK || q.freq->GetData(&f, sizeof f, 0) != S_OK ||
            q.t0->GetData(&a, sizeof a, 0) != S_OK || q.t1->GetData(&b, sizeof b, 0) != S_OK ||
            q.m[0]->GetData(&m0, sizeof m0, 0) != S_OK || q.m[1]->GetData(&m1, sizeof m1, 0) != S_OK)
            continue;   // not ready yet
        q.pending = false;
        if (dis || !f || b < a || m0 < a || m1 < m0 || b < m1) continue;
        g_stage[0] += (double)(m0 - a) * 1000.0 / (double)f;    // riders' mask (and the copy on the copy path)
        g_stage[1] += (double)(m1 - m0) * 1000.0 / (double)f;   // streaks
        g_stage[2] += (double)(b - m1) * 1000.0 / (double)f;    // the full-size picture with its streaks
        const double ms = (double)(b - a) * 1000.0 / (double)f;
        g_gpuSum += ms;
        g_gpuMax = std::max(g_gpuMax, ms);
        ++g_gpuN;
    }
}

GpuTimer* QueryBegin(IDirect3DDevice9* d) {
    if (!g_test.on || g_qFail) return nullptr;
    GpuTimer& q = g_q[g_qNext];
    if (q.pending) return nullptr;   // the GPU is behind: skip timing this frame
    if (!q.t1 && (FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &q.disjoint)) ||
                  FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &q.freq)) ||
                  FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.t0)) || FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.t1)) ||
                  FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.m[0])) || FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.m[1])))) {
        Log("speed blur: no GPU timestamps on this card, GPU time not measured");
        QueriesRelease();
        g_qFail = true;
        return nullptr;
    }
    g_qNext = (g_qNext + 1) % 4;
    q.disjoint->Issue(D3DISSUE_BEGIN);
    q.t0->Issue(D3DISSUE_END);
    return &q;
}

void QueryEnd(GpuTimer* q) {
    if (!q) return;
    q->t1->Issue(D3DISSUE_END);
    q->freq->Issue(D3DISSUE_END);
    q->disjoint->Issue(D3DISSUE_END);
    q->pending = true;
}

void Report() {
    if (!g_test.on) return;
    const DWORD now = GetTickCount();
    if (!g_reportAt) g_reportAt = now + 10000;
    if (now < g_reportAt) return;
    g_reportAt = now + 10000;
    const double n = g_gpuN ? g_gpuN : 1;
    Log("speed blur (10 s): on in %d of %d frames, Better MTX CPU %.3f ms avg (max %.2f), GPU %.3f ms avg (max %.2f, %d timed: mask %.3f, soft copy + directions %.3f, picture %.3f)",
        g_blurFrames, g_frames, g_cpuN ? g_cpuSum / g_cpuN : 0.0, g_cpuMax, g_gpuSum / n, g_gpuMax, g_gpuN, g_stage[0] / n, g_stage[1] / n, g_stage[2] / n);
    g_stage[0] = g_stage[1] = g_stage[2] = 0;
    if (g_test.blurAB && (g_ft[0].n || g_ft[1].n))
        Log("speed blur A/B (alternating seconds, while riding): off %d frames avg %.2f ms, %d over 18 ms | on %d frames avg %.2f ms, %d over 18 ms",
            g_ft[0].n, g_ft[0].n ? g_ft[0].sum / g_ft[0].n : 0.0, g_ft[0].over18, g_ft[1].n, g_ft[1].n ? g_ft[1].sum / g_ft[1].n : 0.0, g_ft[1].over18);
    g_ft[0] = g_ft[1] = FrameStat{};
    g_gpuSum = g_gpuMax = g_cpuSum = g_cpuMax = 0;
    g_gpuN = g_cpuN = g_frames = g_blurFrames = 0;
}

}  // namespace

int RideBlurChosen() { return Chosen(); }

bool RideBlurGuardGrainOff() { return g_step >= 3; }
bool RideBlurGuardCrowd() {
    if (g_step >= 2) return true;
    if (g_step < 1 || Now() - g_rideAt > 45) return false;
    float at[8][3];
    return CameraRiderPositions(at, 8) >= 5;
}
bool RideBlurGuardLite() { return g_step >= 1 || (g_test.on && g_test.blurLite); }

bool RideBlurFrameStart() {
    g_want = false;
    g_frozen = false;
    if (Level() <= 0 || PhotoActive()) {
        g_histN = 0;
        g_havePrevView = false;
        g_lastValid = false;
        return false;
    }
    const bool fe = GameInFrontEnd();
    if (!fe && EngineGamePaused()) {   // paused: the last streaks, if there were any (menus that don't pause, such as race results over the riding, blur live)
        g_frozen = g_want = g_lastValid;
        return g_want;
    }
    g_want = true;   // riding, falling, replays, the front end: the camera's motion
    return true;
}
void RideBlurBeforeUi(IDirect3DDevice9* dev) {
    ++g_frames;
    if (g_test.on && g_test.lagMs > 0) {   // background test (lag=MS): late frames from 40 s to 70 s, for the guard
        const DWORD s = (GetTickCount() - g_test.t0) / 1000;
        if (s >= 40 && s < 70) Sleep(g_test.lagMs);
    }
    {
        const double now = Now(), dt = (now - g_lastCall) * 1000.0;
        static bool inside = false;   // a ride's world, paused or not
        const bool in = !GameInFrontEnd();   // (a fall isn't a new ride)
        if (in && (!inside || dt > 1500) && !g_test.blurAB && !g_test.cost) GuardRideStart();
        inside = in;
        if (g_lastCall > 0 && dt < 100 && PlayerRiding() && !GameInFrontEnd() && !EngineGamePaused() && !PhotoActive() &&
            (Chosen() > 0 || g_cfg.smoothEdges || g_cfg.lighting == Config::Lighting::Better || g_cfg.extraDirt || g_test.blurAB)) {
            if (g_test.on) {
                FrameStat& s = g_ft[g_lastBlur ? 1 : 0];
                s.sum += dt; ++s.n; s.over18 += dt > 18.0;
            }
            if (!g_test.blurAB && !g_test.cost) GuardFrame(dt);
        }
        g_lastCall = now;
        g_lastBlur = g_still = false;
    }
    if (g_test.on) {
        QueriesPoll();
        Report();
    }
    if (Level() <= 0 || PhotoActive()) { g_havePrevView = false; g_lastValid = false; return; }
    if (g_frozen) {
        // paused: the camera stands still; the last streaks over the paused picture. The next moving frame carries on
        // from here (no gap in the smoothing)
        g_prevViewT = CameraGameClock();
        if (!g_want) return;
        GpuTimer* q = QueryBegin(dev);
        const bool ok = PhotoFxRideBlur(dev, g_lastParams, q ? q->m : nullptr);
        if (ok) ++g_blurFrames;
        QueryEnd(q);
        static bool shot = false;   // background test (photo=N): one photo of the paused picture
        if (ok && g_test.on && g_test.photoAt > 0 && !shot) {
            shot = true;
            Log("speed blur: paused photo %s", PhotoFxCapture(dev) ? "taken" : "failed");
        }
        return;
    }
    CamView cv;
    if (!CameraView(cv)) { g_histN = 0; g_havePrevView = false; g_lastValid = false; PhotoFxSceneEnd(dev); return; }   // no camera (split screen: none)
    TrackCamera(cv);
    // the camera of the frame before, for the reprojection; this frame's becomes it
    const double tNow = CameraGameClock();
    const CamView pv = g_prevView;
    const bool havePrev = g_havePrevView;
    const double frameDt = tNow - g_prevViewT;
    g_prevView = cv;
    g_prevViewT = tNow;
    g_havePrevView = true;
    if (!g_want || !havePrev) { g_sValid = false; return; }
    float rider[3];
    const bool haveRider = CameraRiderPos(rider) && g_haveVel;
    // a camera cut (replay angle, respawn, Select): no blur this frame
    const float jump = std::sqrt((cv.pos[0] - pv.pos[0]) * (cv.pos[0] - pv.pos[0]) + (cv.pos[1] - pv.pos[1]) * (cv.pos[1] - pv.pos[1]) +
                                 (cv.pos[2] - pv.pos[2]) * (cv.pos[2] - pv.pos[2]));
    const float turn = cv.fwd[0] * pv.fwd[0] + cv.fwd[1] * pv.fwd[1] + cv.fwd[2] * pv.fwd[2];
    if (frameDt <= 0 || frameDt > 0.1 || jump > 3000.0 * frameDt + 30.0 || turn < 0.906f) { g_sValid = false; g_lastValid = false; return; }   // > 25 degrees
    const double c0 = Now();
    const int level = Level();
    // Exposure time (the same blur at any frame rate): Low 1/120 s (a 180 degree shutter at 60 fps), Medium 1/80,
    // High 1/50. Longest streak (the soft limit's ceiling) 5 / 7.5 / 10 % of the picture height.
    // Speed boost: the camera's travel counts 2 / 2.5 / 3 times (its turning as it is). User 2026-12-21: "the
    // motion blur really isnt that noticeable when i go straight riding and only becomes noticeable when i only
    // turn". True to life, going straight moves the picture little (only near the edges), so racing games
    // exaggerate the speed part; turns already looked right ("okay when i turn the camera with RS").
    // 1.6 (user 2026-12-26: "adjustable motion blur, with current being the max"): 1-10, 10 = that Medium. Exposure
    // time and longest streak go down together, so a lower step is the same picture with shorter streaks.
    const float amount = std::min(level, 10) * 0.1f;
    // with FrameRate at 24 or 30 a film camera's: open for half the time a picture stays up (1/48, 1/60)
    const float shutter = amount * std::max(1 / 80.0f, (float)PerfFrameMs() / 2000), maxLen = 0.11f * amount, boost = 2.5f;
    RideBlurParams p;
    D3DVIEWPORT9 vp{};
    dev->GetViewport(&vp);
    const float aspect = std::max(vp.Height ? (float)vp.Width / vp.Height : 16.0f / 9.0f, 0.1f);
    p.tan[0] = cv.tanX;
    p.tan[1] = cv.tanX / aspect;
    p.scale = 1.0f;   // toPrev below is already the motion during the exposure
    p.prevTan[0] = cv.tanX;
    p.prevTan[1] = cv.tanX / aspect;
    CameraClip(p.nearZ, p.farZ);
    const float* cur[3] = {cv.right, cv.up, cv.fwd};
    const float* prv[3] = {pv.right, pv.up, pv.fwd};
    // this frame's motion: velocity (world) and turn (current view axes, small-angle vector of prev . cur)
    float R[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) R[i][j] = prv[i][0] * cur[j][0] + prv[i][1] * cur[j][1] + prv[i][2] * cur[j][2];
    const float w[3] = {0.5f * (R[2][1] - R[1][2]), 0.5f * (R[0][2] - R[2][0]), 0.5f * (R[1][0] - R[0][1])};
    const float idt = (float)(1.0 / frameDt);
    float vel[3], tw[3];
    for (int k = 0; k < 3; ++k) {
        vel[k] = (cv.pos[k] - pv.pos[k]) * idt;
        tw[k] = (w[0] * cur[0][k] + w[1] * cur[1][k] + w[2] * cur[2][k]) * idt;   // world axis, rad/s
    }
    // ~25 ms (1.5 frames at 60): steadies a landing's shake without the streaks trailing behind the real motion
    const float ka = g_sValid ? 1.0f - std::exp(-(float)frameDt / 0.025f) : 1.0f;
    for (int k = 0; k < 3; ++k) {
        g_sVel[k] += (vel[k] - g_sVel[k]) * ka;
        g_sTurn[k] += (tw[k] - g_sTurn[k]) * ka;
    }
    g_sValid = true;
    // the motion during the exposure, in the current view: the speed boost on the horizontal travel only (the drop
    // and bounce of a landing as they are)
    const float sh = shutter;
    const float d[3] = {g_sVel[0] * sh * boost, g_sVel[1] * sh, g_sVel[2] * sh * boost};
    float tc[3], wc[3];
    for (int j = 0; j < 3; ++j) {
        tc[j] = d[0] * cur[j][0] + d[1] * cur[j][1] + d[2] * cur[j][2];
        wc[j] = (g_sTurn[0] * cur[j][0] + g_sTurn[1] * cur[j][1] + g_sTurn[2] * cur[j][2]) * sh;
    }
    // Standing (a start gate, the heaviest seconds of a race): no pixel moves by half its size, so none of the streaks' passes
    {
        static bool still = false;
        const float go = std::sqrt(tc[0] * tc[0] + tc[1] * tc[1] + tc[2] * tc[2]), spin = std::sqrt(wc[0] * wc[0] + wc[1] * wc[1] + wc[2] * wc[2]);
        const float px = (go / (CameraFirstPerson() ? 40.0f : 90.0f) + spin * 1.5f) * vp.Height / (2 * std::max(p.tan[1], 0.1f));
        still = px < (still ? 0.8f : 0.5f);
        if (still && !(g_test.on && g_test.cost)) { g_still = true; g_lastValid = false; return; }   // (the picture goes out in PhotoFxSceneEnd, as in any frame without streaks)
    }
    // rotation back from the small-angle vector (Rodrigues), then translation = Rs * tc
    float Rs[3][3];
    {
        const float th = std::sqrt(wc[0] * wc[0] + wc[1] * wc[1] + wc[2] * wc[2]);
        const float K[3][3] = {{0, -wc[2], wc[1]}, {wc[2], 0, -wc[0]}, {-wc[1], wc[0], 0}};
        const float s1 = th > 1e-6f ? std::sin(th) / th : 1.0f, s2 = th > 1e-6f ? (1.0f - std::cos(th)) / (th * th) : 0.5f;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                float kk = 0;
                for (int m = 0; m < 3; ++m) kk += K[i][m] * K[m][j];
                Rs[i][j] = (i == j ? 1.0f : 0.0f) + s1 * K[i][j] + s2 * kk;
            }
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) p.toPrev[i][j] = Rs[i][j];
        p.toPrev[i][3] = Rs[i][0] * tc[0] + Rs[i][1] * tc[1] + Rs[i][2] * tc[2];
    }
    // clear ahead: where the camera is going, in the picture; not when it looks elsewhere
    {
        static float at[3] = {0.5f, 0.45f, 0};
        const float n = std::sqrt(tc[0] * tc[0] + tc[1] * tc[1] + tc[2] * tc[2]);
        float want[3] = {0.5f, 0.45f, 0};
        if (haveRider && n > 1e-4f && tc[2] > 0.5f * n) {
            want[0] = std::clamp(0.5f + 0.5f * tc[0] / (tc[2] * p.tan[0]), 0.25f, 0.75f);
            want[1] = std::clamp(0.5f - 0.5f * tc[1] / (tc[2] * p.tan[1]), 0.34f, 0.56f);
            want[2] = 0.72f * std::clamp((tc[2] / n - 0.5f) * 4, 0.0f, 1.0f);
        }
        const float k = 1.0f - std::exp(-(float)frameDt / 0.15f);
        for (int i = 0; i < 3; ++i) p.ahead[i] = at[i] += (want[i] - at[i]) * k;
    }
    // no rider (the front end): no ellipsoid (axes for a 0.01 in one, far away)
    const float centre[3] = {haveRider ? rider[0] : cv.pos[0], haveRider ? rider[1] + 35.0f : cv.pos[1] - 1e6f, haveRider ? rider[2] : cv.pos[2]};
    ToView(cv, centre, true, p.centre);
    if (!haveRider) {
        p.riderRadius = 0;
    } else if (p.centre[2] > 10.0f) {   // the rider on screen: only taps near it check the depth
        p.riderUv[0] = 0.5f + 0.5f * p.centre[0] / (p.centre[2] * p.tan[0]);
        p.riderUv[1] = 0.5f - 0.5f * p.centre[1] / (p.centre[2] * p.tan[1]);
        p.riderRadius = 96.0f * 1.2f / (2.0f * p.centre[2] * p.tan[1]);
    } else {
        p.riderRadius = 4.0f;   // the camera is at the rider (head camera): every tap checks
    }
    // the bike and rider: an ellipsoid along the camera's horizontal travel (96 in), up (88) and across (48): roomy
    // for tricks (photo mode needed more than its 64 / 56 / 34 for stretched-out riders); near the rider the streaks
    // are short anyway
    float h[3] = {g_vel[0], 0, g_vel[2]};
    float hl = std::sqrt(h[0] * h[0] + h[2] * h[2]);
    if (hl < 1e-3f) { h[0] = 1; h[2] = 0; hl = 1; }
    h[0] /= hl; h[2] /= hl;
    const float up[3] = {0, 1, 0}, side[3] = {-h[2], 0, h[0]};
    const float* dirs[3] = {h, up, side};
    const float radii[3] = {haveRider ? 96.0f : 0.01f, haveRider ? 88.0f : 0.01f, haveRider ? 48.0f : 0.01f};
    for (int k = 0; k < 3; ++k) {
        ToView(cv, dirs[k], false, p.axes[k]);
        for (float& a : p.axes[k]) a /= radii[k];
    }
    p.maxLen = maxLen;
    CameraRiderMask(cv, aspect, p.mask);
    p.quality = g_test.on && g_test.blurLite ? 1 : g_quality;
    GpuTimer* q = QueryBegin(dev);
    const bool ok = PhotoFxRideBlur(dev, p, q ? q->m : nullptr);
    QueryEnd(q);
    g_lastParams = p;
    g_lastValid = ok;
    if (ok) { ++g_blurFrames; g_lastBlur = true; }
    const double ms = (Now() - c0) * 1000.0;
    g_cpuSum += ms;
    g_cpuMax = std::max(g_cpuMax, ms);
    ++g_cpuN;
}

// background test: photos of the blurred picture (bshot=N: N and N+2 s in), after the vignette (the finished picture)
void RideBlurTestShot(IDirect3DDevice9* dev) {
    if (g_test.on && g_test.blurShotAt > 0 && (g_lastBlur || g_still || Level() == 0)) {
        static int shots = 0;
        static double lastShot = 0;
        const double t = (GetTickCount() - g_test.t0) / 1000.0;
        if (shots < g_test.blurShots && t >= (shots ? lastShot + (g_test.shadowAB ? 1.0 : g_test.blurGap) : (double)g_test.blurShotAt)) {
            ++shots;
            lastShot = t;
            const float sp = std::sqrt(g_vel[0] * g_vel[0] + g_vel[1] * g_vel[1] + g_vel[2] * g_vel[2]);
            Log("speed blur: photo %d (camera %.0f in/s, level %d, second %lu) %s", shots, sp, Level(), (GetTickCount() / 1000) % 2, PhotoFxCapture(dev) ? "taken" : "failed");
        }
    }
}

void RideBlurDeviceLost() { QueriesRelease(); }
