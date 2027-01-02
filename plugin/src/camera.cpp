// Cameras (1.5, user 2026-12-20): photo mode's free camera, the Field of View setting, more ride cameras.
//
// The view camera (THUG Gfx::Camera, 0xB0 bytes): +0x40 old position, +0x50 position (vec4), +0x60 matrix rows
// (+0x60 right, +0x70 up, +0x80 "at" = BACKWARDS: the camera looks along -row2, +0x90 0,0,0,1), +0xA0 horizontal
// field of view (degrees), +0xA4 adjusted fov (widescreen factor; recomputed from +0xA0 by the renderer).
// Found from viewport 0: 0x583900(0) -> CViewport*, +0x18 = Gfx::Camera*. The renderer (0x59C3A0) builds view and
// projection from those fields every frame, so writing them is all a free camera needs. Units are inches, Y up.
//
// Hooks:
//  * 0x59C48B call 0x5BEE80 (frame render-target set-up, first thing of the world render after every update):
//    photo mode's camera is written into the view camera here.
//  * 0x422AFD call 0x574EB0 (main loop: updates + render): photo mode's input tick runs first (outside any script
//    and outside the render, so it may run scripts).
//  * Field of View: the ride camera sets its fov with CCameraComponent::SetHFOV (0x437910, thiscall, ret 4) at
//    0x4C591B (riding) and 0x4C573A (replays); both calls are wrapped to add [Camera] FieldOfView degrees. The chase
//    distance is scaled by 90 / adjusted fov (0x4C5BA5 call 0x437920): wrapped to return the fov without our extra
//    degrees, so a wider view doesn't pull the camera in.
//  * More cameras: Select cycles (cur + 1) % motox_1p_cameras (the count is read at 0x4C4E0E, call 0x413740 =
//    global int); SetCamera (0x4C4B90) wraps the index to the 7 Camera_vals presets (upper clamp at 0x4C4BCC
//    7C 02 -> EB 02 removed) and loads the preset at 0x4C4CEF (call 0x4C4830, thiscall(index), ret 4). Index 0 stays
//    the head camera; 1 and 2 are the game's; 3.. are ours: loaded as preset 1, then distance / height / angle are
//    replaced (component +0x270 zero_dist m, +0x280 max_dist m, +0x284 up_bike_dist inches, +0x28C x_angle,
//    +0x290 whoop_x_angle).
#include "gpu_prof.h"
#include "camera.h"
#include "arms.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <d3d9.h>

#include "brightness.h"
#include "config.h"
#include "log.h"
#include "net_riders.h"
#include "photo_fx.h"
#include "lighting.h"
#include "dirt.h"
#include "ride_blur.h"
#include "photo_mode.h"
#include "terrain.h"
#include "rider_mask.h"
#include "patches.h"
#include "photo_engine.h"
#include "surface.h"
#include "test.h"

namespace {

constexpr float kPi = 3.14159265f;
float CameraMotionAmount() { return g_test.on && g_test.camMotion >= 0 ? g_test.camMotion / 5.0f : g_cfg.cameraMotion / 5.0f; }   // 0 off, 1 as made
bool CameraMotionOn() { return CameraMotionAmount() > 0; }

bool Matches(uintptr_t a, const char* b, size_t n) { return !std::memcmp((void*)a, b, n); }
void Write(uintptr_t a, const void* d, size_t n) {
    DWORD old;
    VirtualProtect((void*)a, n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)a, d, n);
    VirtualProtect((void*)a, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)a, n);
}
void WriteCall(uintptr_t site, void* fn) {
    uint8_t b[5] = {0xE8};
    int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    Write(site, b, 5);
}

// ---- the view camera ----------------------------------------------------------------------------------
uint8_t* ViewCamera() {
    if (*(volatile int*)0x73E6AC != 0) return nullptr;   // split screen: no photo mode
    auto vp = ((uint8_t*(__cdecl*)(int))0x583900)(0);
    return vp ? *(uint8_t**)(vp + 0x18) : nullptr;
}

void PoseToCamera(const CamPose& p, uint8_t* cam) {
    const float cp = std::cos(p.pitch), sp = std::sin(p.pitch), cy = std::cos(p.yaw), sy = std::sin(p.yaw);
    const float f[3] = {-sy * cp, sp, cy * cp};      // forward
    float r[3] = {-cy, 0, -sy};                      // right (horizontal)
    const float b[3] = {-f[0], -f[1], -f[2]};        // row2 = backwards
    float u[3] = {b[1] * r[2] - b[2] * r[1], b[2] * r[0] - b[0] * r[2], b[0] * r[1] - b[1] * r[0]};   // row1 = row2 x row0
    if (p.roll != 0) {
        const float c = std::cos(p.roll), s = std::sin(p.roll);
        float r2[3], u2[3];
        for (int i = 0; i < 3; ++i) { r2[i] = r[i] * c + u[i] * s; u2[i] = u[i] * c - r[i] * s; }
        std::memcpy(r, r2, sizeof r);
        std::memcpy(u, u2, sizeof u);
    }
    float* m = (float*)(cam + 0x60);
    const float rows[4][4] = {{r[0], r[1], r[2], 0}, {u[0], u[1], u[2], 0}, {b[0], b[1], b[2], 0}, {0, 0, 0, 1}};
    std::memcpy(m, rows, sizeof rows);
    float* pos = (float*)(cam + 0x50);
    pos[0] = p.pos[0]; pos[1] = p.pos[1]; pos[2] = p.pos[2]; pos[3] = 1;
    std::memcpy(cam + 0x40, cam + 0x50, 16);   // old position = new: nothing reads a jump as movement
    *(float*)(cam + 0xA0) = p.hfov;
}

CamPose g_override;
bool g_overrideOn = false;
// The game's own camera values while photo mode runs (paused: the game won't write them again until it goes on)
uint8_t* g_savedCam = nullptr;
uint8_t g_saved[0x70];   // +0x40 .. +0xAF
bool g_restorePending = false;
bool g_overrideUndo = false;   // the game isn't paused (photo mode in a network game): it gets its own camera back after every picture, as with MotionApply

void OverrideUndo() {
    if (!g_overrideUndo) return;
    g_overrideUndo = false;
    if (g_savedCam && g_savedCam == ViewCamera()) std::memcpy(g_savedCam + 0x40, g_saved, sizeof g_saved);
    g_savedCam = nullptr;
}

void ApplyOverride() {
    uint8_t* cam = ViewCamera();
    OverrideUndo();
    if (g_restorePending) {
        g_restorePending = false;
        if (g_savedCam && g_savedCam == cam) std::memcpy(cam + 0x40, g_saved, sizeof g_saved);
        g_savedCam = nullptr;
    }
    if (!g_overrideOn || !cam) return;
    if (g_savedCam != cam) {
        g_savedCam = cam;
        std::memcpy(g_saved, cam + 0x40, sizeof g_saved);
    }
    g_overrideUndo = PhotoActive() && !PhotoFrozen();
    PoseToCamera(g_override, cam);
}

// ---- the ride camera moves with the bike ---------------------------------------------------------------------------
// User 2026-12-27: "can we make the camera move slightly with the bike so it looks dynamic and realistically smooth (also for first
// person ...)". On top of the game's camera, only for the picture: written just before the world is drawn, taken back before the game's
// next update (its camera goes on from its own values). Everything goes through springs, nothing jumps:
//  * lean: the horizon tips a little with the bike, more in first person;
//  * landings and whoops: the camera sinks and comes back up, with a small nod;
//  * gas and brakes: it falls back a little and catches up; turns: it swings out and, in first person, looks into the turn;
//  * a slow sway as a hand-held camera has, and a slightly wider view at speed.
struct Spring {   // follows a goal, w how fast (rad/s), z how damped
    float x = 0, v = 0;
    void To(float goal, float w, float z, float dt) {
        for (int i = 0; i < 2; ++i) { const float h = dt * 0.5f; v += ((goal - x) * w * w - 2 * z * w * v) * h; x += v * h; }
    }
};
struct Motion {
    Spring roll, sink, back, out, look, wide;
    float pos[3] = {}, vel[3] = {}, yaw = 0, weight = 0, clock = 0;
    int seen = 0;
} g_motion;
uint8_t* g_motionCam = nullptr;
bool g_arms = false;   // first person with the rider's arms
uint8_t g_motionSaved[0x70], g_motionSet[0x70];

// Taken back as soon as the frame is drawn (before Present), and only where the camera still holds what was written: the game moves its
// camera early in its loop, before 0x422AFD. Taken back there, that move was lost, every frame: at a steady 60 fps the camera stayed
// behind the bike, below that it came after in steps (user 2026-12-27: "the camera doesnt follow").
void MotionUndo() {
    if (g_motionCam && g_motionCam == ViewCamera()) {
        constexpr size_t kPart[4] = {0x00, 0x20, 0x60, 0x64};   // places, matrix, view angle (what comes after it the renderer works out)
        for (int i = 0; i < 3; ++i)
            if (const size_t a = kPart[i], n = kPart[i + 1] - a; !std::memcmp(g_motionCam + 0x40 + a, g_motionSet + a, n))
                std::memcpy(g_motionCam + 0x40 + a, g_motionSaved + a, n);
    }
    g_motionCam = nullptr;
}

void MotionApply() {
    static double was = 0;
    const float dt = std::clamp((float)(CameraGameClock() - was), 0.0f, 0.1f);
    was = CameraGameClock();
    Motion& m = g_motion;
    uint8_t* fe = *(uint8_t**)0x6D2C44;
    const bool paused = fe && fe[0x30];
    if (g_overrideOn || PhotoActive() || (!CameraMotionOn() && !g_arms)) { m = {}; return; }
    uint8_t* cam = ViewCamera();
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    uint8_t* sk = skate ? PlayerRider() : nullptr;
    if (!cam || !sk || GameInFrontEnd() || (!paused && !PlayerRiding())) { m = {}; return; }
    const int index = CameraRideIndex();
    const bool head = index == 0;
    const float* p = (const float*)(sk + 0x40);
    const float* row = (const float*)(sk + 0x60);   // right, up, along
    if (!paused && dt > 0.001f) {
        float v[3], step = 0;
        for (int i = 0; i < 3; ++i) { v[i] = (p[i] - m.pos[i]) / dt; step += (p[i] - m.pos[i]) * (p[i] - m.pos[i]); m.pos[i] = p[i]; }
        if (!m.seen || step > 150.0f * 150.0f) { m = {}; std::copy(p, p + 3, m.pos); m.seen = 1; return; }   // a new ride, or put back on the track
        if (g_test.on) {   // how even the bike's speed looks from picture to picture, by the game's clock and by the time that went by
            static LARGE_INTEGER fq{}, l{};
            static double sum[2] = {}, prev[2] = {};
            static int n = 0;
            if (!fq.QuadPart) QueryPerformanceFrequency(&fq);
            LARGE_INTEGER c;
            QueryPerformanceCounter(&c);
            const double real = (double)(c.QuadPart - l.QuadPart) / fq.QuadPart, d = std::sqrt(step);
            l = c;
            const double sp[2] = {d / dt, d / std::max(real, 0.001)};
            for (int k = 0; k < 2; ++k) { sum[k] += std::fabs(sp[k] - prev[k]); prev[k] = sp[k]; }
            if (++n >= 200) { Log("camera steps: speed jumps %.1f in/s a picture by the game's clock, %.1f by the real one (speed %.0f)", sum[0] / n, sum[1] / n, sp[0]); n = 0; sum[0] = sum[1] = 0; }
        }
        const float f = 1 - std::exp(-dt / 0.045f);
        float a[3];
        if (m.seen < 8) { ++m.seen; std::copy(v, v + 3, m.vel); }
        for (int i = 0; i < 3; ++i) { const float n = m.vel[i] + (v[i] - m.vel[i]) * f; a[i] = (n - m.vel[i]) / dt; m.vel[i] = n; }
        const float speed = std::hypot(m.vel[0], m.vel[2]), fast = std::min(speed / 1000.0f, 1.0f);
        m.weight += (1 - m.weight) * (1 - std::exp(-dt / 0.4f));
        m.clock += dt * (0.6f + 0.8f * fast);
        // the way it goes, how fast that turns, and the pushes along and across it (in/s2, a good bike does about 390)
        const float yaw = std::atan2(m.vel[0], m.vel[2]);
        float turn = speed > 90 ? std::remainder(yaw - m.yaw, 2 * kPi) / dt : 0;
        m.yaw = yaw;
        turn = std::clamp(turn, -4.0f, 4.0f);
        const float along = speed > 40 ? (a[0] * m.vel[0] + a[2] * m.vel[2]) / speed : 0;
        const float lean = std::clamp(std::asin(std::clamp(row[1], -1.0f, 1.0f)), -0.7f, 0.7f) * std::clamp(row[5] * 2, 0.0f, 1.0f);   // upside down: no lean
        m.roll.To(lean * (head ? 0.34f : 0.13f), head ? 9.0f : 5.5f, 0.85f, dt);
        // the sink: a mass on a spring under the camera, pushed by the bike's own ups and downs
        const float push = std::clamp(-a[1], -5000.0f, 5000.0f) * (head ? 0.20f : 0.36f), sw = head ? 15.0f : 11.0f;
        for (int i = 0; i < 2; ++i) { const float h = dt * 0.5f; m.sink.v += (push - sw * sw * m.sink.x - 2 * 0.48f * sw * m.sink.v) * h; m.sink.x += m.sink.v * h; }
        m.sink.x = std::clamp(m.sink.x, -9.0f, 7.0f);
        m.back.To(std::clamp(along, -700.0f, 500.0f) * (head ? 0.0045f : 0.022f), 5.0f, 0.9f, dt);
        m.out.To(std::clamp(turn * speed, -700.0f, 700.0f) * (head ? 0.0025f : 0.012f), 4.5f, 0.9f, dt);
        m.look.To(std::clamp(turn, -1.4f, 1.4f) * (head ? 0.075f : 0.022f), 5.0f, 1.0f, dt);
        m.wide.To(3.5f * fast * fast, 2.0f, 1.0f, dt);
    }
    if (!m.seen) return;
    std::memcpy(g_motionSaved, cam + 0x40, sizeof g_motionSaved);
    g_motionCam = cam;
    const float w = m.weight * CameraMotionAmount(), t = m.clock * 2 * kPi, sway = head ? 0.7f : 1.0f;
    float* pos = (float*)(cam + 0x50);
    float *r = (float*)(cam + 0x60), *u = (float*)(cam + 0x70), *b = (float*)(cam + 0x80);
    const float x = (m.out.x + 0.5f * sway * std::sin(t * 0.31f)) * w, y = (m.sink.x + 0.35f * sway * std::sin(t * 0.47f + 1.0f)) * w, z = m.back.x * w;
    const float cd[3] = {pos[0] - p[0], pos[1] - p[1], pos[2] - p[2]};   // the camera on the bike: across, up, along
    const float onBike[3] = {cd[0] * row[0] + cd[1] * row[1] + cd[2] * row[2], cd[0] * row[4] + cd[1] * row[5] + cd[2] * row[6], cd[0] * row[8] + cd[1] * row[9] + cd[2] * row[10]};
    for (int i = 0; i < 3; ++i) pos[i] += r[i] * x + b[i] * z;
    // the game's head camera is fixed 8 in behind the bike's middle, behind the shoulders of a rider who leans into it: forward to his eyes
    if (head && g_arms) { const float to = std::max(g_test.on && g_test.eyes ? (float)g_test.eyes : -20.0f, onBike[2]) - onBike[2]; for (int i = 0; i < 3; ++i) pos[i] += row[8 + i] * to; }
    pos[1] += y;
    auto turnBy = [](float* p1, float* p2, float ang) {   // p1 towards p2
        const float c = std::cos(ang), s = std::sin(ang);
        for (int i = 0; i < 3; ++i) { const float q = p1[i] * c + p2[i] * s; p2[i] = p2[i] * c - p1[i] * s; p1[i] = q; }
    };
    const float deg = kPi / 180;
    turnBy(b, r, (m.look.x + 0.16f * sway * deg * std::sin(t * 0.23f + 2.0f)) * w);                                 // yaw
    turnBy(b, u, (-m.sink.x * (head ? 0.22f : 0.10f) * deg + 0.12f * sway * deg * std::sin(t * 0.37f)) * w);        // pitch
    turnBy(r, u, m.roll.x * w);                                                                                    // roll
    *(float*)(cam + 0xA0) += m.wide.x * w;
    std::memcpy(g_motionSet, cam + 0x40, sizeof g_motionSet);
    if (g_test.on) {
        static DWORD told = 0;
        if (GetTickCount() - told > (head ? 400u : 1000u)) {
            told = GetTickCount();
            Log("camera follows: game's own camera %.0f in away, bike %.1f deg beside the middle", std::sqrt(cd[0] * cd[0] + cd[1] * cd[1] + cd[2] * cd[2]), std::atan2(-(cd[0] * ((float*)(g_motionSaved + 0x20))[0] + cd[2] * ((float*)(g_motionSaved + 0x20))[2]), cd[0] * ((float*)(g_motionSaved + 0x40))[0] + cd[2] * ((float*)(g_motionSaved + 0x40))[2]) / deg);
            Log("camera test: roll %.2f deg, sink %.2f in, back %.2f, out %.2f, look %.2f deg, wider %.2f, weight %.2f, view %d; on the bike %.1f %.1f %.1f, looks along it %.2f, view angle %.1f", m.roll.x / deg, m.sink.x, m.back.x, m.out.x, m.look.x / deg, m.wide.x, m.weight, index, onBike[0], onBike[1], onBike[2], -(b[0] * row[8] + b[1] * row[9] + b[2] * row[10]), *(float*)(cam + 0xA0));
        }
    }
}

// On the bike the game's head camera sits still on it (0, 55, -8 in); when the rider is thrown off it goes its own way. Looked at when
// the frame is drawn: before that one of the two may be a step further than the other.
bool g_onBike = false;
void LookOnBike() {
    uint8_t* cam = ViewCamera();
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    uint8_t* sk = skate ? PlayerRider() : nullptr;
    static int off = 0;
    if (!cam || !sk) { g_onBike = false; return; }
    const float *p = (const float*)(sk + 0x40), *row = (const float*)(sk + 0x60), *c = (const float*)(cam + 0x50);
    const float d[3] = {c[0] - p[0], c[1] - p[1], c[2] - p[2]};
    const float x = d[0] * row[0] + d[1] * row[1] + d[2] * row[2], y = d[0] * row[4] + d[1] * row[5] + d[2] * row[6], z = d[0] * row[8] + d[1] * row[9] + d[2] * row[10];
    const bool on = std::fabs(x) < 4 && y > 42 && y < 70 && z > -20 && z < 6;
    off = on ? 0 : x * x + y * y + z * z > 120 * 120 ? 5 : off + 1;   // another camera altogether (a race's intro): at once, or he was seen without a head
    g_onBike = on || (g_onBike && off < 5);   // a frame or two of the camera being late are nothing
}

// First person (user 2026-12-27: "where the hand is missing"): the game hides the whole rider for the head camera. His arms and hands
// come back; head, helmet and goggles stay off, and what is right at the camera is cut away (rider_mask.cpp).
void FirstPersonArms() {
    if (PhotoActive()) return;
    static DWORD at = 0;
    const bool head = PlayerRiding() && !GameInFrontEnd() && CameraRideIndex() == 0;
    const bool on = head && g_onBike;
    const DWORD t = GetTickCount();
    if (on != g_arms) at = t + (on ? 60 : 0);
    if (g_test.on && on != g_arms) Log("camera test: first-person arms %s (view %d)", on ? "on" : "off", CameraRideIndex());
    if (!on && g_arms && head) EngineRunScript("mtxe_first_person_no_arms");
    g_arms = on;
    // a respawn hides him anew: again as soon as his gloves are no longer drawn
    static DWORD ran = 0;
    if (on && (t >= at || (t - ran > 200 && t - ArmsSeenAt() > 120 && t - ArmsSeenAt() < 60000))) { at = t + 3000; ran = t; EngineRunScript("mtxe_first_person_arms"); }
}

double g_gameClock = 0;
ULONGLONG g_worldAt = 0;   // the last world render (GetTickCount64)

// background test: how unevenly the bike sits in the picture from frame to frame (change of its movement there), and the view turns
void TestSmooth() {
    static float last[2][5] = {}, move[2][5] = {};
    static double sum[2][2] = {};
    static int n = 0;
    uint8_t* cam = ViewCamera();
    float r[3];
    if (!cam || !CameraRiderPos(r) || !PlayerRiding()) return;
    const uint8_t* from[2] = {cam + 0x40, g_motionCam ? g_motionSaved : cam + 0x40};   // as drawn, and the game's own
    for (int k = 0; k < 2; ++k) {
        const float *p = (const float*)(from[k] + 0x10), *m = (const float*)(from[k] + 0x20);
        const float d[3] = {r[0] - p[0], r[1] - p[1], r[2] - p[2]};
        float now[5];
        for (int i = 0; i < 3; ++i) now[i] = d[0] * m[i * 4] + d[1] * m[i * 4 + 1] + d[2] * m[i * 4 + 2];
        now[3] = std::atan2(m[8], m[10]); now[4] = std::asin(std::clamp(m[9], -1.0f, 1.0f));
        double s[2] = {};
        for (int i = 0; i < 5; ++i) {
            float mv = now[i] - last[k][i];
            if (i == 3) mv = std::remainder(mv, 2 * kPi);
            s[i > 2] += std::pow(mv - move[k][i], 2);
            move[k][i] = mv; last[k][i] = now[i];
        }
        if (s[0] < 900) { sum[k][0] += std::sqrt(s[0]); sum[k][1] += std::sqrt(s[1]) * 180 / kPi; }
    }
    if (++n >= 180) {
        Log("camera even: bike in the picture %.3f in, turning %.4f deg a frame; the game's own camera %.3f in, %.4f deg", sum[0][0] / n, sum[0][1] / n, sum[1][0] / n, sum[1][1] / n);
        n = 0; sum[0][0] = sum[0][1] = sum[1][0] = sum[1][1] = 0;
    }
}

CamView g_drawn;
bool g_drawnOk = false;
void __cdecl FrameSetupHook() {   // 0x59C48B: world render starts
    g_worldAt = GetTickCount64();
    SurfaceFrame();
    if (g_test.on && g_test.cost) LightingCostFrame();
    LookOnBike();
    PhotoFollow();
    ApplyOverride();
    MotionApply();
    g_drawnOk = CameraView(g_drawn);
    if (g_test.on) TestSmooth();
    ((void(__cdecl*)())0x5BEE80)();
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    if (!dev || *(volatile uint8_t*)0x7656E4) return;   // device lost
    ProfMark(dev, "before the world (shadow)");
    if (PhotoActive()) {
        PhotoFxDepthBegin(dev);   // readable depth for the filters
        RiderMaskWorldBegin(dev);   // the riders' draws mark the stencil (Motion Blur keeps them out)
    } else if (const bool blur = RideBlurFrameStart(); blur || LightingOn() || DirtOn()) {
        PhotoFxDepthBegin(dev);   // Speed Blur, Realistic Lighting: readable depth, and the world drawn into a texture
        PhotoFxSceneBegin(dev);
        RiderMaskWorldBegin(dev);   // the riders' draws mark the stencil (kept sharp)
    } else {
        if (g_cfg.lighting == Config::Lighting::PS2) PhotoFxDepthBegin(dev);
        if (PhotoFxSmoothEdges() || GameExposure() != 1.0f || GameContrast() > 0) PhotoFxSceneBegin(dev);
    }
    SurfacePS2Bias(dev, true);
}

// Where the rider was over the last frames before the game paused (the bike's speed and direction for the motion
// blur; paused, the game keeps no velocity we know of).
struct RiderSample { double t; float p[3]; };
RiderSample g_hist[32];
int g_histN = 0, g_histHead = 0;

void TrackRider() {
    uint8_t* fe = *(uint8_t**)0x6D2C44;
    if (fe && fe[0x30]) return;   // paused: keep the samples from before
    float p[3];
    if (!CameraRiderPos(p)) { g_histN = 0; return; }
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    g_histHead = (g_histHead + 1) % 32;
    g_hist[g_histHead] = {(double)c.QuadPart / f.QuadPart, {p[0], p[1], p[2]}};
    g_histN = std::min(g_histN + 1, 32);
}

void __cdecl MainLoopHook() {     // 0x422AFD: before updates + render
    MotionUndo();
    g_gameClock += std::clamp(*(volatile float*)0x7353F0 * *(volatile float*)0x65EC14, 0.0f, 4.0f) / 60.0f;   // this step's length, as the game takes it
    TrackRider();
    FirstPersonArms();
    PhotoTick();
    ((void(__cdecl*)())0x574EB0)();
}

// ---- Field of View ------------------------------------------------------------------------------------
// Last fov set per camera component (player 1 and 2): what the game wanted and what we set.
struct FovSet { void* comp; float game, set; };
FovSet g_fov[2] = {};

void __fastcall SetHFovHook(void* comp, void* /*edx*/, float h) {
    const float add = (float)std::clamp(g_cfg.fovOffset, -10, 30);
    const float set = std::clamp(h + add, 20.0f, 160.0f);
    FovSet* slot = g_fov[0].comp == comp || !g_fov[0].comp ? &g_fov[0] : &g_fov[1];
    *slot = {comp, h, set};
    ((void(__thiscall*)(void*, float))0x437910)(comp, set);
}

float __fastcall AdjustedFovHook(void* comp, void* /*edx*/) {
    float adj = ((float(__thiscall*)(void*))0x437920)(comp);
    for (auto& s : g_fov) {
        if (s.comp != comp || s.set == s.game || adj <= 0) continue;
        // adj = 2 atan(tan(set / 2) k): the same k with the game's own fov
        const float k = std::tan(adj * kPi / 360.0f) / std::tan(s.set * kPi / 360.0f);
        return 2.0f * std::atan(std::tan(s.game * kPi / 360.0f) * k) * 180.0f / kPi;
    }
    return adj;
}

// ---- more ride cameras ----------------------------------------------------------------------------------
struct Preset { const char* name; float zero, max, up, xAngle, whoop; };
// Ours, after the game's head (0), chase (1) and far chase (2). Preset 1 for comparison: zero 3.26 m, max 5.4 m,
// up 0.5 m, x_angle 0.275, whoop 0.15.
const Preset kExtra[] = {
    {"close", 2.3f, 3.9f, 0.45f, 0.22f, 0.12f},
    {"far", 4.8f, 7.0f, 0.65f, 0.30f, 0.18f},
    {"very far", 7.0f, 9.5f, 0.85f, 0.32f, 0.20f},
    {"high", 4.4f, 6.2f, 1.50f, 0.58f, 0.42f},
    {"low", 2.9f, 4.6f, 0.22f, 0.04f, 0.0f},
};
constexpr int kGameCams = 3, kExtraCount = (int)(sizeof kExtra / sizeof kExtra[0]);

int __cdecl CameraCountHook(uint32_t name, int def) {   // 0x4C4E0E: GetInteger(motox_1p_cameras)
    int n = ((int(__cdecl*)(uint32_t, int))0x413740)(name, def);
    return g_cfg.extraCameras && n == kGameCams ? kGameCams + kExtraCount : n;
}

void __fastcall LoadPresetHook(uint8_t* comp, void* /*edx*/, int idx) {   // 0x4C4CEF
    using Load_t = void(__thiscall*)(void*, int);
    if (idx < kGameCams) { ((Load_t)0x4C4830)(comp, idx); return; }
    ((Load_t)0x4C4830)(comp, 1);
    if (idx - kGameCams >= kExtraCount) return;   // more than we have (a saved index): the normal chase camera
    const Preset& p = kExtra[idx - kGameCams];
    *(float*)(comp + 0x270) = p.zero;
    *(float*)(comp + 0x280) = p.max;
    *(float*)(comp + 0x284) = p.up * 39.4f;
    *(float*)(comp + 0x28C) = p.xAngle;
    *(float*)(comp + 0x290) = p.whoop;
    Log("camera: %s chase camera (%d)", p.name, idx);
}

}  // namespace

void InstallCamera() {
    int ok = 0, want = 0;
    auto call = [&](uintptr_t site, const char* bytes, void* fn) {
        ++want;
        if (Matches(site, bytes, 5)) { WriteCall(site, fn); ++ok; return true; }
        Log("camera: bytes at %08X differ, that part is off", (unsigned)site);
        return false;
    };
    call(0x59C48B, "\xE8\xF0\x29\x02\x00", (void*)&FrameSetupHook);
    call(0x422AFD, "\xE8\xAE\x23\x15\x00", (void*)&MainLoopHook);
    call(0x4C591B, "\xE8\xF0\x1F\xF7\xFF", (void*)&SetHFovHook);
    call(0x4C573A, "\xE8\xD1\x21\xF7\xFF", (void*)&SetHFovHook);
    call(0x4C5BA5, "\xE8\x76\x1D\xF7\xFF", (void*)&AdjustedFovHook);
    // more cameras: all three or none
    ++want;
    if (Matches(0x4C4E0E, "\xE8\x2D\xE9\xF4\xFF", 5) && Matches(0x4C4CEF, "\xE8\x3C\xFB\xFF\xFF", 5) &&
        Matches(0x4C4BCC, "\x7C\x02", 2)) {
        WriteCall(0x4C4E0E, (void*)&CameraCountHook);
        WriteCall(0x4C4CEF, (void*)&LoadPresetHook);
        Write(0x4C4BCC, "\xEB\x02", 2);
        ++ok;
    } else {
        Log("camera: preset code differs, no extra cameras");
    }
    Log("camera hooks: %d/%d (field of view %+d, extra cameras %s)", ok, want, g_cfg.fovOffset, g_cfg.extraCameras ? "on" : "off");
}

bool CameraRead(CamPose& out) {
    uint8_t* cam = ViewCamera();
    if (!cam) return false;
    const float* p = (const float*)(cam + 0x50);
    const float* b = (const float*)(cam + 0x80);
    const float f[3] = {-b[0], -b[1], -b[2]};
    out.pos[0] = p[0]; out.pos[1] = p[1]; out.pos[2] = p[2];
    out.pitch = std::asin(std::clamp(f[1], -1.0f, 1.0f));
    out.yaw = std::atan2(-f[0], f[2]);
    out.roll = 0;
    out.hfov = *(const float*)(cam + 0xA0);
    if (!(out.hfov > 5 && out.hfov < 170)) out.hfov = 80;
    return std::isfinite(out.pos[0]) && std::isfinite(out.yaw);
}

void CameraSetOverride(const CamPose* pose) {
    if (pose) {
        g_override = *pose;
        g_overrideOn = true;
    } else if (g_overrideOn) {
        g_overrideOn = false;
        g_restorePending = true;
    }
}

void CameraBasis(const CamPose& p, float fwd[3], float right[3]) {
    const float cy = std::cos(p.yaw), sy = std::sin(p.yaw);
    fwd[0] = -sy; fwd[1] = 0; fwd[2] = cy;
    right[0] = -cy; right[1] = 0; right[2] = -sy;
}

bool CameraRiderPos(float out[3]) {
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    uint8_t* sk = skate ? PlayerRider() : nullptr;
    if (!sk) return false;
    const float* p = (const float*)(sk + 0x40);   // composite object position
    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
    out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
    return true;
}

bool CameraClip(float& nearZ, float& farZ) {
    nearZ = 2.0f;
    farZ = *(const float*)0x76568C;
    return farZ > nearZ;
}

bool CameraProject(const float w[3], float aspect, float& u, float& v) {
    uint8_t* cam = ViewCamera();
    if (!cam || aspect <= 0) return false;
    const float* p = (const float*)(cam + 0x50);
    const float* r = (const float*)(cam + 0x60);
    const float* up = (const float*)(cam + 0x70);
    const float* b = (const float*)(cam + 0x80);
    const float d[3] = {w[0] - p[0], w[1] - p[1], w[2] - p[2]};
    const float x = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
    const float y = d[0] * up[0] + d[1] * up[1] + d[2] * up[2];
    const float z = -(d[0] * b[0] + d[1] * b[1] + d[2] * b[2]);
    if (z < 1.0f) return false;
    float adj = *(const float*)(cam + 0xA4);
    if (!(adj > 5 && adj < 175)) adj = *(const float*)(cam + 0xA0);
    const float t = std::tan(adj * kPi / 360.0f);
    u = 0.5f + 0.5f * x / (z * t);
    v = 0.5f - 0.5f * y * aspect / (z * t);
    return u > -0.5f && u < 1.5f && v > -0.5f && v < 1.5f;
}

bool CameraRiderVelocity(float v[3]) {
    if (g_histN < 3) return false;
    const RiderSample& a = g_hist[g_histHead];
    // the sample about 0.1 s before the newest (at least 2 frames back)
    for (int i = 2; i < g_histN; ++i) {
        const RiderSample& b = g_hist[(g_histHead - i + 32) % 32];
        const double dt = a.t - b.t;
        if (dt < 0.08 && i < g_histN - 1) continue;
        if (dt <= 0.005 || dt > 0.5) return false;
        for (int k = 0; k < 3; ++k) v[k] = (float)((a.p[k] - b.p[k]) / dt);
        const float s = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return s < 3000.0f;   // faster than ~76 m/s: a respawn / teleport, not riding
    }
    return false;
}

// Player 1's bike physics object ([[skater+0x34C]+0x558], vtable 0x61D240) and the other riders: the race manager
// [skate_mod+0x4B0] lists the riders' bike physics objects at +0x2C (count +0xC, see discord.cpp / 0x4ECCC0); a
// bike's rider is [bp+0x170], position +0x40. Air counter bp+0xA28 > 0 = in the air (terrain.cpp).
static uint8_t* PlayerBike(uint8_t* sk) {
    uint8_t* sub = *(uint8_t**)(sk + 0x34C);
    uint8_t* bp = sub ? *(uint8_t**)(sub + 0x558) : nullptr;
    return bp && *(uint32_t*)bp == 0x61D240 ? bp : nullptr;
}

// A rider from that list, or null. After a level change the list can still hold a bike that is gone, its memory given back
// (2026-12-26: a freestyle ride after the menu demo, every frame): looked up first, so that one entry is passed over and the
// riders behind it still count.
static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!p || !VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return (const uint8_t*)p + n <= (const uint8_t*)m.BaseAddress + m.RegionSize;
}
// Windows is asked only four times a second for each bike: every look at the riders asked three times, and in a race with eight of them that took 3.5 ms
// a frame (2026-12-29). Game thread only.
static bool StillThere(uint8_t* bike, uint8_t* rider) {   // a bike that went in between: only it is passed over, not those behind it
    __try {
        return *(volatile uint32_t*)bike == 0x61D240 && *(uint8_t* volatile*)(bike + 0x170) == rider && std::isfinite(*(volatile float*)(rider + 0x40) + *(volatile float*)(rider + 0x48));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static uint8_t* ListedRider(uint8_t* bike) {
    struct Known { uint8_t *bike, *rider; DWORD at; bool ok; };
    static Known known[16] = {};
    static int next = 0;
    if (!bike) return nullptr;
    const DWORD now = GetTickCount();
    Known* k = nullptr;
    for (Known& q : known) if (q.bike == bike) { k = &q; break; }
    if (k && now - k->at < (k->ok ? 250u : 50u) && !TestOld(kOldRiders)) {   // (a "no" not so long: a new bike)
        if (!k->ok) return nullptr;
        if (StillThere(bike, k->rider)) return k->rider;
    }
    if (!k) { k = &known[next]; next = (next + 1) % 16; }
    *k = {bike, nullptr, now, false};
    if (!Readable(bike, 0xA2C) || *(uint32_t*)bike != 0x61D240) return nullptr;
    uint8_t* r = *(uint8_t**)(bike + 0x170);
    if (!Readable(r, 0x4C)) return nullptr;
    k->rider = r;
    k->ok = true;
    return r;
}

// Everybody but player 1: from the race's list, in a network game from the game's own list of riders ([0x6D2C28]+0xAC: rider +4, next +0xC), because the
// host's race doesn't know the others while they are in the lobby (2026-12-29). A rider ridden elsewhere has its bike at [[rider+0x348]+0x23C].
int CameraOtherRiders(ListedBike* out, int max) {
    int n = 0;
    __try {
        uint8_t* skate = *(uint8_t**)0x6D2C28;
        uint8_t* sk = skate ? PlayerRider() : nullptr;
        if (!sk) return 0;
        if (NetGame()) {
            uint8_t* node = *(uint8_t**)(skate + 0xAC);
            for (int i = 0; node && i < 16 && n < max; ++i, node = *(uint8_t**)(node + 0xC)) {
                uint8_t* r = *(uint8_t**)(node + 4);
                if (r == (uint8_t*)-1) break;
                if (!r || r == sk || *(uint32_t*)r != 0x61E720) continue;
                uint8_t* part = *(uint8_t**)(r + (r[0x288] ? 0x34C : 0x348));
                uint8_t* b = part ? *(uint8_t**)(part + (r[0x288] ? 0x558 : 0x23C)) : nullptr;
                if (b && ListedRider(b) == r) out[n++] = {b, r};
            }
            return n;
        }
        uint8_t* rm = *(uint8_t**)(skate + 0x4B0);
        const int cnt = rm ? *(int*)(rm + 0xC) : 0;
        if (cnt < 2 || cnt > 16) return 0;
        for (int i = 0; i < cnt && n < max; ++i) {
            uint8_t* b = *(uint8_t**)(rm + 0x2C + 4 * i);
            uint8_t* r = ListedRider(b);
            if (r && r != sk) out[n++] = {b, r};
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

int CameraRiderObjects(void** out, int max) {
    float me[3];
    if (max < 1 || !CameraRiderPos(me)) return 0;
    int n = 0;
    __try {
        uint8_t* skate = *(uint8_t**)0x6D2C28;
        uint8_t* sk = PlayerRider();
        if (!sk) return 0;
        out[n++] = sk;
        ListedBike o[16];
        const int cnt = CameraOtherRiders(o, 16);
        for (int i = 0; i < cnt && n < max; ++i) out[n++] = o[i].rider;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

int CameraOthers(OtherRider* out, int max) {
    int n = 0;
    __try {
        ListedBike o[16];
        const int cnt = CameraOtherRiders(o, 16);
        for (int i = 0; i < cnt && n < max; ++i) {
            uint8_t *b = o[i].bike, *r = o[i].rider;
            if (uint8_t* own = NetBikeOf(r)) b = own;   // ridden elsewhere: nothing is known of its wheels but what net_riders.cpp finds out
            const float* p = (const float*)(r + 0x40);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
            const uint8_t* w = b + 0x174;   // the rear wheel (terrain.cpp)
            const int t = w[0x120] ? *(const uint16_t*)(w + 0xF2) : 0;
            const float* g = (const float*)(w + 0x100);
            out[n++] = {b, {p[0], p[1], p[2]}, *(int*)(b + 0xA28) > 0, t > 0 && t < 64 ? t : 22, {g[0], g[1], g[2]}};
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

int CameraRiderPositions(float (*out)[3], int max) {
    if (max < 1) return 0;
    float me[3];
    if (!CameraRiderPos(me)) return 0;
    out[0][0] = me[0]; out[0][1] = me[1]; out[0][2] = me[2];
    int n = 1;
    __try {
        ListedBike o[16];
        const int cnt = CameraOtherRiders(o, 16);
        for (int i = 0; i < cnt && n < max; ++i) {
            uint8_t* r = o[i].rider;
            const float* p = (const float*)(r + 0x40);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
            out[n][0] = p[0]; out[n][1] = p[1]; out[n][2] = p[2];
            ++n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}
void CameraRiderMask(const CamView& cv, float aspect, RiderMask& m) {
    std::memset(&m, 0, sizeof m);
    m.ground[0] = cv.right[1];
    m.ground[1] = cv.up[1];
    m.ground[2] = cv.fwd[1];
    m.ground[3] = 1e6f;
    float me[3];
    if (!CameraRiderPos(me)) return;
    const float tanY = cv.tanX / std::max(aspect, 0.1f);
    __try {
        uint8_t* skate = *(uint8_t**)0x6D2C28;
        uint8_t* sk = PlayerRider();
        uint8_t* bp = PlayerBike(sk);
        const bool air = bp ? *(int*)(bp + 0xA28) > 0 : MsSinceAirborne() < 300;
        // The cut: a plane 3 in above the bike's origin (its wheels' ground), fading in over 5 in, so the ground
        // itself fully blurs. Tilted with the slope (user 2026-12-21 screenshot, uphill: the ground ahead rose into
        // the rider's ellipsoid and stayed sharp): on the ground the bike travels along it, so the ground's up is
        // world up with the travel direction's part taken out (smoothed; up to 40 degrees).
        static float prev[3] = {}, slopeUp[3] = {0, 1, 0};
        static DWORD prevT = 0;
        const DWORD tick = GetTickCount();
        const float dt = (tick - prevT) / 1000.0f;
        if (!air && prevT && dt > 0.005f && dt < 0.2f) {
            float v[3] = {me[0] - prev[0], me[1] - prev[1], me[2] - prev[2]};
            const float vl = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (vl > 60.0f * dt && !(g_test.on && g_test.flatCut)) {   // moving (over 60 in/s); stopped (photo mode: paused) keeps the last slope
                float n[3];
                for (float& x : v) x /= vl;
                const float s = std::clamp(v[1], -0.643f, 0.643f);   // sin 40 degrees
                n[0] = -v[0] * s; n[1] = 1.0f - v[1] * s; n[2] = -v[2] * s;
                const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (float& x : n) x /= nl;
                const float a = std::min(1.0f, dt / 0.15f);
                for (int i = 0; i < 3; ++i) slopeUp[i] += (n[i] - slopeUp[i]) * a;
                const float sl = std::sqrt(slopeUp[0] * slopeUp[0] + slopeUp[1] * slopeUp[1] + slopeUp[2] * slopeUp[2]);
                for (float& x : slopeUp) x /= sl;
            }
        } else if (air) {
            slopeUp[0] = slopeUp[2] = 0; slopeUp[1] = 1;
        }
        std::memcpy(prev, me, sizeof prev);
        prevT = tick;
        if (!air) {
            const float* u = slopeUp;
            m.ground[0] = u[0] * cv.right[0] + u[1] * cv.right[1] + u[2] * cv.right[2];
            m.ground[1] = u[0] * cv.up[0] + u[1] * cv.up[1] + u[2] * cv.up[2];
            m.ground[2] = u[0] * cv.fwd[0] + u[1] * cv.fwd[1] + u[2] * cv.fwd[2];
            const float cut[3] = {me[0] + u[0] * 3.0f - cv.pos[0], me[1] + u[1] * 3.0f - cv.pos[1], me[2] + u[2] * 3.0f - cv.pos[2]};
            m.ground[3] = -(u[0] * cut[0] + u[1] * cut[1] + u[2] * cut[2]);
        }
        ListedBike o[16];
        const int n = CameraOtherRiders(o, 16);
        struct Cand { float pos[3], dist; } cand[16];
        int k = 0;
        for (int i = 0; i < n; ++i) {
            uint8_t* r = o[i].rider;
            const float* p = (const float*)(r + 0x40);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
            const float dx = p[0] - me[0], dy = p[1] - me[1], dz = p[2] - me[2];
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > 1200.0f) continue;
            cand[k++] = {{p[0], p[1], p[2]}, dist};
        }
        std::sort(cand, cand + k, [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
        for (int i = 0; i < std::min(k, 4); ++i) {
            const float w[3] = {cand[i].pos[0], cand[i].pos[1] + 38.0f, cand[i].pos[2]};
            const float d[3] = {w[0] - cv.pos[0], w[1] - cv.pos[1], w[2] - cv.pos[2]};
            float* o = m.other[i];
            o[0] = d[0] * cv.right[0] + d[1] * cv.right[1] + d[2] * cv.right[2];
            o[1] = d[0] * cv.up[0] + d[1] * cv.up[1] + d[2] * cv.up[2];
            o[2] = d[0] * cv.fwd[0] + d[1] * cv.fwd[1] + d[2] * cv.fwd[2];
            float t = std::clamp((cand[i].dist - 500.0f) / 700.0f, 0.0f, 1.0f);
            o[3] = 1.0f - t * t * (3 - 2 * t);
            float* u = m.otherUv[i];
            // outside the picture (a 50 in sphere round its middle wholly beyond one side of the view, or behind the
            // camera): no circle (user 2026-12-21, mid-race frame drops: a rider beside or behind the camera counted
            // as covering the whole picture, so the rider mask ran over all of it every frame)
            const float R = 50.0f, nx = std::sqrt(1.0f + cv.tanX * cv.tanX), ny = std::sqrt(1.0f + tanY * tanY);
            const bool outside = o[2] < -R || (std::fabs(o[0]) - o[2] * cv.tanX) / nx > R || (std::fabs(o[1]) - o[2] * tanY) / ny > R;
            if (outside) {
                u[2] = 0.0f;
            } else if (o[2] > 10.0f) {
                u[0] = 0.5f + 0.5f * o[0] / (o[2] * cv.tanX);
                u[1] = 0.5f - 0.5f * o[1] / (o[2] * tanY);
                u[2] = 80.0f * 1.3f / (2.0f * o[2] * tanY);
            } else {
                u[2] = 4.0f;   // at the camera and partly in view: every tap checks
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool CameraView(CamView& out) {
    uint8_t* cam = ViewCamera();
    if (!cam) return false;
    std::memcpy(out.pos, cam + 0x50, 12);
    std::memcpy(out.right, cam + 0x60, 12);
    std::memcpy(out.up, cam + 0x70, 12);
    const float* b = (const float*)(cam + 0x80);
    out.fwd[0] = -b[0]; out.fwd[1] = -b[1]; out.fwd[2] = -b[2];
    float adj = *(const float*)(cam + 0xA4);
    if (!(adj > 5 && adj < 175)) adj = *(const float*)(cam + 0xA0);
    out.tanX = std::tan(adj * kPi / 360.0f);
    return std::isfinite(out.tanX) && out.tanX > 0;
}

bool CameraDrawn(CamView& out) { out = g_drawn; return g_drawnOk; }

int CameraRideIndex() {
    void* obj = ((void*(__stdcall*)(uint32_t))0x420160)(0x967C138C);   // skatercam0
    if (!obj) return -1;
    uint8_t* comp = ((uint8_t*(__thiscall*)(void*, uint32_t))0x41C8E0)(obj, 0x5E43A604);   // skatercamera
    return comp ? *(int*)(comp + 0x198) : -1;
}

void CameraSetRideIndex(int idx) {
    void* obj = ((void*(__stdcall*)(uint32_t))0x420160)(0x967C138C);
    if (!obj) return;
    uint8_t* comp = ((uint8_t*(__thiscall*)(void*, uint32_t))0x41C8E0)(obj, 0x5E43A604);
    if (comp) ((void(__thiscall*)(void*, int))0x4C4B90)(comp, idx);
}

void CameraFrameDone() { MotionUndo(); OverrideUndo(); }

double CameraGameClock() { return g_gameClock; }

bool CameraFirstPerson() { return g_arms; }

unsigned long CameraMsSinceWorld() { return g_worldAt ? (unsigned long)(GetTickCount64() - g_worldAt) : 0xFFFFFFFFu; }
