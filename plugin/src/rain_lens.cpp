// Rain on the camera (see rain_lens.h). Lengths are in picture heights, x to the right from 0 to the picture's width, y down.
#include "rain_lens.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "camera.h"
#include "config.h"
#include "discord.h"
#include "log.h"
#include "patches.h"
#include "photo_fx.h"
#include "photo_mode.h"
#include "test.h"

namespace {
bool g_rain = false;                   // the game's rain falls
struct Drop { float x, y, r, vx, vy, age, life, seed, next; };   // next: how far to its next bead
constexpr int kDrops = 170;
Drop g_d[kDrops];
int g_n = 0;
uint32_t g_seed = 0x6B8B4567;
float Rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return (g_seed & 0xFFFFFF) / 16777216.0f; }
float Rnd(float a, float b) { return a + (b - a) * Rnd(); }

// (nothing of the script commands' stack or registers is touched: some of the game's scripts live on what is left there)
__declspec(naked) void StartHook() { __asm { mov byte ptr [g_rain], 1
                                             push 0x584C30
                                             ret } }
__declspec(naked) void StopHook() { __asm { mov byte ptr [g_rain], 0
                                            push 0x5848A0
                                            ret } }

void Land(float w, float cx, float cy, float s) {
    if (g_n >= kDrops) return;
    const float x = Rnd(0, w), y = Rnd(), d = std::hypot((x - cx) / w * 2, (y - cy) * 2);
    if (d < 0.75f && Rnd() < 0.85f * std::min(s, 1.0f) * (1 - d / 0.75f)) return;   // fast: what comes to the middle is blown away at once
    const float f = Rnd();
    g_d[g_n++] = {x, y, 0.0032f + 0.0125f * f * f * f, 0, 0, 0, Rnd(4.0f, 9.0f), Rnd(0, 6.28f), Rnd(0.02f, 0.05f)};
}

void Step(float dt, float w, const float v[3], float tanX, float hard) {
    const float s = std::min(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) / 866.0f, 1.4f);   // 1: 22 m/s
    // where the wind comes from in the picture: the way the camera moves
    float cx = w * 0.5f, cy = 0.5f;
    if (v[2] > 60) { cx += std::clamp(v[0] / v[2] / tanX, -1.2f, 1.2f) * w * 0.5f; cy -= std::clamp(v[1] / v[2] / tanX * w, -1.2f, 1.2f) * 0.5f; }
    static float due = 0;
    if (hard > 0) { due += hard * (38 + 85 * std::min(s, 1.0f)) * dt; for (; due >= 1; due -= 1) Land(w, cx, cy, s); }
    for (int i = 0; i < g_n;) {
        Drop& q = g_d[i];
        q.age += dt * (1 + 1.6f * s);
        if (q.age > q.life || q.x < -0.06f || q.x > w + 0.06f || q.y < -0.06f || q.y > 1.06f || q.r < 0.0012f) { q = g_d[--g_n]; continue; }
        // the air streams over the glass away from where the camera is heading, the faster the further out; and the drop's own weight
        const float X = (q.x / w * 2 - 1) * tanX, Y = (1 - 2 * q.y) * tanX / w;
        const float ax = (X * v[2] - v[0]) / 866.0f * 2.6f, ay = -(Y * v[2] - v[1]) / 866.0f * 2.6f + 0.36f;
        const float force = std::hypot(ax, ay), go = std::clamp(force * std::min(q.r / 0.008f, 1.6f) - 0.30f, 0.0f, 3.0f) * 0.75f;   // a small drop holds on
        const float bend = std::sin(q.seed * 5 + (q.x + q.y) * 34) * 0.38f * (1 - std::min(s, 1.0f));
        const float dx = force > 1e-3f ? ax / force : 0, dy = force > 1e-3f ? ay / force : 1, pull = std::min(dt * 7, 1.0f);
        q.vx += ((dx - dy * bend) * go - q.vx) * pull; q.vy += ((dy + dx * bend) * go - q.vy) * pull;
        q.x += q.vx * dt; q.y += q.vy * dt;
        const float pace = std::hypot(q.vx, q.vy);
        if (pace > 0.012f) {
            q.age = std::max(q.age - dt * (1 + 1.6f * s) * 0.8f, 0.07f);
            q.next -= pace * dt;
            if (q.next < 0) {   // a bead stays behind
                q.next = Rnd(0.016f, 0.045f) * (1 + 2 * s);
                const float r = q.r * Rnd(0.22f, 0.40f);
                if (r > 0.0014f && g_n < kDrops - 25) g_d[g_n++] = {q.x + Rnd(-0.25f, 0.25f) * q.r, q.y + Rnd(-0.25f, 0.25f) * q.r, r, 0, 0, 0.07f, Rnd(0.9f, 2.6f), Rnd(0, 6.28f), 1};
                q.r *= 0.975f;
            }
            for (int k = 0; k < g_n; ++k) {   // what it runs into becomes part of it
                Drop& o = g_d[k];
                if (k == i || o.r > q.r || o.age < 0.12f) continue;
                const float ex = o.x - q.x, ey = o.y - q.y, reach = (o.r + q.r) * 0.75f;
                if (ex * ex + ey * ey > reach * reach || ex * q.vx + ey * q.vy < 0) continue;
                q.r = std::min(std::cbrt(q.r * q.r * q.r + o.r * o.r * o.r), 0.020f);
                o.life = 0;
            }
        }
        ++i;
    }
}
}  // namespace

void InstallRainLens() {
    const struct { uintptr_t at; uint8_t is[5]; void* fn; } k[] = {{0x585077, {0xE8, 0xB4, 0xFB, 0xFF, 0xFF}, (void*)&StartHook}, {0x584AE7, {0xE8, 0xB4, 0xFD, 0xFF, 0xFF}, (void*)&StopHook}, {0x585243, {0xE8, 0x58, 0xF6, 0xFF, 0xFF}, (void*)&StopHook}};
    for (const auto& q : k) if (std::memcmp((const void*)q.at, q.is, 5)) { Log("rain on the camera: unexpected bytes, off"); return; }
    for (const auto& q : k) {
        DWORD old;
        const int32_t rel = (int32_t)((uintptr_t)q.fn - (q.at + 5));
        VirtualProtect((void*)(q.at + 1), 4, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)(q.at + 1), &rel, 4);
        VirtualProtect((void*)(q.at + 1), 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)q.at, 5);
    }
}

void RainLensFrame(IDirect3DDevice9* dev) {
    static double last = 0;
    const double now = CameraGameClock();
    const float dt = std::clamp((float)(now - last), 0.0f, 0.1f);   // (stands still with the game)
    last = now;
    const float hard = g_test.on && g_test.rain >= 0 ? g_test.rain : g_rain ? 1.0f : 0.0f;
    if (static bool was = false; g_test.on && was != g_rain) Log("rain test: the game's rain %s", (was = g_rain) ? "starts" : "stops");
    if (!g_cfg.rainOnCamera || TestOff(kOffDrops) || GameInFrontEnd() || GameInPaddock() || GameCloseUpMenu() || PhotoActive() || (hard <= 0 && !g_n)) { g_n = 0; return; }
    CamView cv;
    D3DVIEWPORT9 vp{};
    if (!dev || !CameraView(cv) || FAILED(dev->GetViewport(&vp)) || !vp.Height) return;
    const float w = (float)vp.Width / vp.Height;
    static float at[3] = {}, v[3] = {};
    if (dt > 0) {
        float d[3], c[3];
        for (int i = 0; i < 3; ++i) { d[i] = (cv.pos[i] - at[i]) / dt; at[i] = cv.pos[i]; }
        const bool cut = std::hypot(std::hypot(d[0], d[1]), d[2]) > 3500;   // another camera
        const float* ax[3] = {cv.right, cv.up, cv.fwd};
        for (int i = 0; i < 3; ++i) { c[i] = cut ? 0 : d[0] * ax[i][0] + d[1] * ax[i][1] + d[2] * ax[i][2]; v[i] += (c[i] - v[i]) * std::min(dt * 5, 1.0f); }
        if (cut) g_n = 0;
        Step(dt, w, v, cv.tanX, hard);
    }
    static RainDrop out[kDrops];
    int n = 0;
    for (int i = 0; i < g_n; ++i) {
        const Drop& q = g_d[i];
        const float pace = std::hypot(q.vx, q.vy), born = std::min(q.age / 0.07f, 1.0f), gone = std::clamp((q.life - q.age) / std::min(q.life * 0.4f, 1.0f), 0.0f, 1.0f);
        const float lengthen = 1 + std::min(pace * 2.4f, 5.0f);
        RainDrop& o = out[n++];
        o.x = q.x / w; o.y = q.y;
        o.r = q.r * (0.55f + 0.45f * born) * (0.75f + 0.25f * gone) / std::sqrt(std::sqrt(lengthen));   // the longer, the thinner
        o.longer = lengthen;
        o.dx = pace > 0.004f ? q.vx / pace : 0; o.dy = pace > 0.004f ? q.vy / pace : 1;
        o.a = born * std::min(gone * 1.5f, 1.0f); o.seed = q.seed;
    }
    if (n) PhotoFxRain(dev, out, n);
    if (g_test.on) { static DWORD t = 0; if (GetTickCount() - t > 5000) { t = GetTickCount(); Log("rain test: %d drops on the glass, the camera goes %.0f / %.0f / %.0f in/s", n, v[0], v[1], v[2]); } }
}
