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
//  * 60 fps: the blur steps aside by itself when the game misses 60 fps because of it (GuardFrame).
#include "ride_blur.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camera.h"
#include "config.h"
#include "terrain.h"
#include "log.h"
#include "photo_engine.h"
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

// the level chosen (ini, menu or test); Level(): what runs, 0 while the 60 fps guard has the blur off
int Chosen() {
    if (g_test.on && g_test.speedBlur >= 0) {
        if (g_test.blurAB) return (GetTickCount() / 1000) % 2 ? g_test.speedBlur : 0;   // background test: on / off by second
        return g_test.speedBlur;
    }
    return std::clamp(g_cfg.speedBlur, 0, 3);
}
int g_step = 0;   // the 60 fps guard (below): 0 all on, 1 fewer taps, 2 + Smooth Edges off, 3 + Speed Blur off
int Level() { return g_step >= 3 ? 0 : Chosen(); }

// The camera's velocity over about the last 0.1 s, from where it was drawn each frame. A jump (a cut, a respawn)
// starts again.
void TrackCamera(const CamView& v) {
    const double t = Now();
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
bool g_lastBlur = false;

// ---- 60 fps guard: one fixed look for every machine, with cheaper steps only as a safety net ----
// User 2026-12-21: "can we optimize it on a way that it removes stutter and achieves constant 60 whenever possible for
// this machine? this will be the baseline for the performance that we want and it remains consistent for the mod so
// lower spec machines like this wont take a hit". Their log (Radeon 610M, 1080p): full (half size, 6 x 4 taps) and
// light (half size, 4 x 3) both missed 60 fps (12-20 % of frames late) and every step back up stuttered; the lightest
// (streaks at a quarter size, 6 x 4) held 60 with no stutters, and its look was "fine". So that is the only quality:
// streaks at about 270 rows (a quarter of 1080p; half size at 720p and below), 6 x 4 taps. The picture never changes
// size. If a machine still misses 60 fps (over 10 % late in two 120-frame windows in a row), the taps drop to 4 x 3 at
// the same size (hardly visible); back to 6 x 4 after 30 s at 60 fps, the wait doubling (to 8 minutes) when that fails
// within a minute. Late = a missed refresh (over 25 ms): frame times jitter 14-19 ms at a steady 60.
// User 2026-12-21: "can we prioritize reaching it to 60fps all the time?" Two more steps on the same rule, for
// scenes where the game itself is near the limit (Everglades: 49-55 fps with the GPU busy 13-16 ms a frame): Smooth
// Edges off, then Speed Blur off; each comes back the same way, one step at a time. Lone stalls (a 50 ms frame every
// few seconds) stay under the 10 % and don't move it; back up after up to 4 late frames in 120 (those stalls).
int g_quality = 0;   // what the blur draws with: 0 all taps, 1 fewer (g_step >= 1)
int g_gN = 0, g_gMiss = 0, g_gBadRun = 0;
double g_gCleanSince = 0, g_gUpWait = 30, g_gUpAt = -1e9, g_gFailAt = -1e9;
bool g_gUpTrying = false;   // a step up in its first minute

const char* StepName(int s) {
    static const char* n[] = {"everything on", "Speed Blur with fewer taps", "fewer taps, Smooth Edges off", "Speed Blur and Smooth Edges off"};
    return n[std::clamp(s, 0, 3)];
}
void GuardFrame(double ms) {
    const double now = Now();
    ++g_gN;
    g_gMiss += ms > 25.0;
    if (g_gN < 120) return;
    const double pct = 100.0 * g_gMiss / g_gN;
    if (g_gMiss <= 4) {
        if (g_gCleanSince == 0) g_gCleanSince = now;
        if (now - g_gFailAt > 300) g_gUpWait = 30;   // 5 minutes without a failed step up: back to the short wait
        if (g_step > 0 && now - g_gCleanSince > g_gUpWait) {
            --g_step;
            g_gCleanSince = now;
            g_gUpAt = now;
            g_gUpTrying = true;
            Log("60 fps guard: back up to %s (%.0f s at 60 fps)", StepName(g_step), g_gUpWait);
        }
    } else {
        g_gCleanSince = 0;
    }
    g_gBadRun = g_gMiss > 12 ? g_gBadRun + 1 : 0;
    if (g_gUpTrying && now - g_gUpAt >= 60) g_gUpTrying = false;
    if (g_gUpTrying && g_gBadRun >= 1) {   // the step up didn't hold: wait longer next time
        g_gUpWait = std::min(g_gUpWait * 2, 480.0);
        g_gUpTrying = false;
        g_gFailAt = now;
        g_step = std::min(g_step + 1, 3);
        g_gBadRun = 0;
        Log("60 fps guard: down to %s again, next try in %.0f s", StepName(g_step), g_gUpWait);
    } else if (g_step < 3 && g_gBadRun >= 2) {
        ++g_step;
        g_gBadRun = 0;
        g_gCleanSince = 0;
        Log("60 fps guard: %s, the game misses 60 fps (%.0f %% of frames late)", StepName(g_step), pct);
    }
    g_quality = g_step >= 1 ? 1 : 0;
    g_gN = g_gMiss = 0;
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

bool RideBlurGuardEdgesOff() { return g_step >= 2; }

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
        if (g_lastCall > 0 && dt < 100 && PlayerRiding() && !GameInFrontEnd() && !EngineGamePaused() && !PhotoActive() &&
            (Chosen() > 0 || g_cfg.smoothEdges || g_test.blurAB)) {
            if (g_test.on) {
                FrameStat& s = g_ft[g_lastBlur ? 1 : 0];
                s.sum += dt; ++s.n; s.over18 += dt > 18.0;
            }
            if (!g_test.blurAB) GuardFrame(dt);
        }
        g_lastCall = now;
        g_lastBlur = false;
    }
    if (g_test.on) {
        QueriesPoll();
        Report();
    }
    if (Level() <= 0 || PhotoActive()) { g_havePrevView = false; g_lastValid = false; return; }
    if (g_frozen) {
        // paused: the camera stands still; the last streaks over the paused picture. The next moving frame carries on
        // from here (no gap in the smoothing)
        g_prevViewT = Now();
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
    const double tNow = Now();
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
    const double c0 = tNow;
    const int level = Level();
    // Exposure time (the same blur at any frame rate): Low 1/120 s (a 180 degree shutter at 60 fps), Medium 1/80,
    // High 1/50. Longest streak (the soft limit's ceiling) 5 / 7.5 / 10 % of the picture height.
    // Speed boost: the camera's travel counts 2 / 2.5 / 3 times (its turning as it is). User 2026-12-21: "the
    // motion blur really isnt that noticeable when i go straight riding and only becomes noticeable when i only
    // turn". True to life, going straight moves the picture little (only near the edges), so racing games
    // exaggerate the speed part; turns already looked right ("okay when i turn the camera with RS").
    const float shutter[4] = {0, 1.0f / 120, 1.0f / 80, 1.0f / 50}, maxLen[4] = {0, 0.07f, 0.11f, 0.15f};
    const float boost[4] = {0, 2.0f, 2.5f, 3.0f};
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
    const float sh = shutter[level];
    const float d[3] = {g_sVel[0] * sh * boost[level], g_sVel[1] * sh, g_sVel[2] * sh * boost[level]};
    float tc[3], wc[3];
    for (int j = 0; j < 3; ++j) {
        tc[j] = d[0] * cur[j][0] + d[1] * cur[j][1] + d[2] * cur[j][2];
        wc[j] = (g_sTurn[0] * cur[j][0] + g_sTurn[1] * cur[j][1] + g_sTurn[2] * cur[j][2]) * sh;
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
    p.maxLen = maxLen[level];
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
    if (g_test.on && g_test.blurShotAt > 0 && g_lastBlur) {
        static int shots = 0;
        static double lastShot = 0;
        const double t = (GetTickCount() - g_test.t0) / 1000.0;
        if (shots < 2 && t >= (shots ? lastShot + (g_test.shadowAB ? 1.0 : 2.0) : (double)g_test.blurShotAt)) {
            ++shots;
            lastShot = t;
            const float sp = std::sqrt(g_vel[0] * g_vel[0] + g_vel[1] * g_vel[1] + g_vel[2] * g_vel[2]);
            Log("speed blur: photo %d (camera %.0f in/s, level %d, second %lu) %s", shots, sp, Level(), (GetTickCount() / 1000) % 2, PhotoFxCapture(dev) ? "taken" : "failed");
        }
    }
}

void RideBlurDeviceLost() { QueriesRelease(); }
