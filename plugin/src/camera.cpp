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
#include "camera.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <d3d9.h>

#include "config.h"
#include "log.h"
#include "photo_fx.h"
#include "ride_blur.h"
#include "photo_mode.h"
#include "terrain.h"
#include "rider_mask.h"
#include "test.h"

namespace {

constexpr float kPi = 3.14159265f;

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

void ApplyOverride() {
    uint8_t* cam = ViewCamera();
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
    PoseToCamera(g_override, cam);
}

ULONGLONG g_worldAt = 0;   // the last world render (GetTickCount64)

void __cdecl FrameSetupHook() {   // 0x59C48B: world render starts
    g_worldAt = GetTickCount64();
    ApplyOverride();
    ((void(__cdecl*)())0x5BEE80)();
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    if (!dev || *(volatile uint8_t*)0x7656E4) return;   // device lost
    if (PhotoActive()) {
        PhotoFxDepthBegin(dev);   // readable depth for the filters
        RiderMaskWorldBegin(dev);   // the riders' draws mark the stencil (Motion Blur keeps them out)
    } else if (RideBlurFrameStart()) {
        PhotoFxDepthBegin(dev);   // Speed Blur: readable depth, and the world drawn into a texture
        PhotoFxSceneBegin(dev);
        RiderMaskWorldBegin(dev);   // the riders' draws mark the stencil (kept sharp)
    } else if (PhotoFxSmoothEdges()) {
        PhotoFxSceneBegin(dev);   // Smooth Edges only: the world into a texture, FXAA on the way back (SceneEnd)
    }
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
    TrackRider();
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
    uint8_t* sk = skate ? *(uint8_t**)(skate + 0x4D8) : nullptr;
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

int CameraRiderPositions(float (*out)[3], int max) {
    if (max < 1) return 0;
    float me[3];
    if (!CameraRiderPos(me)) return 0;
    out[0][0] = me[0]; out[0][1] = me[1]; out[0][2] = me[2];
    int n = 1;
    __try {
        uint8_t* skate = *(uint8_t**)0x6D2C28;
        uint8_t* sk = *(uint8_t**)(skate + 0x4D8);
        uint8_t* rm = *(uint8_t**)(skate + 0x4B0);
        const int cnt = rm ? *(int*)(rm + 0xC) : 0;
        if (cnt < 2 || cnt > 16) return n;
        for (int i = 0; i < cnt && n < max; ++i) {
            uint8_t* b = *(uint8_t**)(rm + 0x2C + 4 * i);
            if (!b || *(uint32_t*)b != 0x61D240) continue;
            uint8_t* r = *(uint8_t**)(b + 0x170);
            if (!r || r == sk) continue;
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
        uint8_t* sk = *(uint8_t**)(skate + 0x4D8);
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
        uint8_t* rm = *(uint8_t**)(skate + 0x4B0);
        const int n = rm ? *(int*)(rm + 0xC) : 0;
        if (n < 2 || n > 16) return;
        struct Cand { float pos[3], dist; } cand[16];
        int k = 0;
        for (int i = 0; i < n; ++i) {
            uint8_t* b = *(uint8_t**)(rm + 0x2C + 4 * i);
            if (!b || *(uint32_t*)b != 0x61D240 || b == bp) continue;
            uint8_t* r = *(uint8_t**)(b + 0x170);
            if (!r || r == sk) continue;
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

unsigned long CameraMsSinceWorld() { return g_worldAt ? (unsigned long)(GetTickCount64() - g_worldAt) : 0xFFFFFFFFu; }
