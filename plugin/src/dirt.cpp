// Extra Dirt (see dirt.h). World units are inches.
#include "dirt.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "camera.h"
#include "config.h"
#include "discord.h"
#include "lens.h"
#include "lighting.h"
#include "litter.h"
#include "log.h"
#include "photo_engine.h"
#include "photo_fx.h"
#include "patches.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "ruts.h"
#include "rider_mask.h"
#include "terrain.h"
#include "test.h"
#include "tracks.h"
#include "water.h"

namespace {

struct Grain {
    float p[3], v[3];
    float age, life, size0, size1, rot, spin, alpha;
    float floor[3];   // the ground under it: its height is [0] + [1] x + [2] z (x, z from where it was thrown)
    float from[2];
    uint8_t puff, shape, rgb[3], down;
    bool seen, water, smoke, mine;   // rgb is already the picture's colour; a drop; exhaust; the player's
};
constexpr int kClods = 1400, kPuffs = 170;   // the most at once (the puffs are what costs the graphics card)
Grain g_g[kClods + kPuffs];
int g_n = 0, g_puffs = 0, g_smoke = 0;   // (g_smoke: exhaust, among the puffs)
uint32_t g_seed = 0x2545F491;
float Rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return (g_seed & 0xFFFFFF) / 16777216.0f; }
float Rnd(float a, float b) { return a + (b - a) * Rnd(); }

// Terrain 0, "not said what": the ground itself at most tracks, but paving or planks where the ground has types of its own.
bool HardZero() { return LevelIs("level_Compound") || LevelIs("level_Everglades") || LevelIs("level_Redwoods"); }

// what a surface throws up: its colour, how many clods and how much dust (0 = none: paving, wood, metal)
struct Soil { uint8_t rgb[3]; float clods, dust; };
Soil SoilOf(int terrain) {
    switch (terrain) {
        case 18: return {{132, 126, 114}, 0.8f, 0.8f};   // gravel
        case 17: return {{128, 122, 112}, 0.3f, 0.5f};   // rock
        case 20: case 21: return {{92, 82, 50}, 0.8f, 0.3f};   // grass: the soil under it
        case 26: return {{232, 238, 245}, 0.8f, 0.7f};   // snow
        case 27: return {{186, 160, 116}, 0.9f, 1.0f};   // sand
        case 1: case 2: case 3: case 5: case 8: case 9: case 10: case 11: case 14: case 15: case 16: case 19: case 25: case 29: case 37: case 48:
            return {{0, 0, 0}, 0, 0};                    // concrete, metal, wood, brick, asphalt, ice
        case -1: return {{0, 0, 0}, 0, 0};
        case 0:                                          // not said what: all the dirt at Budds Creek, the paving at Travis Compound
            if (HardZero()) return {{122, 94, 64}, 0.2f, 0.4f};
            return {{122, 94, 64}, 1.0f, 1.0f};
        default: return {{122, 94, 64}, 1.0f, 1.0f};     // dirt, mud and the tracks' own kinds
    }
}

// The ground's own colour, as the picture shows it under the bike (user 2026-12-26: "a lighter color that matches its floor"): the middle
// of 12 places round the rear wheel, looked at 6 times a second. In the picture's light already.
float g_ground[3] = {};
int g_groundTerrain = -1;   // what the wheel was on then, -1 = not seen yet
struct Look { float rear[3], back[3], side[3]; int terrain; bool on; } g_look{};
struct Tint { uint8_t rgb[3]; bool seen; };
Tint TintOf(int terrain, const uint8_t rgb[3], float light) {
    Tint t{};
    const bool here = terrain == g_groundTerrain && terrain >= 0;
    t.seen = g_groundTerrain >= 0;
    // another ground than the one last seen (for a sixth of a second): half that one's, half its own colour, as bright
    const float like = (g_ground[0] * 0.3f + g_ground[1] * 0.59f + g_ground[2] * 0.11f) / std::max(rgb[0] * 0.3f + rgb[1] * 0.59f + rgb[2] * 0.11f, 1.0f);
    // rather lighter than the ground than darker: dry crumbs against it, not dark leaves
    for (int i = 0; i < 3; ++i) t.rgb[i] = (uint8_t)std::clamp(here ? g_ground[i] * light + 5 : (t.seen ? 0.6f * g_ground[i] + 0.4f * rgb[i] * like : rgb[i] * 1.15f) * light, 0.0f, 255.0f);
    return t;
}

IDirect3DTexture9* g_tex = nullptr;
bool g_texFail = false;
// 256 x 64: four clods (32 x 32, shaded lumps) on the left, one soft puff (64 x 64), and the exhaust's smoke (128 x 64), softer still, no lumps
IDirect3DTexture9* Texture(IDirect3DDevice9* d) {
    if (g_tex || g_texFail) return g_tex;
    if (FAILED(d->CreateTexture(256, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex, nullptr))) { g_tex = nullptr; g_texFail = true; return nullptr; }
    D3DLOCKED_RECT lr;
    if (FAILED(g_tex->LockRect(0, &lr, nullptr, 0))) { g_tex->Release(); g_tex = nullptr; g_texFail = true; return nullptr; }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 256; ++x) {
            float a, shade = 1;
            if (x < 64) {
                const int k = (x / 32) + (y / 32) * 2;
                const float u = (x % 32 - 15.5f) / 15.5f, v = (y % 32 - 15.5f) / 15.5f;
                const float r = std::sqrt(u * u + v * v), th = std::atan2(v, u);
                const float edge = 0.86f + 0.08f * std::sin(th * 2 + k * 1.7f) + 0.04f * std::sin(th * 3 + k * 2.9f);   // no star: those looked like leaves
                a = std::clamp((edge - r) * 2.2f, 0.0f, 1.0f);   // soft: it moves
                shade = std::clamp(0.90f - 0.16f * v - 0.08f * u + 0.06f * std::sin(u * 9 + k) * std::sin(v * 8 - k), 0.7f, 1.0f);   // lit from above
            } else if (x >= 128) {
                const float u = (x - 128 - 63.5f) / 63.5f, v = (y - 31.5f) / 31.5f, r = std::sqrt(u * u + v * v), f = std::clamp(1.0f - r, 0.0f, 1.0f);
                a = std::pow(f * f * (3 - 2 * f), 1.35f);
            } else {
                const float u = (x - 64 - 31.5f) / 31.5f, v = (y - 31.5f) / 31.5f, r = std::sqrt(u * u + v * v);
                const float lumps = 0.80f + 0.12f * std::sin(u * 7 + 1.3f) * std::sin(v * 6 + 0.4f) + 0.08f * std::sin(u * 13 - v * 11);
                const float f = std::clamp(1.0f - r, 0.0f, 1.0f);
                a = f * f * (3 - 2 * f) * lumps;
            }
            const DWORD c = (DWORD)std::lround(shade * 255), al = (DWORD)std::lround(std::clamp(a, 0.0f, 1.0f) * 255);
            ((DWORD*)((uint8_t*)lr.pBits + y * lr.Pitch))[x] = al << 24 | c << 16 | c << 8 | c;
        }
    g_tex->UnlockRect(0);
    return g_tex;
}

Grain* Add(bool puff) {
    if (g_n >= (int)std::size(g_g) || (puff ? g_puffs >= kPuffs : g_n - g_puffs >= kClods)) return nullptr;
    if (puff) ++g_puffs;
    Grain& g = g_g[g_n++];
    g = {};
    g.puff = puff;
    g.shape = (uint8_t)(Rnd() * 4) & 3;
    g.rot = Rnd(0, 6.283f);
    return &g;
}
// A bike now, whoever rides it. World, inches; back / side level.
struct Bike {
    float rear[3], front[3], back[3], side[3], vel[3];
    float slope = 0;                          // of the ground along the way it rides (up +)
    bool rearDown = false, frontDown = false, air = false;
    const void* id = nullptr;                 // whose
    int terrain = -1;
    float speed = 0, slide = 0, gas = 0;      // m/s, m/s, 0..1
    float landing = 0;                        // m/s, the moment it lands
    float share = 1;                          // 1 the player, less for riders further off
};
// how deep a wheel sinks in, inches (0 = no track)
float SoftOf(int terrain) {
    switch (terrain) {
        case 27: return 2.0f;            // sand
        case 26: return 2.3f;            // snow
        case 20: case 21: return 1.1f;   // grass
        case 18: return 1.0f;            // gravel
        case 23: return 0.8f;            // packed dirt (and the planks some tracks start on)
        case 17: return 0.5f;            // rock: the dust on it
        case 0: return HardZero() ? 0.0f : 1.3f;
        default: return SoilOf(terrain).clods > 0 ? 1.6f : 0.0f;
    }
}
// ...and what it did before
struct Thrower {
    const void* id = nullptr;
    bool wasAir = false;
    float ground = 0, shed = 0, shedK = 0, clods = 0, puffs = 0, sheds = 0;   // seconds on the ground; dirt still falling off the wheels
    float rolls = 0;   // s it has been rolling
    float smoke = 0, gas = 0;   // exhaust: puffs due, the gas a moment ago
    float pos[3] = {}, vel[3] = {};
    bool known = false, wet = false;
};
int g_made = 0;
DWORD g_takeoffAt = 0;
int g_takeoffs = 0;

// dir: which way it is thrown (level, unit), side: across it; follow: how much of the bike's own speed it keeps
void Clod(const Soil& s, const float at[3], const float dir[3], const float side[3], const Bike& b, float power, float follow, float lift = 1) {
    if (b.share < 1 && g_n - g_puffs > kClods * 6 / 10) return;   // the player's own always finds room
    Grain* g = Add(false);
    if (!g) return;
    const float back = Rnd(50, 230) * power, out = Rnd(-110, 110) * power, up = Rnd(60, 260) * power * lift;
    for (int i = 0; i < 3; ++i) {
        g->p[i] = at[i] + side[i] * Rnd(-4, 4);
        g->v[i] = dir[i] * back + side[i] * out + b.vel[i] * follow;
    }
    g->from[0] = g->p[0]; g->from[1] = g->p[2];
    g->floor[0] = b.air ? -1e9f : at[1];
    g->floor[1] = -b.back[0] * b.slope; g->floor[2] = -b.back[2] * b.slope;
    g->p[1] += Rnd(0.5f, 3);
    g->v[1] += up;
    g->life = Rnd(0.7f, 1.6f);
    const float f = Rnd();
    g->size0 = g->size1 = 1.3f + 3.4f * f * f;   // crumbs and lumps
    g->spin = Rnd(-9, 9);
    g->alpha = 0.92f;
    const Tint c = TintOf(b.terrain, s.rgb, Rnd() < 0.25f ? Rnd(0.72f, 0.88f) : Rnd(0.92f, 1.22f));
    std::copy(c.rgb, c.rgb + 3, g->rgb);
    g->seen = c.seen;
    g->mine = b.share >= 1;
    ++g_made;
}
void Puff(const Soil& s, const float at[3], const float dir[3], const float side[3], const Bike& b, float power, float grow = 1) {
    if (b.share < 1 && (g_puffs - g_smoke > kPuffs / 2 || g_puffs > 145)) return;
    Grain* g = Add(true);
    if (!g) return;
    for (int i = 0; i < 3; ++i) {
        g->p[i] = at[i] + side[i] * Rnd(-4, 4);
        g->v[i] = dir[i] * Rnd(10, 55) * power + side[i] * Rnd(-26, 26) * power + b.vel[i] * 0.35f;
    }
    g->p[1] += Rnd(2, 6);
    g->v[1] += Rnd(8, 40) * power;
    g->life = Rnd(0.8f, 1.8f);
    g->size0 = Rnd(5, 9);
    g->size1 = Rnd(28, 52) * grow;
    g->spin = Rnd(-0.6f, 0.6f);
    g->alpha = Rnd(0.24f, 0.38f) * s.dust;
    const Tint c = TintOf(b.terrain, s.rgb, 1.16f);
    for (int i = 0; i < 3; ++i) g->rgb[i] = (uint8_t)std::min(255, c.rgb[i] + 10);
    g->seen = c.seen;
    ++g_made;
}

// Water (user 2026-12-26: "better water splash and response to the water part"): sheets of drops thrown to both sides, a low mist
// behind, rings on the surface (water.cpp).
void Drop(const float at[3], const float out[3], const Bike& b, float fast, float high, float y) {
    if (b.share < 1 && g_n - g_puffs > kClods * 6 / 10) return;
    Grain* g = Add(false);
    if (!g) return;
    const float side = Rnd(30, 190) * fast, up = (0.25f + 0.75f * Rnd()) * high, keep = Rnd(0.25f, 0.8f);
    for (int i = 0; i < 3; ++i) { g->p[i] = at[i] + out[i] * Rnd(0, 7) + b.vel[i] * Rnd(-0.012f, 0.012f); g->v[i] = out[i] * side + b.vel[i] * keep; }
    g->p[1] = y + Rnd(0.5f, 3);
    g->v[1] = up;
    g->from[0] = g->p[0]; g->from[1] = g->p[2];
    g->floor[0] = y;
    g->life = Rnd(0.5f, 1.2f);
    const float f = Rnd();
    g->size0 = 1.5f + 4.0f * f * f; g->size1 = g->size0 * 0.8f;   // round and soft (the puff's picture)
    g->alpha = Rnd(0.45f, 0.85f);
    g->water = true;
    const int c = 205 + (int)(Rnd() * 45);
    g->rgb[0] = (uint8_t)(c - 14); g->rgb[1] = (uint8_t)(c - 4); g->rgb[2] = (uint8_t)std::min(c + 4, 255);
    ++g_made;
}
void Mist(const float at[3], const float out[3], const Bike& b, float fast, float y) {
    if (b.share < 1 && (g_puffs - g_smoke > kPuffs / 2 || g_puffs > 145)) return;
    Grain* g = Add(true);
    if (!g) return;
    for (int i = 0; i < 3; ++i) { g->p[i] = at[i] + out[i] * Rnd(2, 10); g->v[i] = out[i] * Rnd(20, 90) * fast + b.vel[i] * Rnd(0.2f, 0.5f); }
    g->p[1] = y + Rnd(1, 5);
    g->v[1] = Rnd(25, 85) * fast;
    g->life = Rnd(0.45f, 0.95f);
    g->size0 = Rnd(6, 11); g->size1 = Rnd(24, 44) * (0.6f + 0.4f * fast);
    g->spin = Rnd(-0.8f, 0.8f);
    g->alpha = Rnd(0.16f, 0.30f);
    g->water = true;
    g->rgb[0] = 206; g->rgb[1] = 218; g->rgb[2] = 226;
    ++g_made;
}
bool InWater(const float at[3], float& y) { return WaterAt(at[0], at[2], y) && at[1] < y + 2.5f && at[1] > y - 60; }
int g_splashes = 0;
void Splash(Thrower& t, const Bike& b, float y, float dt) {
    const float speed = std::fabs(b.speed), k = std::min(speed / 11.0f, 1.0f), spin = b.gas * std::clamp(speed / 2.5f, 0.0f, 1.0f) * (1 - k);
    const float other[3] = {-b.side[0], 0, -b.side[2]};
    if (b.landing > 1.0f || !t.wet) {   // into it: all around
        const float hit = std::max(std::min(b.landing / 6.0f, 1.0f), 0.6f * k) * b.share;
        for (const float* at : {b.rear, b.front}) {
            for (int i = 0; i < (int)(220 * hit); ++i) {
                const float a = Rnd(0, 6.283f), dir[3] = {std::cos(a), 0, std::sin(a)};
                Drop(at, dir, b, 0.5f + 0.6f * hit, 130 + 170 * hit, y);
            }
            for (int i = 0; i < (int)(9 * hit); ++i) { const float a = Rnd(0, 6.283f), dir[3] = {std::cos(a), 0, std::sin(a)}; Mist(at, dir, b, 0.6f + 0.6f * hit, y); }
            WaterTouch(at[0], at[2], 0.5f + 1.2f * hit);
        }
        ++g_splashes;
    }
    t.wet = true;
    t.clods += (900.0f * k + 200.0f * spin) * b.share * dt;
    t.puffs += (44.0f * k + 8.0f * spin) * b.share * dt;
    for (; t.clods >= 1; t.clods -= 1) {
        const bool front = Rnd() < 0.4f;
        Drop(front ? b.front : b.rear, Rnd() < 0.5f ? b.side : other, b, 0.30f + 0.80f * k, 50 + 190 * k + 60 * spin, y);
    }
    for (; t.puffs >= 1; t.puffs -= 1) Mist(b.rear, Rnd() < 0.5f ? b.side : other, b, 0.35f + 0.75f * k, y);
    const float on[3] = {b.rear[0], y, b.rear[2]};
    WakeWheel(b.id, on, b.side, speed > 0.8f, std::clamp(0.25f + 0.85f * k + 0.3f * spin, 0.0f, 1.0f), WaterClock());
    if (speed > 0.4f && b.share > 0.2f) WaterTouch(b.rear[0], b.rear[2], 0.25f + 0.75f * k);
}

// The exhaust (user 2026-12-27: "make the exhaust more prevalent"): the game's own is a faint wisp when standing. Blue-grey, a little at idle, a cloud when
// the gas is opened, thinner once it runs clean; it hangs in the air behind the bike and is carried away. (Twice as much of it, and thicker, since the
// user asked again on 2026-12-28. Then "soften and smear the exhaust for a bit": fewer, wider and fainter puffs that last longer and run into one another.)
void Exhaust(Thrower& t, const Bike& b, const float (*pipes)[3], int pipeN, float dt) {
    const float speed = std::fabs(b.speed), opened = std::max(b.gas - t.gas, 0.0f);
    t.gas += (b.gas - t.gas) * std::min(dt * 3.5f, 1.0f);
    const float hard = std::min(b.gas * 0.60f + opened * 1.3f, 1.0f);
    t.smoke += (13.0f + 48.0f * hard) * (1 + 0.35f * std::min(speed / 14.0f, 1.0f)) * b.share * (b.share < 1 && RideBlurGuardLite() ? 0.5f : 1.0f) * dt;
    for (; t.smoke >= 1; t.smoke -= 1) {
        if (b.share < 1 && (g_smoke > 92 || g_puffs > 130)) continue;   // (dust comes first)
        Grain* g = Add(true);
        if (!g) continue;
        const float out = Rnd(45, 105) * (0.5f + 0.5f * hard), back = Rnd();
        const float* at = pipes[pipeN > 1 && Rnd() < 0.5f ? 1 : 0];
        for (int i = 0; i < 3; ++i) {
            g->v[i] = b.back[i] * out + b.side[i] * Rnd(-9, 9) + b.vel[i] * Rnd(0.66f, 0.86f);   // (left behind at once it was gone before it showed)
            g->p[i] = at[i] + b.vel[i] * dt * (back - 1) + b.side[i] * Rnd(-1, 1);   // spread over the way since the last picture
        }
        g->v[1] += Rnd(6, 26);
        g->smoke = true; ++g_smoke;
        g->life = Rnd(1.0f, 1.9f) * (1.15f - 0.35f * std::min(speed / 14.0f, 1.0f));
        g->size0 = Rnd(6.0f, 9.0f);
        g->size1 = Rnd(36, 58) * (0.8f + 0.4f * hard) * (0.7f + 0.3f * std::min(speed / 9.0f, 1.0f));
        g->spin = Rnd(-0.7f, 0.7f);
        g->alpha = Rnd(0.34f, 0.46f) * (0.70f + 0.70f * hard) * (0.26f + 0.74f * std::min(speed / 9.0f, 1.0f));   // standing it piles up by itself
        const int c = Rnd() < 0.3f ? 124 + (int)(Rnd() * 22) : 160 + (int)(Rnd() * 24);   // some of it darker: seen against pale ground and sky as well
        g->rgb[0] = (uint8_t)(c - 5); g->rgb[1] = (uint8_t)c; g->rgb[2] = (uint8_t)(c + 5);
    }
}

constexpr float kShed = 0.6f;   // s the wheels go on losing dirt after leaving the ground

void Throw(Thrower& t, const Bike& b, float dt) {
    const Soil soil = SoilOf(b.terrain);
    const bool mine = b.share >= 1;
    float y = 0;
    if (!b.air && (InWater(b.rear, y) || InWater(b.front, y))) {
        t.wasAir = false; t.ground += dt; t.shed = 0;
        TrackWheel(b.id, 0, mine, b.rear, b.side, false, 0, 0, 0);
        TrackWheel(b.id, 1, mine, b.front, b.side, false, 0, 0, 0);
        Splash(t, b, y, dt);
        return;
    }
    WakeWheel(b.id, b.rear, b.side, false, 0, 0);
    if (!b.air) t.wet = false;
    {   // the wheels' tracks
        const float spin = b.gas * std::clamp(1.0f - std::fabs(b.speed) / 9.0f, 0.0f, 1.0f), slide = std::min(b.slide / 4.0f, 1.0f), hit = std::min(b.landing / 6.0f, 1.0f);
        const float soft = SoftOf(b.terrain);
        // rolling, not set down and settling
        t.rolls = std::fabs(b.speed) > 1.0f || b.slide > 1.0f ? t.rolls + dt : 0;
        const bool down = !b.air && soft > 0 && t.rolls > 0.12f;
        const float most = (std::fabs(b.speed) + b.slide) * 39.37f * dt * 2.5f + 8;
        TrackWheel(b.id, 0, mine, b.rear, b.side, down && b.rearDown, soft * (0.8f + 0.6f * spin + 0.7f * slide + 0.8f * hit), 4.8f + 2.4f * slide + 0.8f * spin, most);
        if (mine) TrackWheel(b.id, 1, mine, b.front, b.side, down && b.frontDown, soft * (0.6f + 0.4f * slide + 0.7f * hit), 3.8f + 1.4f * slide, most);
    }
    if (soil.clods <= 0) { t.wasAir = b.air; t.clods = t.puffs = t.shed = 0; return; }
    const float speed = std::fabs(b.speed);

    // landing: both wheels, all around
    if (b.landing > 1.5f) {
        const float k = std::min(b.landing / 7.0f, 1.0f) * b.share;
        for (const float* at : {b.rear, b.front}) {
            for (int i = 0; i < (int)(95 * k * soil.clods); ++i) {
                const float a = Rnd(0, 6.283f), dir[3] = {std::cos(a), 0, std::sin(a)}, sd[3] = {-dir[2], 0, dir[0]};
                Clod(soil, at, dir, sd, b, 0.5f + 0.4f * k, 0.4f);
            }
            for (int i = 0; i < (int)(11 * k); ++i) {
                const float a = Rnd(0, 6.283f), dir[3] = {std::cos(a), 0, std::sin(a)}, sd[3] = {-dir[2], 0, dir[0]};
                Puff(soil, at, dir, sd, b, 1.2f + k, 1.15f);
            }
        }
    }
    // take-off (user 2026-12-26: "especially when flicking from a ramp jump like other motocross games do"): the rear wheel rips the
    // lip of the ramp away, then both wheels fling off what sticks to them
    if (b.air && !t.wasAir && t.ground > 0.12f) {
        const float k = std::clamp(b.vel[1] / 120.0f, 0.0f, 1.0f) * std::clamp((speed - 2) / 7.0f, 0.0f, 1.0f);
        if (k > 0.12f) {
            const float n = k * b.share;
            for (int i = 0; i < (int)(230 * n * soil.clods); ++i) Clod(soil, b.rear, b.back, b.side, b, 0.6f + 0.55f * k, Rnd(0.35f, 0.95f), 1.1f);
            for (int i = 0; i < (int)(18 * n); ++i) Puff(soil, b.rear, b.back, b.side, b, 1.5f, 1.25f);
            t.shed = kShed;
            t.shedK = n;
            if (b.share >= 1) { ++g_takeoffs; g_takeoffAt = GetTickCount(); }
        }
    }
    t.wasAir = b.air;
    t.ground = b.air ? 0 : t.ground + dt;
    if (t.shed > 0 && b.air) {
        t.sheds += 800.0f * t.shedK * (t.shed / kShed) * soil.clods * dt;
        for (; t.sheds >= 1; t.sheds -= 1) Clod(soil, Rnd() < 0.7f ? b.rear : b.front, b.back, b.side, b, 0.42f, Rnd(0.75f, 0.95f), 0.5f);
        t.shed -= dt;
    } else {
        t.shed = t.sheds = 0;
    }

    if (!b.rearDown || b.air) { t.clods = t.puffs = 0; return; }
    const float roll = std::min(speed / 14.0f, 1.0f), slide = std::min(b.slide / 5.0f, 1.0f);
    // little when slow (user 2026-12-26: "when you go slow and it rains dirt like crazy"): a few crumbs pulling away, more with the speed
    const float run = std::clamp((speed - 1.0f) / 9.0f, 0.0f, 1.0f), pull = b.gas * (0.06f + 0.94f * run) * (1.0f - 0.35f * roll) * std::min(speed / 1.5f, 1.0f);
    const float work = std::min(pull * 0.75f + slide * 0.9f * std::clamp(speed / 5.0f, 0.15f, 1.0f) + roll * 0.18f, 1.4f);
    t.clods += 560.0f * work * soil.clods * b.share * dt;
    t.puffs += 24.0f * std::min(work + roll * 0.35f, 1.2f) * soil.dust * b.share * dt;
    for (; t.clods >= 1; t.clods -= 1) Clod(soil, b.rear, b.back, b.side, b, (0.60f + 0.60f * std::min(work, 1.0f)) * (0.55f + 0.45f * run), Rnd(0.55f, 0.95f));   // thrown off slower than it would be: it stays in the picture
    for (; t.puffs >= 1; t.puffs -= 1) Puff(soil, b.rear, b.back, b.side, b, 1.0f);
}

Thrower g_me, g_them[8];
float g_dug[3] = {};   // the colour of the ground under the player's wheels, or of the last one known
// the mud on the bikes: the player's, and the others' nearby
struct Caked { const void* id = nullptr; float at[3] = {}; DirtMuck m; };
Caked g_cakedMe, g_caked[8];
bool g_wash = false;   // water has cleaned the player: the dirt the game itself puts on his clothes when he falls goes as well (DirtWash)
void CakeClean() { g_cakedMe = {}; for (Caked& c : g_caked) c = {}; }
void Cake(Caked& c, const Bike& b, float dt) {
    DirtMuck& m = c.m;
    float y;
    // into deep water, afloat or not: clean at once (user 2026-12-27: "it should reset after the player plunges into a body of water")
    for (const float* at : {b.rear, b.front}) if (float top; WaterAt(at[0], at[2], top) && at[1] < top - 7 && at[1] > top - 600) {
        if (g_test.on && m.mud > 0.05f && m.mud - dt * 3 <= 0.05f) Log("dirt test: washed clean, %.0f under water", top - at[1]);
        m.mud = std::max(m.mud - dt * 3, 0.0f);
        m.wet = 1;
        return;
    }
    const float speed = std::fabs(b.speed), roll = std::min(speed / 12.0f, 1.0f), slide = std::min(b.slide / 5.0f, 1.0f);
    if (!b.air && (InWater(b.rear, y) || InWater(b.front, y))) {
        m.mud = std::max(m.mud - dt * (0.10f + 0.35f * roll), 0.0f);
        m.wet = std::min(m.wet + dt * 2, 1.0f);
        return;
    }
    m.wet = std::max(m.wet - dt / 20, 0.0f);
    const float soft = SoftOf(b.terrain) > 0 ? std::min(SoilOf(b.terrain).clods, 1.0f) : 0.0f, room = std::max(0.92f - m.mud, 0.0f);
    if (soft <= 0) { m.mud = std::max(m.mud - dt * 0.004f * roll, 0.0f); return; }   // paving: what is loose falls off
    if (!b.air) m.mud += room * soft * dt * (0.018f * roll + 0.10f * slide * std::min(speed / 3.0f, 1.0f) + 0.012f * b.gas) * (1 + 0.8f * m.wet);
    if (b.landing > 1.5f) m.mud += room * soft * 0.05f * std::min(b.landing / 6.0f, 1.0f);
    // the ground's own colour, a little darker than it lies there; never as pale as dry stone dust
    float g[3];
    const bool own = RutsGround(b.rear, g);
    if (own) {} else if (b.terrain == g_groundTerrain) std::copy_n(g_ground, 3, g); else for (int i = 0; i < 3; ++i) g[i] = SoilOf(b.terrain).rgb[i];
    const float lum = std::max(g[0] * 0.3f + g[1] * 0.59f + g[2] * 0.11f, 1.0f), want = own ? std::clamp(lum / 255 * 0.60f, 0.08f, 0.32f) : std::clamp(lum / 255 * 0.74f, 0.08f, 0.34f);   // (wet and packed: darker than the ground; 0.17 at least was a light brown on dark earth, user 2026-12-27)
    const float take = m.mud < 0.06f ? 1.0f : std::min(dt * 0.7f, 1.0f);   // the first of it has the colour at once
    // What the picture shows of the ground has the light's colour in it, and the mud is lit again: as it was it came out orange on golden ground (user 2026-12-28), and black in the
    // shade. So the ground's own texture says it, and the picture only where that isn't known
    for (int i = 0; i < 3; ++i) m.rgb[i] += (std::pow(g[i] / lum, own ? 0.85f : 0.65f) * want - m.rgb[i]) * take;
}
int g_landings = -1;

void EmitMine(const D3DMATRIX& w, float dt) {
    const DirtSample s = TerrainDirt();
    if (!s.valid) { g_landings = s.landings; g_me = {}; return; }
    Bike b;
    // the bike: its rows are right / up / forward (or back: told by the way it moves), its origin on the ground under it
    std::memset(b.vel, 0, sizeof b.vel);
    CameraRiderVelocity(b.vel);
    float f[3] = {w._31, w._32, w._33};
    const float fl = std::sqrt(f[0] * f[0] + f[2] * f[2]);
    if (fl < 0.2f) return;   // on its nose
    static float sign = 1;
    const float along = (f[0] * b.vel[0] + f[2] * b.vel[2]) / fl;
    if (std::fabs(along) > 80 && s.speed > 2) sign = along > 0 ? 1.0f : -1.0f;
    for (float& x : f) x *= sign;
    b.back[0] = -f[0] / fl; b.back[1] = 0; b.back[2] = -f[2] / fl;
    b.side[0] = b.back[2]; b.side[1] = 0; b.side[2] = -b.back[0];
    for (int i = 0; i < 3; ++i) { const float o = i == 0 ? w._41 : i == 1 ? w._42 : w._43; b.rear[i] = o - f[i] * 27; b.front[i] = o + f[i] * 27; }
    // where the wheels really stand (user 2026-12-27: "it sometimes doesnt follow the wheel well"); the guess above while one is in the air
    const float o[3] = {w._41, w._42, w._43};
    auto real = [&](const float at[3], bool down, float out[3]) {
        const float d = std::hypot(std::hypot(at[0] - o[0], at[2] - o[2]), at[1] - o[1]);
        if (down && std::isfinite(d) && d < 60) std::copy(at, at + 3, out);
    };
    real(s.at[0], s.rear && !s.inAir, b.rear);
    real(s.at[1], s.front && !s.inAir, b.front);
    b.slope = std::clamp(f[1] / fl, -1.5f, 1.5f);
    if (g_test.on && s.speed > 5) {
        static DWORD at = 0;
        if (GetTickCount() - at > 700) {
            at = GetTickCount();
            float me[3] = {};
            CameraRiderPos(me);
            const float fw[3] = {-b.back[0], 0, -b.back[2]};
            auto fwd = [&](const float* p) { return (p[0] - o[0]) * fw[0] + (p[2] - o[2]) * fw[2]; };
            auto sid = [&](const float* p) { return (p[0] - o[0]) * b.side[0] + (p[2] - o[2]) * b.side[2]; };
            Log("track test: from the drawn bike, forward / side / up: rider %.1f %.1f %.1f, rear wheel %.1f %.1f %.1f, front %.1f %.1f %.1f; %.0f in/s, frame %.1f ms", fwd(me), sid(me), me[1] - o[1],
                fwd(s.at[0]), sid(s.at[0]), s.at[0][1] - o[1], fwd(s.at[1]), sid(s.at[1]), s.at[1][1] - o[1], s.speed * 39.37f, dt * 1000);
        }
    }
    if (static int was = -2; g_test.on && s.terrain != was) Log("dirt test: now on terrain %d at %.0f %.0f %.0f, forward %.2f %.2f", was = s.terrain, w._41, w._42, w._43, f[0], f[2]);
    b.id = &g_me;
    std::copy(o, o + 3, g_cakedMe.at);
    b.rearDown = s.rear; b.frontDown = s.front; b.air = s.inAir; b.terrain = s.terrain; b.speed = s.speed; b.slide = s.slide;
    b.gas = std::max(GameGasPressure() / 255.0f, g_test.on ? g_test.holdRt : 0.0f);
    if (g_landings >= 0 && s.landings != g_landings) b.landing = s.impact;
    g_landings = s.landings;
    std::copy(b.rear, b.rear + 3, g_look.rear); std::copy(b.back, b.back + 3, g_look.back); std::copy(b.side, b.side + 3, g_look.side);
    g_look.terrain = b.terrain; g_look.on = !b.air && !g_me.wet;
    if (float c[3]; RutsGround(b.rear, c)) std::copy(c, c + 3, g_dug);
    Throw(g_me, b, dt);
    {   // the silencer's end, wherever this bike has it
        float pipe[2][3];
        int n = RiderPipes(o, pipe);
        if (!n) { n = 1; for (int i = 0; i < 3; ++i) pipe[0][i] = o[i] - f[i] * 29 + w.m[1][i] * 37 + b.side[i] * 3; }   // the usual place: on the right
        Exhaust(g_me, b, pipe, n, dt);
    }
    if (g_test.on && g_test.mudOnce) if (static float held = 0; held < 6) { held += dt; g_cakedMe.m.mud = 0.85f; }
    Cake(g_cakedMe, b, dt);
    if (static bool bathed = false; g_cakedMe.m.wet > 0.95f && g_cakedMe.m.mud < 0.04f) { if (!bathed) bathed = g_wash = true; } else if (g_cakedMe.m.wet < 0.5f) bathed = false;
    // first person: a bit of it on the glass (lens.cpp)
    if (g_test.on && g_test.mud >= 0) LensDirt(dt * 0.6f);
    if (SoftOf(b.terrain) > 0) LensDirt(b.landing > 2 ? 0.7f : !b.air && b.rearDown ? dt * (0.55f * std::min(b.speed / 12.0f, 1.0f) + 0.9f * std::min(b.slide / 5.0f, 1.0f)) : 0.0f);
}

// the other riders near the camera: the same, from where they go
void EmitTheirs(const CamView& cv, float dt) {
    OtherRider r[8];
    const int n = CameraOthers(r, 8);
    for (Thrower& t : g_them) {
        bool here = false;
        for (int i = 0; i < n; ++i) here |= r[i].id == t.id;
        if (!here) t = {};
    }
    for (int i = 0; i < n; ++i) {
        Thrower* t = nullptr;
        for (Thrower& x : g_them) if (x.id == r[i].id) t = &x;
        if (!t) for (Thrower& x : g_them) if (!x.id) { t = &x; x.id = r[i].id; break; }
        if (!t) return;
        float d2 = 0, v[3];
        for (int k = 0; k < 3; ++k) { v[k] = t->known && dt > 0 ? (r[i].pos[k] - t->pos[k]) / dt : 0; t->pos[k] = r[i].pos[k]; d2 += (r[i].pos[k] - cv.pos[k]) * (r[i].pos[k] - cv.pos[k]); }
        const float fell = -t->vel[1], sp = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!t->known || sp > 3000) { t->known = true; std::memset(t->vel, 0, sizeof t->vel); t->ground = 0; t->wasAir = r[i].air; continue; }   // new, or put back on the track
        for (int k = 0; k < 3; ++k) t->vel[k] += (v[k] - t->vel[k]) * std::min(dt * 20, 1.0f);
        const float level = std::sqrt(t->vel[0] * t->vel[0] + t->vel[2] * t->vel[2]);
        Bike b;
        b.share = 0.6f * std::clamp(1.0f - std::sqrt(d2) / 1800.0f, 0.0f, 1.0f);
        if (b.share < 0.05f || level < 30) { t->wasAir = r[i].air; continue; }
        std::copy(t->vel, t->vel + 3, b.vel);
        const float up = t->vel[1] / level;
        b.back[0] = -t->vel[0] / level; b.back[1] = 0; b.back[2] = -t->vel[2] / level;
        b.side[0] = b.back[2]; b.side[1] = 0; b.side[2] = -b.back[0];
        b.slope = std::clamp(up, -1.5f, 1.5f);
        for (int k = 0; k < 3; ++k) { const float f = k == 1 ? (r[i].air ? 0 : b.slope) : -b.back[k]; b.rear[k] = r[i].pos[k] - f * 27; b.front[k] = r[i].pos[k] + f * 27; }
        if (!r[i].air && std::fabs(r[i].rear[0] - r[i].pos[0]) + std::fabs(r[i].rear[1] - r[i].pos[1]) + std::fabs(r[i].rear[2] - r[i].pos[2]) < 90) std::copy(r[i].rear, r[i].rear + 3, b.rear);
        b.id = r[i].id;
        b.air = r[i].air; b.rearDown = !b.air; b.terrain = r[i].terrain;
        b.speed = level / 39.37f; b.gas = 0.7f;
        if (t->wasAir && !b.air) b.landing = std::max(fell, 0.0f) / 39.37f;
        Throw(*t, b, dt);
        float pipe[2][3];
        int pipes = RiderPipes(r[i].pos, pipe);
        if (!pipes) { pipes = 1; for (int m = 0; m < 3; ++m) pipe[0][m] = b.rear[m] + b.back[m] * 2 + b.side[m] * 3 + (m == 1 ? 37 : 0); }
        Exhaust(*t, b, pipe, pipes, dt);
        Caked* c = nullptr;
        for (Caked& x : g_caked) if (x.id == b.id) c = &x;
        if (!c) for (Caked& x : g_caked) if (!x.id) { c = &x; break; }
        if (c) { c->id = b.id; std::copy_n(r[i].pos, 3, c->at); Cake(*c, b, dt); }
        if (!b.air && d2 < 420 * 420 && (r[i].pos[0] - cv.pos[0]) * cv.fwd[0] + (r[i].pos[2] - cv.pos[2]) * cv.fwd[2] > 40) LensDirt(dt * 1.6f);   // behind somebody
    }
}

void Move(float dt) {
    for (int i = 0; i < g_n;) {
        Grain& g = g_g[i];
        g.age += dt;
        if (g.age >= g.life) {
            if (g.puff) --g_puffs;
            if (g.smoke) --g_smoke;
            g = g_g[--g_n];
            continue;
        }
        const float drag = std::exp(-(g.puff ? 2.4f : 0.5f) * dt);
        for (float& v : g.v) v *= drag;
        if (!g.puff) g.v[1] -= 386.0f * dt;   // gravity, in/s2
        for (int k = 0; k < 3; ++k) g.p[k] += g.v[k] * dt;
        g.rot += g.spin * dt;
        if (!g.puff && g.v[1] < 0) {   // back on the ground: one small bounce, then it lies there a moment
            const float y = g.floor[0] + g.floor[1] * (g.p[0] - g.from[0]) + g.floor[2] * (g.p[2] - g.from[1]);
            if (g.water && g.p[1] < y) { g.life = 0; continue; }   // back in: gone (taken out by the next look at it)
            if (g.p[1] < y + 0.3f && g.p[1] > y - 24) {
                g.p[1] = y + 0.3f;
                if (g.down == 1 && g.mine && g_dug[0] + g_dug[1] + g_dug[2] > 0) { g.down = 2; LitterLand(g.p, g.size0, g_dug); }   // some stay
                if (!g.down) { g.v[1] *= -0.28f; g.v[0] *= 0.45f; g.v[2] *= 0.45f; }
                else { g.v[0] = g.v[1] = g.v[2] = g.spin = 0; }
                g.down = std::max<uint8_t>(g.down, 1);
            }
        }
        ++i;
    }
}

}  // namespace

bool DirtHardGround() { return HardZero(); }
bool DirtOn() {
    if (TestOff(kOffDirt)) return false;
    if (g_test.on && g_test.lightAB) return LightingOn();   // all of it on / off in turns
    if (g_test.on && g_test.dirt >= 0) return g_test.dirt > 0;
    return g_cfg.extraDirt;
}

void DirtFrame(IDirect3DDevice9* d) {
    static double last = 0;
    const float dt = std::clamp((float)(CameraGameClock() - last), 0.0f, 0.1f);
    last = CameraGameClock();
    // Another track, or put down somewhere else after a loading screen: clean bikes. Not after any second and a half without a picture: saving a
    // photo takes that long (user 2026-12-27: "going to photo mode and capturing it makes the mud reset").
    static DWORD ran = 0;
    static uint32_t level = 0;
    static bool gap = true, away = true;
    if (GetTickCount() - ran > 1500) gap = true;
    ran = GetTickCount();
    static float was[3] = {};
    if (GameInFrontEnd() || GameInPaddock()) {   // the menus' scenes: clean at once (user 2026-12-27: "after a race, the mud mechanic still is persistent while it should have been reset")
        if (!away) { away = true; CakeClean(); RutsClear("the menus"); if (g_test.on) Log("dirt test: clean bikes (menus)"); }
    } else if (D3DMATRIX w, v, p; LightingBike(w, v, p) && !PhotoFrozen()) {
        // from one picture to the next somewhere else, out of a menu: a race started again (without one: put back on the track after a fall)
        static DWORD menu = 0;
        if (GameMenuOpen()) menu = GetTickCount() | 1;
        const float jump = std::fabs(w._41 - was[0]) + std::fabs(w._42 - was[1]) + std::fabs(w._43 - was[2]);
        was[0] = w._41; was[1] = w._42; was[2] = w._43;
        const uintptr_t skate = *(uintptr_t*)0x6D2C28;
        const uint32_t now = skate ? *(uint32_t*)(skate + 0x408) : 0;
        const float far_ = std::fabs(w._41 - g_cakedMe.at[0]) + std::fabs(w._42 - g_cakedMe.at[1]) + std::fabs(w._43 - g_cakedMe.at[2]);
        static int phase = -1;
        const int phaseNow = GameRacePhase();
        const int phaseWas = phase;
        bool again = phaseNow < phase;   // the race's laps begin anew
        bool fresh = away || now != level || again || (gap && far_ > 900);   // the ruts': not after a fall
        // the flight over the track before a race: in the first lap that is all there is to tell a new start by
        static bool flight = false;
        if (CamView c; !(g_test.on && (std::strchr(g_test.script, 'v') || std::strchr(g_test.script, 'o') || std::strchr(g_test.script, 'D'))) && CameraView(c)) {
            const bool now2 = std::hypot(c.pos[0] - w._41, c.pos[2] - w._43) > 1500;
            if (now2 && !flight) again = true;
            flight = now2;
            static DWORD since = 0;   // the camera is only behind for a moment when the rider is put back on the track
            if (!now2) since = 0;
            else if (!since) since = GetTickCount() | 1;
            else if (since != 2 && GetTickCount() - since > 1200) { since = 2; fresh = true; }
        }
        if (g_test.on && phaseNow != phase) Log("dirt test: race phase %d -> %d", phase, phaseNow);
        phase = phaseNow;
        if (away || now != level || again || (gap && far_ > 900) || (jump > 300 && menu && GetTickCount() - menu < 4000)) {
            if (g_test.on) Log("dirt test: clean bikes (front end %d, level %08X -> %08X, gap %d, %.0f away)", away, level, now, gap, far_);
            TracksClear(); LightingGroundReset(); CakeClean();
        }
        if (fresh) RutsClear(away ? "out of the menus" : now != level ? "another track" : phaseNow < phaseWas ? "the race begun again" : gap && far_ > 900 ? "put elsewhere" : "a flight over the track");
        level = now;
        away = gap = false;
    }
    if (!d || !DirtOn() || GameInFrontEnd()) { TracksClear(); if (!d || !DirtOn()) RutsClear("switched off"); g_n = g_puffs = g_smoke = 0; g_landings = -1; g_me = {}; for (Thrower& t : g_them) t = {}; return; }
    D3DMATRIX world, view, proj;
    CamView cv;
    const bool bike = LightingBike(world, view, proj);
    const bool seen = CameraView(cv);
    static float cam[3], camV[3];                  // the camera's own way: clods streak by how they cross the picture
    if (!EngineGamePaused() && !PhotoFrozen()) {   // paused and in photo mode they hang in the air
        Move(dt);
        if (bike) EmitMine(world, dt);
        if (bike && seen) EmitTheirs(cv, dt);
        if (seen && dt > 0) {
            const float blend = 1 - std::pow(0.7f, dt * 60);
            for (int i = 0; i < 3; ++i) { const float v = (cv.pos[i] - cam[i]) / dt; cam[i] = cv.pos[i]; camV[i] += ((std::fabs(v) < 3000 ? v : 0) - camV[i]) * blend; }
        }
    }
    if (!g_n || !bike || !seen) return;
    IDirect3DTexture9* tex = Texture(d);
    if (!tex) return;
    // far to near isn't needed for clods; the puffs go first, under them
    static DirtVertex v[(kClods + kPuffs) * 6];
    float lit[3] = {1, 1, 1};
    if (LevelLight l; LightingLevel(l))
        for (int i = 0; i < 3; ++i) lit[i] = std::min(l.ambient[i] + l.sun[i] * 0.75f, 1.15f);
    // smoke is grey in any light: only a third of its colour (under Los Angeles' lamps it stood behind the bikes as a yellow glow)
    const float grey = lit[0] * 0.3f + lit[1] * 0.59f + lit[2] * 0.11f, smokeLit[3] = {std::min(grey + (lit[0] - grey) * 0.33f, 0.95f), std::min(grey + (lit[1] - grey) * 0.33f, 0.95f), std::min(grey + (lit[2] - grey) * 0.33f, 0.95f)};
    int n = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < g_n; ++i) {
            const Grain& g = g_g[i];
            if (g.puff != (pass == 0)) continue;
            const float t = g.age / g.life, q[3] = {g.p[0] - cv.pos[0], g.p[1] - cv.pos[1], g.p[2] - cv.pos[2]};
            const float z = q[0] * cv.fwd[0] + q[1] * cv.fwd[1] + q[2] * cv.fwd[2];
            if (z < 6) continue;
            float a = g.alpha * (g.puff ? std::min(t * (g.smoke ? 14 : 6), 1.0f) * (1 - t) * (g.smoke ? 1 - 0.35f * t : 1) : std::min((1 - t) * 5, 1.0f));
            a *= std::clamp((z - 24) / (g.puff ? 90.0f : 30.0f), 0.0f, 1.0f);   // not into the camera
            if (a < 0.01f) continue;
            const float h = (g.size0 + (g.size1 - g.size0) * std::sqrt(t)) * 0.5f;
            float c = std::cos(g.rot) * h, s = std::sin(g.rot) * h, c2 = c, s2 = s;   // along x, across it
            if (g.smoke) {   // one trail, no row of balls
                float x = 0, y = 0;
                for (int m = 0; m < 3; ++m) { const float rv = g.v[m] - camV[m]; x += rv * cv.right[m]; y += rv * cv.up[m]; }
                const float v2 = std::sqrt(x * x + y * y), l = h + std::min(v2 * 0.07f, 3.0f * h + 14);
                if (l > h * 1.1f) { a *= 0.50f + 0.50f * h / l; c = x / v2 * l; s = y / v2 * l; c2 = x / v2 * h; s2 = y / v2 * h; }
            }
            if (!g.puff) {   // a fast one is drawn long, the way it flies
                float x = 0, y = 0;
                for (int m = 0; m < 3; ++m) { const float rv = g.v[m] - camV[m]; x += rv * cv.right[m]; y += rv * cv.up[m]; }
                const float v2 = std::sqrt(x * x + y * y), reach = v2 * 0.013f;   // smeared, as a film does it
                if (reach > h * 0.35f) {
                    const float l = h + std::min(reach, 5.5f * h);
                    a *= 0.35f + 0.65f * h / l;   // the longer, the thinner
                    c = x / v2 * l; s = y / v2 * l; c2 = x / v2 * h * 0.85f; s2 = y / v2 * h * 0.85f;
                }
            }
            DWORD col = (DWORD)std::lround(std::min(a, 1.0f) * 255) << 24;
            for (int k = 0; k < 3; ++k) col |= (DWORD)std::clamp((int)std::lround(g.rgb[k] * (g.seen ? 1.0f : g.smoke ? smokeLit[k] : g.water ? 0.35f + 0.65f * lit[k] : lit[k])), 0, 255) << (16 - 8 * k);
            const bool soft = g.puff || g.water;
            const float u0 = g.smoke ? 0.5f : soft ? 0.25f : (g.shape & 1) * 0.125f, v0 = soft ? 0.0f : (g.shape >> 1) * 0.5f, du = g.smoke ? 0.5f : soft ? 0.25f : 0.125f, dv = soft ? 1.0f : 0.5f;
            DirtVertex k[4];
            static const float cx[4] = {-1, 1, -1, 1}, cy[4] = {1, 1, -1, -1};
            for (int j = 0; j < 4; ++j) {
                const float x = cx[j] * c - cy[j] * s2, y = cx[j] * s + cy[j] * c2;
                for (int m = 0; m < 3; ++m) k[j].p[m] = g.p[m] + cv.right[m] * x + cv.up[m] * y;
                k[j].c = col;
                k[j].u = u0 + du * (cx[j] * 0.5f + 0.5f);
                k[j].v = v0 + dv * (0.5f - cy[j] * 0.5f);
            }
            for (int j : {0, 1, 2, 2, 1, 3}) v[n++] = k[j];
        }
    if (n) PhotoFxDirtDraw(d, v, n / 3, tex, view, proj);
    if (g_test.on) {
        static DWORD at = GetTickCount();
        if (GetTickCount() - at > 5000) {
            at = GetTickCount();
            const DirtSample s = TerrainDirt();
            int near_ = 0; for (const Thrower& x : g_them) near_ += x.id != nullptr;
            OtherRider o[8];
            const int others = CameraOthers(o, 8);
            float me[3] = {};
            CameraRiderPos(me);
            Log("dirt test: ground colour %.0f %.0f %.0f (terrain %d), splashes %d, GPU guard %d", g_ground[0], g_ground[1], g_ground[2], g_groundTerrain, g_splashes, (int)RideBlurGuardCrowd());
            Log("dirt test: %d in the air (%d dust), %d thrown so far; terrain %d, speed %.1f, slide %.1f, landings %d, take-offs %d; bike y %.1f, rider y %.1f; %d others, the first: terrain %d air %d", g_n, g_puffs, g_made, s.terrain, s.speed, s.slide, s.landings, g_takeoffs, world._42, me[1], near_, others ? o[0].terrain : -9, others ? (int)o[0].air : -9);
        }
    }
}

bool DirtMud(const float at[3], bool mine, DirtMuck& out) {
    if (!DirtOn() || GameInFrontEnd() || GameInPaddock()) return false;
    const Caked* c = mine ? &g_cakedMe : nullptr;
    if (!mine) for (const Caked& x : g_caked) if (x.id && std::fabs(x.at[0] - at[0]) + std::fabs(x.at[1] - at[1]) + std::fabs(x.at[2] - at[2]) < 90) c = &x;
    if (!c) return false;
    out = c->m;
    if (g_test.on && g_test.mud >= 0) out.mud = g_test.mud;
    out.mud = std::pow(std::max(out.mud, 0.0f), 0.75f);   // the first splashes show
    return out.mud > 0;
}

void DirtWash() {
    if (!g_wash) return;
    g_wash = false;
    if (EngineScripts16()) { EngineRunScript("mtxe_wash"); if (g_test.on) Log("dirt test: the game's own dirt washed off"); }
}

float DirtDustOf(int terrain) { return SoilOf(terrain).dust; }

bool DirtGround(float (&rgb)[3]) {
    if (g_groundTerrain < 0 || !DirtOn()) return false;
    std::copy_n(g_ground, 3, rgb);
    return true;
}

void DirtLook(IDirect3DDevice9* d) {
    constexpr int W = 4, H = 3;
    static DWORD next = 0;
    static float uv[W * H * 2][2];   // (twice: as seen, and before our own shadows)
    static uint32_t got[W * H * 2];
    static int askedFor = -1;
    if (!d || !DirtOn() || PhotoActive()) return;
    const int r = PhotoFxSunProbe(d, nullptr, W, H * 2, got, 1);   // one under way?
    if (r == 1) return;
    if (r == 2) {
        struct C { int lum; float rgb[3]; } c[W * H];
        int n = 0;
        for (int i = 0; i < W * H; ++i) {
            if (uv[i][0] < 0 || (got[i] >> 24) >= 128) continue;   // not in the picture, or sky
            const int R = (got[i] >> 16) & 255, G = (got[i] >> 8) & 255, B = got[i] & 255;
            c[n++] = {R * 30 + G * 59 + B * 11, {(float)R, (float)G, (float)B}};
        }
        if (n >= 5) {   // the middle ones by brightness: no shadow, no tyre, no sign
            std::sort(c, c + n, [](const C& a, const C& b) { return a.lum < b.lum; });
            float m[3] = {};
            for (int i = n / 2 - 1; i <= n / 2 + 1; ++i) for (int k = 0; k < 3; ++k) m[k] += c[i].rgb[k] / 3;
            const float w = askedFor == g_groundTerrain ? 0.3f : 1.0f;
            for (int k = 0; k < 3; ++k) g_ground[k] += (m[k] - g_ground[k]) * w;
            g_groundTerrain = askedFor;
            float own[3] = {};
            int k = 0;
            for (int i = 0; i < W * H; ++i) {
                if (uv[i][0] < 0 || (got[i + W * H] >> 24) >= 128) continue;
                const uint32_t q = got[i + W * H];
                const int R = (q >> 16) & 255, G = (q >> 8) & 255, B = q & 255;
                c[k++] = {R * 30 + G * 59 + B * 11, {(float)R, (float)G, (float)B}};
            }
            if (k >= 5) {
                std::sort(c, c + k, [](const C& a, const C& b) { return a.lum < b.lum; });
                for (int i = k / 2 - 1; i <= k / 2 + 1; ++i) for (int j = 0; j < 3; ++j) own[j] += c[i].rgb[j] / 3;
            }
            LightingGround(m, k >= 5 ? own : m);
        }
    }
    const DWORD now = GetTickCount();
    CamView cv;
    D3DVIEWPORT9 vp{};
    d->GetViewport(&vp);
    if (now < next || !g_look.on || !vp.Height || !CameraView(cv)) return;
    next = now + 160;
    const float aspect = (float)vp.Width / vp.Height;
    for (int i = 0; i < W * H; ++i) {
        static const float kSide[W] = {-52, -30, 30, 52}, kBack[H] = {-6, 24, 58};
        float q[3], v[3];
        for (int k = 0; k < 3; ++k) q[k] = g_look.rear[k] + g_look.side[k] * kSide[i % W] + g_look.back[k] * kBack[i / W] - cv.pos[k];
        const float* ax[3] = {cv.right, cv.up, cv.fwd};
        for (int k = 0; k < 3; ++k) v[k] = q[0] * ax[k][0] + q[1] * ax[k][1] + q[2] * ax[k][2];
        uv[i][0] = uv[i][1] = -1;
        if (v[2] < 10) continue;
        const float x = 0.5f + 0.5f * v[0] / (v[2] * cv.tanX), y = 0.5f - 0.5f * v[1] * aspect / (v[2] * cv.tanX);
        if (x > 0.01f && x < 0.99f && y > 0.01f && y < 0.99f) { uv[i][0] = x; uv[i][1] = y; }
    }
    askedFor = g_look.terrain;
    std::copy_n(&uv[0][0], W * H * 2, &uv[W * H][0]);
    PhotoFxSunProbe(d, uv, W, H * 2, got, 1);
}

int DirtTakeoffs(unsigned long* at) { if (at) *at = g_takeoffAt; return g_takeoffs; }

void DirtRelease() { if (g_tex) g_tex->Release(); g_tex = nullptr; }
