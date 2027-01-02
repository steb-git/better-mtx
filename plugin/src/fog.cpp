// Ground Fog (see fog.h).
#include "fog.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <vector>

#include "../fps/fps.h"
#include "camera.h"
#include "config.h"
#include "dirt.h"
#include "lighting.h"
#include "log.h"
#include "looks.h"
#include "patches.h"
#include "photo_engine.h"
#include "photo_fx.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "terrain.h"
#include "test.h"
#include "water.h"

namespace {
constexpr int N = 128;                         // cells each way; a cell's place in the map is its world index & 127, so nothing moves with the camera
constexpr float kCell = 48, kSpan = N * kCell; // inches
constexpr float kHigh = 8192;                  // the range of heights the texture holds
constexpr int kW = 24, kH = 16;                // places looked at in one go
struct Cell { int x = INT_MIN, z = INT_MIN; float seen = 0, h = 0, stir = 0; bool known = false, fresh = true; };
std::vector<Cell> g_c;
IDirect3DTexture9 *g_tex = nullptr, *g_noise = nullptr;
bool g_fail = false, g_some = false;           // g_some: anything stirred
float g_base = 0, g_amount = 0, g_wind[2] = {};
float g_low = 0, g_rgb[3] = {};                // the ground's height round here, slowly; the mist's colour now
bool g_lowKnown = false, g_rgbKnown = false;
int g_mid[2] = {};
unsigned g_turn = 0;
float g_uv[kW * kH][2];
uint32_t g_got[kW * kH];
CamView g_asked{};
int g_known = 0;
DWORD g_seed = 0x2545F491;
float Rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return (g_seed & 0xFFFFFF) / 16777216.0f; }
int CellOf(float v) { return (int)std::floor(v / kCell); }
Cell& At(int x, int z) { return g_c[(z & (N - 1)) * N + (x & (N - 1))]; }
bool Here(int x, int z) { return x >= g_mid[0] - N / 2 && x < g_mid[0] + N / 2 && z >= g_mid[1] - N / 2 && z < g_mid[1] + N / 2; }

void Centre(const float cam[3]) {
    const int x = CellOf(cam[0]), z = CellOf(cam[2]);
    if (g_c.empty()) g_c.resize(N * N);
    else if (x == g_mid[0] && z == g_mid[1]) return;
    g_mid[0] = x; g_mid[1] = z;
    for (int j = z - N / 2; j < z + N / 2; ++j)
        for (int i = x - N / 2; i < x + N / 2; ++i)
            if (Cell& c = At(i, j); c.x != i || c.z != j) { c = {}; c.x = i; c.z = j; }
}
void Seen(float x, float y, float z, bool sure) {
    const int i = CellOf(x), j = CellOf(z);
    if (!Here(i, j)) return;
    Cell& c = At(i, j);
    if (!c.known) { c.known = true; c.seen = y; ++g_known; }
    else c.seen += (y - c.seen) * (sure || y < c.seen ? 0.7f : 0.08f);   // the lowest counts: above it stand trees, fences, riders
}
// The ground itself from what was seen: nothing rises steeper than about 40 degrees out of what is beside it (that takes trees and riders off),
// and where nothing has been seen it goes on level. Two sweeps, then smoothed.
void Ground(float level) {
    static float e[N * N], o[N * N];
    const int x0 = g_mid[0] - N / 2, z0 = g_mid[1] - N / 2;
    static bool known[N * N];
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) { const Cell& c = At(x0 + i, z0 + j); known[j * N + i] = c.known; e[j * N + i] = c.known ? c.seen : 1e9f; }
    auto look = [&](int i, int j, int di, int dj) {
        const int a = i + di, b = j + dj;
        if (a < 0 || b < 0 || a >= N || b >= N) return;
        const int k = j * N + i;
        const float r = e[b * N + a] + (known[k] ? 0.85f : 0.06f) * kCell * (di && dj ? 1.414f : 1.0f);
        if (r < e[k]) e[k] = r;
    };
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) { look(i, j, -1, 0); look(i, j, 0, -1); look(i, j, -1, -1); look(i, j, 1, -1); }
    for (int j = N - 1; j >= 0; --j) for (int i = N - 1; i >= 0; --i) { look(i, j, 1, 0); look(i, j, 0, 1); look(i, j, 1, 1); look(i, j, -1, 1); }
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) { const int a = std::max(i - 1, 0), b = std::min(i + 1, N - 1); o[j * N + i] = (e[j * N + a] + 2 * e[j * N + i] + e[j * N + b]) * 0.25f; }
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
        const int a = std::max(j - 1, 0), b = std::min(j + 1, N - 1);
        float h = (o[a * N + i] + 2 * o[j * N + i] + o[b * N + i]) * 0.25f;
        if (h > 1e8f) h = level;
        Cell& c = At(x0 + i, z0 + j);
        if (c.fresh) { c.h = h; c.fresh = false; } else c.h += (h - c.h) * 0.35f;
    }
}
void Stir(const float at[3], float much, float wide) {
    const int i = CellOf(at[0]), j = CellOf(at[2]), r = (int)std::ceil(wide * 1.6f / kCell);
    for (int b = j - r; b <= j + r; ++b)
        for (int a = i - r; a <= i + r; ++a) {
            if (!Here(a, b)) continue;
            const float dx = (a + 0.5f) * kCell - at[0], dz = (b + 0.5f) * kCell - at[2], w = std::exp(-(dx * dx + dz * dz) / (wide * wide));
            if (w < 0.02f) continue;
            float& s = At(a, b).stir;
            s += (1 - s) * std::min(much * w, 1.0f);
        }
    g_some = true;
}
void Settle(float dt) {   // it sinks, and spreads
    if (!g_some) return;
    static float o[N * N];
    const float keep = std::exp(-dt / 4.5f), part = std::min(dt * 1.2f, 0.2f);
    float most = 0;
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
        const auto s = [&](int a, int b) { return g_c[(b & (N - 1)) * N + (a & (N - 1))].stir; };
        const float me = s(i, j), r = (me + ((s(i - 1, j) + s(i + 1, j) + s(i, j - 1) + s(i, j + 1)) * 0.25f - me) * part) * keep;
        o[j * N + i] = r < 0.004f ? 0 : r;
        most = std::max(most, o[j * N + i]);
    }
    for (int k = 0; k < N * N; ++k) g_c[k].stir = o[k];
    g_some = most > 0;
}
IDirect3DTexture9* Noise(IDirect3DDevice9* d) {   // soft clouds, repeating
    if (g_noise) return g_noise;
    if (FAILED(d->CreateTexture(128, 128, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_noise, nullptr))) return g_noise = nullptr;
    float v[4][32][32];
    for (auto& o : v) for (auto& r : o) for (float& x : r) x = Rnd();
    D3DLOCKED_RECT lr;
    if (FAILED(g_noise->LockRect(0, &lr, nullptr, 0))) { g_noise->Release(); return g_noise = nullptr; }
    for (int y = 0; y < 128; ++y) for (int x = 0; x < 128; ++x) {
        float s = 0, a = 0.52f;
        for (int o = 0; o < 4; ++o, a *= 0.5f) {
            const int n = 4 << o;
            const float fx = x / 128.0f * n, fy = y / 128.0f * n;
            const int ix = (int)fx, iy = (int)fy;
            float u = fx - ix, w = fy - iy;
            u = u * u * (3 - 2 * u); w = w * w * (3 - 2 * w);
            const auto g = [&](int p, int q) { return v[o][q % n % 32][p % n % 32]; };
            s += a * ((g(ix, iy) * (1 - u) + g(ix + 1, iy) * u) * (1 - w) + (g(ix, iy + 1) * (1 - u) + g(ix + 1, iy + 1) * u) * w);
        }
        ((uint32_t*)((uint8_t*)lr.pBits + y * lr.Pitch))[x] = 0xFF000000u | (uint32_t)std::clamp((s - 0.49f) * 1.9f * 255 + 128, 0.0f, 255.0f) * 0x010101u;
    }
    g_noise->UnlockRect(0);
    return g_noise;
}
bool Upload(IDirect3DDevice9* d) {
    if (g_fail || g_c.empty()) return false;
    if (!g_tex && FAILED(d->CreateTexture(N, N, 1, D3DUSAGE_DYNAMIC, D3DFMT_G16R16, D3DPOOL_DEFAULT, &g_tex, nullptr))) { g_tex = nullptr; g_fail = true; Log("ground fog: not on this graphics card"); return false; }
    D3DLOCKED_RECT lr;
    if (FAILED(g_tex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) return false;
    for (int j = 0; j < N; ++j) {
        uint32_t* o = (uint32_t*)((uint8_t*)lr.pBits + j * lr.Pitch);
        for (int i = 0; i < N; ++i) {
            const Cell& c = g_c[j * N + i];
            o[i] = (uint32_t)(std::clamp((c.h - g_base) / kHigh, 0.0f, 1.0f) * 65535) | (uint32_t)(std::clamp(c.stir, 0.0f, 1.0f) * 65535) << 16;
        }
    }
    g_tex->UnlockRect(0);
    return true;
}
bool g_dirty = false;
}  // namespace

bool FogOn() {
    if (TestOff(kOffFog)) return false;
    if (g_test.on && g_test.fog >= 0) return g_test.fog > 0;
    return g_cfg.groundFog;
}

void FogReset() { for (Cell& c : g_c) c = {}; g_mid[0] = INT_MIN / 2; g_some = false; g_known = 0; g_lowKnown = g_rgbKnown = false; }

void FogFrame() {
    static double last = 0;
    const float dt = std::clamp((float)(CameraGameClock() - last), 0.0f, 0.1f);
    last = CameraGameClock();
    const PlaceLook* look = LookHere();
    // it comes and goes over a second or so, whatever switches it
    const bool on = look && FogOn();
    g_amount = std::clamp(g_amount + (on ? dt : -dt) * 0.8f, 0.0f, 1.0f);
    if (g_test.on && g_test.cost) g_amount = on ? 1.0f : 0.0f;
    CamView cv;
    if (!on || !CameraView(cv)) return;
    Centre(cv.pos);
    g_wind[0] += dt * look->wind; g_wind[1] += dt * look->wind * 0.35f;
    if (!EngineGamePaused() && !PhotoFrozen()) {
        float me[3], v[3] = {};
        const DirtSample t = TerrainDirt();
        static bool air = false;
        if (t.valid && CameraRiderPos(me)) {
            CameraRiderVelocity(v);
            const float speed = std::hypot(v[0], v[2]), dust = std::max(DirtDustOf(t.terrain), look->mist > 0 ? 0.6f : 0.0f);
            if (!t.inAir) {
                Seen(t.at[0][0], t.at[0][1], t.at[0][2], true);
                // from the rear wheel, a little behind it; the player's own stays thin: the camera rides in it
                const float k = speed > 1 ? 40 / speed : 0, at[3] = {t.at[0][0] - v[0] * k, 0, t.at[0][2] - v[2] * k};
                Stir(at, dust * dt * (1.0f * std::min(speed / 600, 1.0f) + 1.2f * std::min(t.slide / 5, 1.0f)), 85);
                if (air) Stir(at, dust * 0.22f, 110);
            }
            air = t.inAir;
        }
        OtherRider r[8];
        static struct { const void* id; float at[3]; bool air; } was[8] = {};
        const int n = CameraOthers(r, 8);
        for (int i = 0; i < n; ++i) {
            const float speed = was[i].id == r[i].id && dt > 0 ? std::hypot(r[i].pos[0] - was[i].at[0], r[i].pos[2] - was[i].at[2]) / dt : 0;
            if (!r[i].air && speed < 3000) {
                Seen(r[i].rear[0], r[i].rear[1], r[i].rear[2], true);
                const float dust = std::max(DirtDustOf(r[i].terrain), look->mist > 0 ? 0.6f : 0.0f);
                Stir(r[i].rear, dust * (dt * 2.4f * std::min(speed / 600, 1.0f) + (was[i].id == r[i].id && was[i].air ? 0.3f : 0)), 88);
            }
            was[i].id = r[i].id; was[i].air = r[i].air;
            std::copy_n(r[i].pos, 3, was[i].at);
        }
    }
    // the mist in the colours of what is around it (user 2026-12-27: "match the volumetric fog with the environment rather than just relying on a
    // single shade of bluish white"): the place's own, the horizon's and the ground's as they are in the picture, as light as those are
    {
        const auto lum = [](const float* c) { return std::max(c[0] * 0.3f + c[1] * 0.59f + c[2] * 0.11f, 0.03f); };
        float low[3], high[3], ground[3], me[3];
        SkySeen(low, high, look->mistRgb);
        const float lp = lum(look->mistRgb), ll = lum(low);
        float lg = lp, want[3];
        const bool g = DirtGround(ground);
        if (g) { for (float& x : ground) x /= 255; lg = lum(ground); }
        const float light = std::clamp(0.30f * lp + 0.45f * ll + 0.25f * std::min(lg * 1.35f, 1.0f), 0.10f, 0.80f);
        for (int i = 0; i < 3; ++i) want[i] = light * (0.40f * look->mistRgb[i] / lp + 0.35f * low[i] / ll + 0.25f * (g ? ground[i] / lg : look->mistRgb[i] / lp));
        for (int i = 0; i < 3; ++i) g_rgb[i] = g_rgbKnown ? g_rgb[i] + (want[i] - g_rgb[i]) * std::min(dt * 0.4f, 1.0f) : want[i];
        g_rgbKnown = true;
        const float at = CameraRiderPos(me) ? At(CellOf(me[0]), CellOf(me[2])).known && std::fabs(At(CellOf(me[0]), CellOf(me[2])).h - me[1]) < 1500 ? At(CellOf(me[0]), CellOf(me[2])).h : me[1] : cv.pos[1] - 60;
        if (!g_lowKnown || std::fabs(at - g_low) > 3000) { g_low = at; g_lowKnown = true; }
        g_low += (at - g_low) * std::min(dt * (at < g_low ? 0.8f : 0.12f), 1.0f);   // up a hill it stays down in the valley
    }
    static float since = 0;
    since += dt;
    // At high FPS, settling every four renders erases weak dust before it can build up.
    static unsigned lastTick = FpsTickCount() - 1;
    const unsigned tick = FpsTickCount();
    const unsigned ticks = std::min(tick - lastTick, 4u);
    lastTick = tick;
    for (unsigned i = 0; i < ticks; ++i) switch (++g_turn & 3) {
        case 0: { float me[3]; Ground(CameraRiderPos(me) ? me[1] : cv.pos[1] - 60); break; }
        case 1: Settle(since); since = 0; break;
        case 2: g_dirty = true; break;
    }
    if (g_test.on) {
        static DWORD told = 0;
        if (GetTickCount() - told > 5000) {
            told = GetTickCount();
            int known = 0; float most = 0;
            for (const Cell& c : g_c) { known += c.known; most = std::max(most, c.stir); }
            float me[3] = {};
            CameraRiderPos(me);
            Log("fog test: %d of %d cells known, most stirred %.2f, ground under the rider %.0f (they are at %.0f), amount %.2f, colour %.2f %.2f %.2f, base %.0f", known, N * N, most, At(CellOf(me[0]), CellOf(me[2])).h, me[1], g_amount, g_rgb[0], g_rgb[1], g_rgb[2], g_low);
        }
    }
}

void FogLook(IDirect3DDevice9* d) {
    if (!d || g_amount <= 0 || g_c.empty()) return;
    const int r = PhotoFxSunProbe(d, nullptr, kW, kH, g_got, kProbeDepth);
    if (r == 1) return;
    if (r == 2) {
        const CamView& a = g_asked;
        D3DVIEWPORT9 vp{};
        d->GetViewport(&vp);
        const float tanY = a.tanX * vp.Height / std::max<float>((float)vp.Width, 1.0f);
        for (int i = 0; i < kW * kH; ++i) {
            if (g_uv[i][0] < 0) continue;
            const float z = ((g_got[i] >> 16 & 255) * 256 + (g_got[i] >> 8 & 255)) / 65535.0f * 4096;
            if (z < 20 || z > 3600) continue;
            const float x = (g_uv[i][0] * 2 - 1) * a.tanX * z, y = (1 - g_uv[i][1] * 2) * tanY * z;
            float p[3];
            for (int k = 0; k < 3; ++k) p[k] = a.pos[k] + a.right[k] * x + a.up[k] * y + a.fwd[k] * z;
            Seen(p[0], p[1], p[2], false);
        }
    }
    CamView cv;
    D3DVIEWPORT9 vp{};
    d->GetViewport(&vp);
    if (!CameraView(cv) || !vp.Height) return;
    const float aspect = (float)vp.Width / vp.Height;
    for (int i = 0; i < kW * kH; ++i) {
        float x = -1, y = -1;
        if (i & 1) { x = (i % kW + Rnd()) / kW; y = 0.25f + 0.75f * (i / kW + Rnd()) / kH; }   // spread over the picture
        else {   // some cell ahead, those not seen yet first: where it should be in the picture
            for (int t = 0; t < 6; ++t) {
                const float far_ = 150 + 2900 * Rnd(), side = (Rnd() * 2 - 1) * cv.tanX * far_, fl = std::max(std::hypot(cv.fwd[0], cv.fwd[2]), 0.05f);
                const float wx = cv.pos[0] + (cv.fwd[0] * far_ + cv.fwd[2] * side) / fl, wz = cv.pos[2] + (cv.fwd[2] * far_ - cv.fwd[0] * side) / fl;
                const int a = CellOf(wx), b = CellOf(wz);
                if (!Here(a, b)) continue;
                const Cell& c = At(a, b);
                if (c.known && t < 5) continue;
                const float w[3] = {wx, c.h, wz};
                if (!CameraProject(w, aspect, x, y) || x < 0.01f || x > 0.99f || y < 0.01f || y > 0.99f) { x = -1; continue; }
                break;
            }
        }
        g_uv[i][0] = x; g_uv[i][1] = y;
    }
    g_asked = cv;
    PhotoFxSunProbe(d, g_uv, kW, kH, g_got, kProbeDepth);
}

bool FogSetup(IDirect3DDevice9* d, const CamView& c, FogSet& out) {
    const PlaceLook* look = LookHere();
    if (!look || g_amount <= 0 || g_c.empty() || g_fail) return false;
    if (look->mist <= 0 && !g_some) return false;
    const float base = std::floor((c.pos[1] - kHigh * 0.6f) / 512) * 512;
    if (std::fabs(base - g_base) > 600 || !g_tex) { g_base = base; g_dirty = true; }
    if (g_dirty || !g_tex) { if (!Upload(d)) return false; g_dirty = false; }
    if (!Noise(d)) return false;
    const auto part = [](float v) { v /= kSpan; return v - std::floor(v); };
    float rgb[3], lum = look->haze[0] * 0.3f + look->haze[1] * 0.59f + look->haze[2] * 0.11f;
    if (DirtGround(rgb)) {   // the dust: the ground's colour in the picture, as light as dust is
        const float l = std::max((rgb[0] * 0.3f + rgb[1] * 0.59f + rgb[2] * 0.11f) / 255, 0.02f), want = std::clamp(l * 1.25f + 0.05f, 0.12f, 0.72f);
        for (int i = 0; i < 3; ++i) rgb[i] = (rgb[i] / 255 / l * 0.6f + 0.4f) * want * 0.6f + look->haze[i] / std::max(lum, 0.05f) * want * 0.4f;
    } else std::copy_n(look->haze, 3, rgb);
    const float k[7][4] = {{c.right[0], c.right[1], c.right[2], part(c.pos[0])}, {c.up[0], c.up[1], c.up[2], c.pos[1] - g_base}, {c.fwd[0], c.fwd[1], c.fwd[2], part(c.pos[2])},
                           {look->mist * g_amount / 1000, 1 / look->mistHigh, look->dust * g_amount * 0.0105f, 1 / 30.0f}, {rgb[0], rgb[1], rgb[2], look->mistMost},
                           {g_wind[0] / 700, g_wind[1] / 700, kSpan / 700, 0.9f}, {g_rgb[0], g_rgb[1], g_rgb[2], 0}};
    const float tall[4] = {look->tall * g_amount / 1000, 1 / look->tallHigh, c.pos[1] - g_low, 0};
    std::memcpy(out.tall, tall, sizeof tall);
    std::memcpy(out.k, k, sizeof k);
    out.ground = g_tex; out.noise = g_noise;
    return true;
}

void FogRelease() {
    if (g_tex) g_tex->Release();
    if (g_noise) g_noise->Release();
    g_tex = g_noise = nullptr;
    g_dirty = true;
}
