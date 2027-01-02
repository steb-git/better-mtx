// Realistic Lighting (see lighting.h).
//  * Which part is being drawn: a rider and his bike are one model (component "model" of the rider, +0x210): geometries at
//    +0x10, their part names at +0xA0 (motox_rider_m_helmet, bike, ...), count +0x1A6. A geometry's meshes are at +0x40 /
//    +0x44, or in its instance's scene (+0x50, then +0x54: +0x1C / +0x20). A mesh's index buffers, one per level of
//    detail, at +0x50 (each +0xC the D3D buffer): the buffer bound at a draw tells the part.
//  * The game lights riders and bikes with real normals and one directional light (light 0) but no highlights. The second
//    draw keeps the game's vertices and matrices (the fixed-function vertex pipe), which hands PS_Gloss the normal and
//    the position in view space as texture coordinates.
#include "lighting.h"
#include "arms.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "config.h"
#include "dirt.h"
#include "fog.h"
#include "discord.h"
#include "log.h"
#include "looks.h"
#include "patches.h"
#include "photo_engine.h"
#include "photo_fx.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "sun.h"
#include "surface.h"
#include "test.h"
#include "water.h"
#include "shaders/photo_shaders.h"

namespace {

constexpr uint32_t Crc(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c;
}

// how much a part shines: x sun highlight, y reflection (clothes, skin and hair: not in here)
struct Shine { uint32_t name; float sun, reflect, rim = 0.5f; int part = 0; bool mine = false; float smooth = 0.95f, coat = 0; bool bike = false; };   // mine: the player only (his clothes)
constexpr Shine kShine[] = {
    {Crc("bike"), 1.0f, 1.0f, 0.5f, 0, false, 1, 0, true},
    {Crc("NPC_bike_LOD1"), 1.0f, 1.0f, 0.5f, 0, false, 1, 0, true},
    {Crc("rider_helmet"), 0.9f, 0.8f, 0.5f, 0, false, 1.1f, 1},
    {Crc("rider_Goggles"), 1.0f, 1.0f, 0.5f, 0, false, 1.2f, 1},
    {Crc("motox_rider_m_helmet"), 0.9f, 0.8f, 0.5f, 0, false, 1.1f, 1},
    {Crc("motox_rider_m_goggles"), 1.0f, 1.0f, 0.5f, 0, false, 1.2f, 1},
    {Crc("motox_rider_m_boots"), 0.45f, 0.35f, 0.5f, 0, false, 0.75f, 0.35f},
    {Crc("motox_rider_m_chest_pads"), 0.6f, 0.5f, 0.5f, 0, false, 0.85f, 0.6f},
    {Crc("motox_rider_m_elbow_pads"), 0.6f, 0.5f, 0.5f, kPartPads, false, 0.85f, 0.6f},
    {Crc("motox_rider_m_knee_pads"), 0.6f, 0.5f, 0.5f, 0, false, 0.85f, 0.6f},
    // cloth and skin: no shine, only the rim light
    {Crc("motox_rider_m_shirt"), 0.03f, 0.03f, 0.6f, kPartShirt, true},
    {Crc("motox_rider_m_chest"), 0.03f, 0.03f, 0.6f, kPartShirt, true},
    {Crc("body"), 0.03f, 0.03f, 0.45f, kPartShirt, true},
    {Crc("motox_rider_m_gloves"), 0.05f, 0.05f, 0.5f, kPartGloves, true},
    {Crc("motox_rider_m_pants"), 0.03f, 0.03f, 0.6f, 0, true},
};
constexpr uint32_t kGeomVt = 0x634BE0;

// index buffer -> its part's entry in kShine (open addressing; filled again every frame)
struct Slot { const void* ib; int shine; };
constexpr int kSlots = 1024;   // a power of two
Slot g_map[kSlots];
int g_mapped = 0;
unsigned Hash(const void* p) { return ((uintptr_t)p >> 4) * 2654435761u >> 22; }
void Put(const void* ib, int shine) {
    if (!ib || g_mapped > kSlots / 2) return;
    unsigned h = Hash(ib);
    while (g_map[h].ib && g_map[h].ib != ib) h = (h + 1) % kSlots;
    if (!g_map[h].ib) ++g_mapped;
    g_map[h] = {ib, shine};
}
int Get(const void* ib) {
    for (unsigned h = Hash(ib); g_map[h].ib; h = (h + 1) % kSlots)
        if (g_map[h].ib == ib) return g_map[h].shine;
    return -1;
}

void MapModel(uint8_t* rider, bool mine) {
    static constexpr uint32_t kModel = Crc("model");
    uint8_t* comp = ((uint8_t*(__thiscall*)(void*, uint32_t))0x41C8E0)(rider, kModel);
    uint8_t* model = comp ? *(uint8_t**)(comp + 0x210) : nullptr;
    if (!model) return;
    const int n = std::min<int>(*(const short*)(model + 0x1A6), 36);
    for (int i = 0; i < n; ++i) {
        const uint32_t name = *(const uint32_t*)(model + 0xA0 + i * 4);
        int shine = -1;
        for (int k = 0; k < (int)std::size(kShine); ++k) if (kShine[k].name == name) shine = k;
        const uint8_t* g = *(uint8_t* const*)(model + 0x10 + i * 4);
        if (shine >= 0 && kShine[shine].mine && !mine) shine = -1;
        if (shine < 0 || !g || *(const uint32_t*)g != kGeomVt) continue;
        uint8_t* const* mesh = *(uint8_t* const* const*)(g + 0x40);
        int count = *(const int*)(g + 0x44);
        if (!mesh) {
            const uint8_t* inst = *(uint8_t* const*)(g + 0x50);
            const uint8_t* scene = inst ? *(uint8_t* const*)(inst + 0x54) : nullptr;
            if (!scene) continue;
            mesh = *(uint8_t* const* const*)(scene + 0x1C);
            count = *(const int*)(scene + 0x20);
        }
        if (!mesh || count <= 0 || count > 256) continue;
        for (int m = 0; m < count; ++m) {
            const uint8_t* me = mesh[m];
            if (!me) continue;
            for (int lod = 0; lod < 8; ++lod) {
                const uint8_t* ib = *(uint8_t* const*)(me + 0x50 + lod * 4);
                if (!ib) break;
                Put(*(void* const*)(ib + 0xC), shine);
            }
        }
    }
}

IDirect3DDevice9* g_dev = nullptr;
IDirect3DPixelShader9* g_ps = nullptr;
bool g_failed = false;
bool g_on = false;           // this world
bool g_have = false;         // the matrices and the light below are this frame's
bool g_haveLight = false;
LevelLight g_light;
D3DMATRIX g_world, g_view, g_proj;
float g_c[5][4];             // PS_Gloss's constants for this frame (c0's w and c2's w per part)
int g_glossDraws = 0;

// ---- background test: GPU time of the world and of the pass over it --------------------------------------------
struct Timer { IDirect3DQuery9 *dis = nullptr, *freq = nullptr, *t[5] = {}; bool pending = false, on = false, lit = false; int turn = -1; };
Timer g_t[4];
int g_tNext = 0;
Timer* g_tNow = nullptr;
bool g_tFail = false;
// for the 60 fps guard (ride_blur.cpp), also outside tests: the four parts from the world to the finished picture. Now and then the
// card waits for the screen inside one of them (30 ms of nothing), so each part counts by its quicker frames: the
// world, where most waits fall and whose own time hardly changes, by nearly its quickest, the others by the fifth from below.
std::vector<float> g_tSeg[4];
std::vector<float> g_tWorld[2], g_tPass[2], g_tDirt[2], g_tAfter[2], g_tFrame[2];   // off / on: world, light pass, dirt and sun, everything after the world
float Mid(std::vector<float>& v, float at = 0.5f) {   // the middle one: a few stalled frames don't move it
    if (v.empty()) return 0;
    const size_t k = std::min((size_t)(v.size() * at), v.size() - 1);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}
// cost=: the effects off in turns, 0.7 s each; the frame's and the graphics card's time (middle of what was measured)
struct Cost { const char* name; unsigned off; std::vector<float> ms, gpu; };
Cost g_cost[] = {{"all on", 0}, {"no fog", kOffFog}, {"no floodlights", kOffArena}, {"no water", kOffWater}, {"no occlusion", kOffAo}, {"no light pass", kOffLight}, 
    {"no blur", kOffBlur}, {"no gloss", kOffGloss}, {"no surface", kOffSurface}, {"no clods", kOffClods}, {"old filter", kOffFilter}, {"no edges", kOffEdges}, {"no sun shadows", kOffShade}, {"hard leaves", kOffLeaves}, {"no soft shadow", kOffShadow}, {"no vignette", kOffVig}, {"no ruts", kOffRuts}, {"no dirt", kOffDirt | kOffTracks}, {"no looks", kOffLooks}, {"game alone", ~0u}};
int g_costNow = 0;
bool g_costCount = false;
// cost=32 (+2 riding): one effect off, all on, the next one off, all on ...; each only against the two "all on" beside it, so that a changing picture counts little.
// "nothing" changes nothing: what it seems to save is the error.
struct Pair { const char* name; unsigned off; std::vector<float> card, frame; };
Pair g_pair[] = {{"nothing", 0}, {"light pass", kOffLight}, {"speed blur", kOffBlur}, {"surface detail", kOffSurface}, {"sun shadows", kOffShade}, {"ground fog", kOffFog}, {"occlusion", kOffAo}, {"ruts", kOffRuts | kOffClodsLaid},
    {"dirt, tracks", kOffDirt | kOffTracks | kOffClods}, {"smooth edges", kOffEdges}, {"soft shadow", kOffShadow}, {"water", kOffWater}, {"gloss", kOffGloss}, {"contrast, vignette", kOffPunch | kOffVig}, {"all of them", ~0u}};
int g_turn = -1;                          // the turn now, even: all on
bool g_turnCount = false;
struct Turn { std::vector<float> card, frame; } g_turns[3];   // by turn % 3
void TimerPoll() {
    for (Timer& q : g_t) {
        if (!q.pending) continue;
        BOOL dis = TRUE;
        UINT64 f = 0, t[5] = {};
        if (q.dis->GetData(&dis, sizeof dis, 0) != S_OK || q.freq->GetData(&f, sizeof f, 0) != S_OK) continue;
        bool all = true;
        for (int i = 0; i < 5; ++i) all = all && q.t[i]->GetData(&t[i], sizeof t[i], 0) == S_OK;
        if (!all) continue;
        q.pending = false;
        if (dis || !f || t[1] < t[0] || t[2] < t[1] || t[3] < t[2] || t[4] < t[3]) continue;
        if (g_tSeg[0].size() < 600) for (int i = 0; i < 4; ++i) g_tSeg[i].push_back((float)((double)(t[i + 1] - t[i]) * 1000.0 / (double)f));
        if (!g_test.on) continue;
        if (q.turn >= 0 && q.turn > g_turn - 2) g_turns[q.turn % 3].card.push_back((float)((double)(t[4] - t[0]) * 1000.0 / (double)f));
        if (g_test.cost && !(g_test.cost & 32) && g_costCount) g_cost[g_costNow].gpu.push_back((float)((double)(t[4] - t[0]) * 1000.0 / (double)f));
        g_tWorld[q.lit].push_back((float)((double)(t[1] - t[0]) * 1000.0 / (double)f));
        g_tDirt[q.lit].push_back((float)((double)(t[2] - t[1]) * 1000.0 / (double)f));
        g_tPass[q.lit].push_back((float)((double)(t[3] - t[2]) * 1000.0 / (double)f));
        g_tAfter[q.lit].push_back((float)((double)(t[4] - t[1]) * 1000.0 / (double)f));
    }
}
}  // namespace
void LightingCostFrame() {
    static DWORD from = 0, told = 0;
    static bool done = false;
    if (done) return;
    static LARGE_INTEGER f{}, was{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const float ms = (float)((double)(now.QuadPart - was.QuadPart) * 1000.0 / f.QuadPart);
    was = now;
    const DWORD t = GetTickCount(), start = g_test.t0 + (g_test.rideAt + g_test.costFrom) * 1000, turn = g_test.costTurn ? g_test.costTurn : g_test.costFor ? 350 : 700;
    static int frames = 0;
    if (t < start) return;
    if (g_test.cost & 32) {
        constexpr int n = (int)std::size(g_pair);
        if (g_turnCount) g_turns[g_turn % 3].frame.push_back(ms);
        if (!told) told = t;
        if (g_turn < 0 || t - from > 330) {
            // the turn before the one now ending has all its card times by now: compare it with those beside it
            if (const int was2 = g_turn - 1; was2 > 0 && (was2 & 1)) {
                Turn &a = g_turns[(was2 - 1) % 3], &b = g_turns[was2 % 3], &c = g_turns[(was2 + 1) % 3];
                Pair& p = g_pair[(was2 / 2) % n];
                if (a.card.size() > 2 && b.card.size() > 2 && c.card.size() > 2) p.card.push_back((Mid(a.card) + Mid(c.card)) * 0.5f - Mid(b.card));
                if (a.frame.size() > 2 && b.frame.size() > 2 && c.frame.size() > 2) p.frame.push_back((Mid(a.frame) + Mid(c.frame)) * 0.5f - Mid(b.frame));
            }
            ++g_turn; from = t;
            g_turns[g_turn % 3] = {};
            g_test.off = g_turn & 1 ? g_pair[(g_turn / 2) % n].off : 0;
        }
        g_turnCount = t - from > 110;
        if (t - told < (g_test.costFor ? g_test.costFor : 40) * 1000u) return;
        done = true; g_turnCount = false; g_test.off = 0;
        for (Pair& p : g_pair) if (!p.card.empty() && !p.frame.empty())
            Log("cost pair: %-20s card %.2f ms (half of them %.2f to %.2f), frame %.2f ms (%.2f to %.2f), %d times", p.name, Mid(p.card), Mid(p.card, 0.25f), Mid(p.card, 0.75f), Mid(p.frame), Mid(p.frame, 0.25f), Mid(p.frame, 0.75f), (int)p.card.size());
        return;
    }
    if (!from) from = told = t;
    if (g_costCount) g_cost[g_costNow].ms.push_back(ms);
    ++frames;
    if (t - from > turn && g_test.costTurn) { Log("cost turn: %s, %d frames before", g_cost[(g_costNow + 1) % (int)std::size(g_cost)].name, frames); frames = 0; }
    if (t - from > turn) { from = t; do g_costNow = (g_costNow + 1) % (int)std::size(g_cost); while ((g_test.cost & 16) ? g_cost[g_costNow].off && g_cost[g_costNow].off != kOffRuts : (g_test.cost & 8) && g_cost[g_costNow].off && !(g_cost[g_costNow].off != ~0u && (g_cost[g_costNow].off & (kOffAo | kOffClods | kOffFilter)))); g_test.off = g_cost[g_costNow].off; }
    g_costCount = t - from > (turn < 700 ? 100u : 150u);
    if (t - told < (g_test.costFor ? g_test.costFor : g_test.quitAfter - g_test.rideAt - g_test.costFrom - 3) * 1000u) return;
    done = true;
    g_test.off = 0;
    for (Cost& c : g_cost) if (!c.ms.empty())
        Log("cost: %-16s %5d frames, middle %.2f ms, 90 %% under %.2f, worst %.1f; GPU middle %.2f ms, a quarter under %.2f", c.name, (int)c.ms.size(), Mid(c.ms), Mid(c.ms, 0.9f), Mid(c.ms, 1.0f), Mid(c.gpu), Mid(c.gpu, 0.25f));
}
namespace {
void TimerBegin(IDirect3DDevice9* d) {
    g_tNow = nullptr;
    if (g_tFail) return;
    TimerPoll();
    if (g_test.on) {
        static LARGE_INTEGER f{}, was{};
        if (!f.QuadPart) QueryPerformanceFrequency(&f);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const float ms = (float)((double)(now.QuadPart - was.QuadPart) * 1000.0 / f.QuadPart);
        was = now;
        if (ms < 100) g_tFrame[g_test.sunAB || g_test.surfAB ? (GetTickCount() / 2000) % 2 != 0 : g_on].push_back(ms);
    }
    static DWORD at = GetTickCount() + 10000;
    if (g_test.on && GetTickCount() > at) {
        at = GetTickCount() + 10000;
        for (int k = 0; k < 2; ++k) {
            const int n = (int)g_tFrame[k].size(), late = (int)std::count_if(g_tFrame[k].begin(), g_tFrame[k].end(), [](float x) { return x > 25; });
            if (n) Log("lighting test (10 s): %s, %d frames, middle %.2f ms, %d late; GPU (middle) world %.3f ms, dirt + sun %.3f, light pass %.3f (a tenth under %.3f), all after the world %.3f (a tenth under %.3f, 90 %% under %.3f), %d shiny draws", k ? "on" : "off", n,
                       Mid(g_tFrame[k]), late, Mid(g_tWorld[k]), Mid(g_tDirt[k]), Mid(g_tPass[k]), Mid(g_tPass[k], 0.1f), Mid(g_tAfter[k]), Mid(g_tAfter[k], 0.1f), Mid(g_tAfter[k], 0.9f), g_glossDraws);
            g_tWorld[k].clear(); g_tPass[k].clear(); g_tDirt[k].clear(); g_tAfter[k].clear(); g_tFrame[k].clear();
        }
    }
    Timer& q = g_t[g_tNext];
    if (q.pending) return;
    if (!q.dis) {
        bool ok = SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &q.dis)) && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &q.freq));
        for (int i = 0; i < 5; ++i) ok = ok && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.t[i]));
        if (!ok) { g_tFail = true; return; }
    }
    g_tNext = (g_tNext + 1) % 4;
    q.dis->Issue(D3DISSUE_BEGIN);
    q.t[0]->Issue(D3DISSUE_END);
    q.lit = g_test.sunAB || g_test.surfAB ? (GetTickCount() / 2000) % 2 != 0 : g_on;
    q.turn = g_turnCount ? g_turn : -1;
    g_tNow = &q;
}

void Norm(float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-6f) for (int i = 0; i < 3; ++i) v[i] /= l;
}
void Rotate(const D3DMATRIX& m, const float w[3], float out[3]) {   // a direction into view space
    for (int j = 0; j < 3; ++j) out[j] = w[0] * m.m[0][j] + w[1] * m.m[1][j] + w[2] * m.m[2][j];
    Norm(out);
}

}  // namespace

bool LightingOn() {
    if (g_failed) return false;
    if (TestOff(kOffLight)) return false;
    if (g_test.on && g_test.lightAB) return (GetTickCount() / 2000) % 2 != 0;   // background test: on / off every 2 s
    if (g_test.on && g_test.lighting >= 0) return g_test.lighting > 0;
    return g_cfg.lighting == Config::Lighting::Better;
}

void LightingWorldBegin(IDirect3DDevice9* d) {
    g_have = false;
    g_on = LightingOn() && d && PhotoFxDepthBound();
    if (d) TimerBegin(d);
    static int was = -1;
    if (g_test.on && g_test.lightAB && was != (int)g_on) { was = g_on; Log("lighting test: now %s", g_on ? "on" : "off"); }
    g_glossDraws = 0;
    auto map = [] {
        for (Slot& s : g_map) s = {};
        g_mapped = 0;
        void* riders[8];
        float at[8][3];
        const int n = CameraRiderObjects(riders, 8), m = CameraRiderPositions(at, 8);
        CamView cv;
        const bool seen = CameraView(cv);
        for (int i = 0; i < n; ++i) {
            // the shine of a rider far away isn't seen, and in a race's first seconds the processor has no time for it
            // (it goes a good way behind where it comes, or a rider keeping that distance flickers)
            static bool shines[8] = {};
            if (i && seen && i < m) {
                const float away = std::hypot(at[i][0] - cv.pos[0], at[i][2] - cv.pos[2]), reach = RideBlurGuardLite() && n > 4 ? 260.0f : 900.0f;
                shines[i] = away < (shines[i] ? reach * 1.3f : reach);
                if (!shines[i]) continue;
            }
            MapModel((uint8_t*)riders[i], i == 0);
        }
    };
    if (!g_on) { if (CameraFirstPerson() || DirtOn()) map(); return; }
    if (g_dev != d) {   // first use, or a new device after a display change
        g_ps = nullptr;
        g_dev = d;
        if (FAILED(d->CreatePixelShader(kPsGloss, &g_ps))) {
            g_ps = nullptr;
            g_failed = true;
            g_on = false;
            Log("realistic lighting: this graphics card can't run it, off");
            return;
        }
    }
    map();
}

bool LightingBikeMesh(IDirect3DDevice9* d) {
    IDirect3DIndexBuffer9* ib = nullptr;
    if (!g_mapped || FAILED(d->GetIndices(&ib)) || !ib) return false;
    ib->Release();
    const int k = Get(ib);
    return k >= 0 && kShine[k].bike;
}

int LightingPart(IDirect3DDevice9* d) {
    IDirect3DIndexBuffer9* ib = nullptr;
    if (!g_mapped || FAILED(d->GetIndices(&ib)) || !ib) return 0;
    ib->Release();
    const int k = Get(ib);
    return k < 0 ? 0 : kShine[k].part;
}

namespace {
struct { float bestOwn = 0, fOwn = 1, best = 0, bestRgb[3] = {1, 1, 1}, f = 1, tint[3] = {1, 1, 1}, lum = 0, rgb[3] = {}; } g_place;
float g_back[3] = {};        // the light the ground sends back to him
float Lum(const float c[3]) { return c[0] * 0.3f + c[1] * 0.59f + c[2] * 0.11f; }
D3DLIGHT9 g_lightWas, g_lightOurs;
DWORD g_ambientOurs = 0;
DWORD g_ambientWas = 0;
bool g_shaded = false;
float g_floor = 0;
bool g_floorKnown = false;
float g_pocket = 0;          // how much he stands in a pocket of light 0..1 (looks.h)
float Smooth(float a, float b, float x) { x = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return x * x * (3 - 2 * x); }
}  // namespace
void LightingGroundReset() { g_place = {}; ArmsForget(); SkyForget(); FogReset(); g_floorKnown = false; }
void LightingGround(const float rgb[3], const float own[3]) {
    const float lum = std::max(rgb[0] * 0.3f + rgb[1] * 0.59f + rgb[2] * 0.11f, 1.0f);
    auto& g = g_place;
    for (int i = 0; i < 3; ++i) g.rgb[i] += (rgb[i] - g.rgb[i]) * (g.lum > 0 ? 0.3f : 1.0f);
    g.lum += (lum - g.lum) * (g.lum > 0 ? 0.3f : 1.0f);
    if (lum > g.best) g.best = g.best > 0 ? g.best + (lum - g.best) * 0.12f : lum;
    else g.best *= 0.9996f;   // 6 a second: half after 5 minutes
    const float part = lum / g.best;
    for (int i = 0; i < 3; ++i) if (part > 0.7f) g.bestRgb[i] += (rgb[i] / lum - g.bestRgb[i]) * 0.1f;
    const float f = 0.36f + 0.64f * Smooth(0.14f, 0.60f, part);
    g.f += (f - g.f) * 0.22f;
    // what the level itself has painted: the riders get our own shadows place by place (PS_SunRider), not all over a second time
    const float lo = std::max(Lum(own), 1.0f);
    if (lo > g.bestOwn) g.bestOwn = g.bestOwn > 0 ? g.bestOwn + (lo - g.bestOwn) * 0.12f : lo; else g.bestOwn *= 0.9996f;
    g.fOwn += (0.36f + 0.64f * Smooth(0.14f, 0.60f, lo / g.bestOwn) - g.fOwn) * 0.22f;
    for (int i = 0; i < 3; ++i) {   // coloured lamps
        const float c = std::clamp(rgb[i] / lum / std::max(g.bestRgb[i], 0.2f), 0.45f, 1.9f), t = 1 + (c - 1) * std::min((1 - f) * 1.4f, 0.85f);
        g.tint[i] += (t - g.tint[i]) * 0.22f;
    }
    static DWORD told = 0;
    if (g_test.on && GetTickCount() - told > 1000) { told = GetTickCount(); Log("place test: ground %.0f of %.0f, light %.2f, tint %.2f %.2f %.2f, shadow %.2f", lum, g.best, g.f, g.tint[0], g.tint[1], g.tint[2], LightingShadow()); }
}
// The light round the rider (user 2026-12-27: "There are some parts of the race where the rider can look too dark, can we make the light bounce off to
// the rider dynamically"): what the ground under him sends back, in its own colour, partly that of the brightest ground seen here, so a shadow
// isn't the end of it. And no less light from all around than such ground speaks for: Los Angeles lights its riders with half of what it has
// painted on its track.
float PlaceF() { return PhotoFxRiderLit() ? g_place.fOwn : g_place.f; }
float SkyPart() { return 0.62f + 0.38f * PlaceF(); }
void AroundHim(const float sky[3], float least[3]) {
    const float seen = g_place.best / 255;
    for (int i = 0; i < 3; ++i) {
        const float hue = 1 + (g_place.bestRgb[i] - 1) * 0.4f;
        g_back[i] = seen > 0 ? std::min((0.6f * (g_place.rgb[i] + (g_place.lum - g_place.rgb[i]) * 0.6f) / 255 + 0.4f * seen * hue) * 1.10f, 0.6f) : sky[i] * 0.5f;
        least[i] = std::max(sky[i], std::min(seen * 0.95f, 0.30f));
    }
}
bool LightingShadeBegin(IDirect3DDevice9* d) {   // stays on until LightingShadeEnd; asked again for every draw
    if (g_shaded) {
        D3DLIGHT9 l;
        DWORD a = 0;
        if (SUCCEEDED(d->GetLight(0, &l)) && !std::memcmp(&l, &g_lightOurs, sizeof l) && SUCCEEDED(d->GetRenderState(D3DRS_AMBIENT, &a)) && a == g_ambientOurs) return true;
        if (a != g_ambientOurs) {} else d->SetRenderState(D3DRS_AMBIENT, g_ambientWas);   // the game set a new light: from that one
    }
    g_shaded = false;
    if (!g_on || TestOff(kOffLooks) || GameCloseUpMenu()) return false;
    BOOL on = FALSE;
    if (FAILED(d->GetLightEnable(0, &on)) || !on || FAILED(d->GetLight(0, &g_lightWas)) || g_lightWas.Type != D3DLIGHT_DIRECTIONAL) return false;
    d->GetRenderState(D3DRS_AMBIENT, &g_ambientWas);
    // in the open: a little more from the sun, a little less from everywhere, so the model's own shaded side shows ("shadows ... more pronounced")
    const float f = PlaceF(), sun = 1.07f * f * f * (1 + 0.9f * g_pocket), sky = 0.84f * SkyPart();
    float amb0[3], least[3];
    for (int i = 0; i < 3; ++i) amb0[i] = ((g_ambientWas >> (16 - 8 * i)) & 0xFF) / 255.0f;
    AroundHim(amb0, least);
    const bool ours = SurfaceOn();   // then the shaders have the ground's light, from below; else a part of it from everywhere
    D3DLIGHT9 l = g_lightWas;
    l.Diffuse.r *= sun * g_place.tint[0]; l.Diffuse.g *= sun * g_place.tint[1]; l.Diffuse.b *= sun * g_place.tint[2];
    DWORD amb = g_ambientWas & 0xFF000000;
    for (int i = 0; i < 3; ++i) amb |= (DWORD)std::clamp((least[i] * sky * g_place.tint[i] + (ours ? 0.0f : g_back[i] * 0.25f)) * 255, 0.0f, 255.0f) << (16 - 8 * i);
    d->SetLight(0, &l);
    d->SetRenderState(D3DRS_AMBIENT, amb);
    g_lightOurs = l;
    g_ambientOurs = amb;
    g_shaded = true;
    return true;
}
void LightingShadeEnd(IDirect3DDevice9* d) {
    if (!g_shaded) return;
    g_shaded = false;
    d->SetLight(0, &g_lightWas);
    d->SetRenderState(D3DRS_AMBIENT, g_ambientWas);
}
float LightingShadow() {
    if (!g_on || TestOff(kOffLooks) || g_place.lum <= 0) return -1;
    // the brighter the ground, the deeper the shadow (user 2026-12-27: "so it depends on the intensity of the light")
    const float t = Smooth(0.36f, 1.0f, g_place.f) * (0.65f + 0.35f * std::min(g_place.lum / 130.0f, 1.0f));
    return 0.80f - 0.36f * t;
}

bool LightingRiderPart(IDirect3DDevice9* d, const D3DMATRIX& world, bool mine, SurfacePart& out) {
    if (!g_on || !g_have || TestOff(kOffGloss)) return false;
    IDirect3DIndexBuffer9* ib = nullptr;
    if (FAILED(d->GetIndices(&ib)) || !ib) return false;
    ib->Release();
    const int k = Get(ib);
    // The rider has no bumps at all, only a soft shine by his roughness maps (user 2026-12-27: "just not put any depthmapping onto the rider itself at
    // all and use roughness map instead so it reflects light").
    out.bump = 0;
    if (k < 0) { out.sun = 0.24f; out.reflect = 0.30f; out.rim = 0.45f; out.smooth = 0.42f; }   // skin, hair, the others' clothes
    else {
        const Shine& s = kShine[k];
        out.sun = s.sun; out.reflect = s.reflect; out.rim = s.rim; out.smooth = s.smooth; out.coat = s.coat; out.bike = s.bike;
        if (s.bike) out.bump = 0.5f;
        else if (s.sun < 0.1f) { out.sun = 0.30f; out.reflect = 0.35f; out.rim = 0.65f; out.smooth = s.part == kPartGloves ? 0.55f : 0.45f; }   // cloth
    }

    // the light: the level's own, or what the ground says there is (Los Angeles has painted floodlights and tells its riders of hardly any)
    const float f = g_shaded ? PlaceF() : 1, seen = g_place.best / 255, sunUp = std::max(1.0f, std::min(seen * 1.3f, 0.5f) / std::max(Lum(g_c[1]), 0.05f)), skyUp = std::max(1.0f, std::min(seen * 1.3f, 0.6f) / std::max(Lum(g_c[2]), 0.05f));
    if (!g_shaded) { float least[3]; AroundHim(g_c[2], least); }
    float low[3], high[3], hue[3];   // the sky mirrored in him has the picture's colour
    SkySeen(low, high, g_c[2]);
    for (int i = 0; i < 3; ++i) hue[i] = 0.4f + 0.6f * std::min(high[i] / std::max(Lum(high), 0.05f), 1.6f);
    for (int i = 0; i < 3; ++i) {
        const float t = g_shaded ? g_place.tint[i] : 1;
        out.sunCol[i] = g_c[1][i] * sunUp * f * f * t * (1 + 0.5f * g_pocket);
        out.sky[i] = g_c[2][i] * skyUp * (g_shaded ? SkyPart() : 1) * t * hue[i];
        out.ground[i] = g_back[i];
    }
    const float at[3] = {world._41, world._42, world._43};
    if (GameCloseUpMenu()) return true;
    if (!out.bike) out.byTexture = 3.0f;
    if (DirtMuck m; DirtMud(at, mine, m)) { out.mud = m.mud; out.wet = m.wet; std::copy_n(m.rgb, 3, out.mudCol); }
    float ax[3][4];   // the bike's own axes in view space, inches along it, up from the ground and across
    for (int a = 0; a < 3; ++a) {
        Rotate(g_view, world.m[2 - a], ax[a]);
        ax[a][3] = 0;
        for (int j = 0; j < 3; ++j) ax[a][3] -= ax[a][j] * (at[0] * g_view.m[0][j] + at[1] * g_view.m[1][j] + at[2] * g_view.m[2][j] + g_view.m[3][j]);
    }
    for (int j = 0; j < 4; ++j) {
        out.space[0][j] = (ax[0][j] + ax[2][j] * 0.62f) / 25;
        out.space[1][j] = (ax[1][j] + ax[2][j] * 0.41f) / 25;
        out.space[2][j] = ax[1][j] * -0.031f + (j == 3 ? 1.30f : 0);
    }
    return true;
}

void LightingCapture(IDirect3DDevice9* d, const D3DMATRIX& world) {
    if (g_have) return;
    if (FAILED(d->GetTransform(D3DTS_VIEW, &g_view)) || FAILED(d->GetTransform(D3DTS_PROJECTION, &g_proj))) return;
    g_world = world;
    BOOL on = FALSE;
    D3DLIGHT9 l{};
    if (SUCCEEDED(d->GetLightEnable(0, &on)) && on && SUCCEEDED(d->GetLight(0, &l)) && l.Type == D3DLIGHT_DIRECTIONAL) {
        DWORD amb = 0;
        d->GetRenderState(D3DRS_AMBIENT, &amb);
        g_light.toSun[0] = -l.Direction.x; g_light.toSun[1] = -l.Direction.y; g_light.toSun[2] = -l.Direction.z;
        Norm(g_light.toSun);
        g_light.sun[0] = l.Diffuse.r; g_light.sun[1] = l.Diffuse.g; g_light.sun[2] = l.Diffuse.b;
        for (int i = 0; i < 3; ++i) g_light.ambient[i] = ((amb >> (16 - 8 * i)) & 0xFF) / 255.0f;
        if (!g_haveLight) Log("realistic lighting: sun towards %.2f %.2f %.2f, colour %.2f %.2f %.2f, sky %.2f %.2f %.2f", g_light.toSun[0], g_light.toSun[1],
                              g_light.toSun[2], g_light.sun[0], g_light.sun[1], g_light.sun[2], g_light.ambient[0], g_light.ambient[1], g_light.ambient[2]);
        g_haveLight = true;
    }
    if (!g_haveLight) return;
    g_have = true;
    const float up[3] = {0, 1, 0};
    Rotate(g_view, g_light.toSun, g_c[0]);
    for (int i = 0; i < 3; ++i) { g_c[1][i] = g_light.sun[i]; g_c[2][i] = g_light.ambient[i]; }
    Rotate(g_view, up, g_c[3]);
    g_c[1][3] = 0;
    g_c[3][3] = 1.6f;   // bumps from the texture (roughness)
}

void LightingGloss(IDirect3DDevice9* d, DrawIndexed_t draw, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims) {
    if (!g_on || !g_have || !g_ps || TestOff(kOffGloss)) return;
    IDirect3DIndexBuffer9* ib = nullptr;
    if (FAILED(d->GetIndices(&ib)) || !ib) return;
    ib->Release();
    const int k = Get(ib);
    if (k < 0) return;
    UINT tw = 128, th = 128;
    IDirect3DBaseTexture9* bt = nullptr;
    if (FAILED(d->GetTexture(0, &bt)) || !bt) return;
    if (bt->GetType() == D3DRTYPE_TEXTURE) {
        D3DSURFACE_DESC sd;
        if (SUCCEEDED(((IDirect3DTexture9*)bt)->GetLevelDesc(0, &sd))) { tw = std::max(sd.Width, 1u); th = std::max(sd.Height, 1u); }
    }
    bt->Release();
    static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC,
                                             D3DRS_FOGENABLE, D3DRS_COLORWRITEENABLE};
    static const DWORD kSet[] = {TRUE, D3DBLEND_ONE, D3DBLEND_ONE, D3DBLENDOP_ADD, FALSE, D3DCMP_LESSEQUAL, FALSE, 0x7};
    constexpr int nRs = (int)std::size(kRs);
    DWORD rs[nRs], ts[2][2];
    D3DMATRIX tm[2];
    IDirect3DPixelShader9* ps = nullptr;
    float pc[20];
    for (int i = 0; i < nRs; ++i) d->GetRenderState(kRs[i], &rs[i]);
    for (DWORD s = 0; s < 2; ++s) {
        d->GetTextureStageState(s + 1, D3DTSS_TEXCOORDINDEX, &ts[s][0]);
        d->GetTextureStageState(s + 1, D3DTSS_TEXTURETRANSFORMFLAGS, &ts[s][1]);
        d->GetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE1 + s), &tm[s]);
    }
    d->GetPixelShader(&ps);
    d->GetPixelShaderConstantF(0, pc, 5);

    for (int i = 0; i < nRs; ++i) if (rs[i] != kSet[i]) d->SetRenderState(kRs[i], kSet[i]);
    static const D3DMATRIX kId = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    static const DWORD kGen[2] = {D3DTSS_TCI_CAMERASPACENORMAL, D3DTSS_TCI_CAMERASPACEPOSITION};
    for (DWORD s = 0; s < 2; ++s) {
        d->SetTextureStageState(s + 1, D3DTSS_TEXCOORDINDEX, kGen[s] | (s + 1));
        d->SetTextureStageState(s + 1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT3);
        d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE1 + s), &kId);
    }
    g_c[0][3] = kShine[k].sun;
    g_c[2][3] = kShine[k].reflect;
    g_c[4][0] = 1.0f / tw; g_c[4][1] = 1.0f / th; g_c[4][2] = kShine[k].rim; g_c[4][3] = 0;
    d->SetPixelShader(g_ps);
    float c[5][4];
    std::copy(&g_c[0][0], &g_c[0][0] + 20, &c[0][0]);
    if (g_shaded) for (int i = 0; i < 3; ++i) { c[1][i] *= PlaceF() * PlaceF() * g_place.tint[i]; c[2][i] *= SkyPart() * g_place.tint[i]; }
    d->SetPixelShaderConstantF(0, &c[0][0], 5);
    draw(d, t, base, minIdx, nv, start, prims);
    ++g_glossDraws;

    d->SetPixelShader(ps);
    if (ps) ps->Release();
    d->SetPixelShaderConstantF(0, pc, 5);
    for (DWORD s = 0; s < 2; ++s) {
        d->SetTextureStageState(s + 1, D3DTSS_TEXCOORDINDEX, ts[s][0]);
        d->SetTextureStageState(s + 1, D3DTSS_TEXTURETRANSFORMFLAGS, ts[s][1]);
        d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE1 + s), &tm[s]);
    }
    for (int i = 0; i < nRs; ++i) if (rs[i] != kSet[i]) d->SetRenderState(kRs[i], rs[i]);
}

void LightingTimerMark(int stage) {
    if (!g_tNow) return;
    g_tNow->t[stage]->Issue(D3DISSUE_END);
    if (stage < 4) return;
    g_tNow->freq->Issue(D3DISSUE_END);
    g_tNow->dis->Issue(D3DISSUE_END);
    g_tNow->pending = true;
    g_tNow = nullptr;
}

static float g_gpuLast = 0;
float LightingGpuPeek() { return g_gpuLast; }
float LightingGpuMs() {
    float ms = 0;
    for (std::vector<float>& v : g_tSeg) {
        if (v.size() >= 20) ms += Mid(v, &v == g_tSeg ? 0.04f : 0.2f);
        v.clear();
    }
    g_gpuLast = ms;
    return ms;
}

void LightingWorldPass(IDirect3DDevice9* d) {
    CamView cv;
    {
        static LARGE_INTEGER f{}, was{};
        if (!f.QuadPart) QueryPerformanceFrequency(&f);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!PhotoFrozen() && !EngineGamePaused()) WaterFrame(std::min((float)((double)(now.QuadPart - was.QuadPart) / f.QuadPart), 0.1f));
        was = now;
        // the place's own light and air (not the 60 fps guard's: the light costs nothing worth having)
        const bool on = g_test.on && (g_test.lightAB || g_test.lighting >= 0) ? LightingOn() : g_cfg.lighting == Config::Lighting::Better;
        const bool page = GameCloseUpMenu();   // a rider or bike shown close, on a page of its own: no place, no air, no ground
        PhotoFxLook(on && !page && !(g_test.on && g_test.noLook) ? LookHere() : nullptr);
        if (page) return;
        float at[1][3], spot = 0;
        if (on && g_haveLight && !TestOff(kOffPockets) && CameraRiderPositions(at, 1) > 0) spot = std::max(PhotoFxRiderLit() ? 0.0f : PhotoFxPocket(at[0], g_light.toSun), PhotoFxArena(at[0]) * 0.6f);
        if (on && CameraRiderPositions(at, 1) > 0) {   // the arena's floor: where they ride, over the last ten seconds or so (down from a ramp sooner)
            if (!g_floorKnown || std::fabs(at[0][1] - g_floor) > 1500) { g_floor = at[0][1]; g_floorKnown = true; }
            g_floor += (at[0][1] - g_floor) * (at[0][1] < g_floor ? 0.02f : 0.002f);
        }
        g_pocket += (spot - g_pocket) * 0.25f;
    }
    if (!g_on && g_haveLight && DirtOn() && !TestOff(kOffTracks) && !g_test.lightAB && CameraView(cv)) {   // Classic: only the wheels' tracks (they are Extra Dirt's)
        RelightParams p;
        const float* ax[3] = {cv.right, cv.up, cv.fwd};
        for (int i = 0; i < 3; ++i) {
            p.toSun[i] = g_light.toSun[0] * ax[i][0] + g_light.toSun[1] * ax[i][1] + g_light.toSun[2] * ax[i][2];
            p.up[i] = ax[i][1]; p.sun[i] = g_light.sun[i]; p.sky[i] = g_light.ambient[i];
        }
        p.tanX = cv.tanX;
        CameraClip(p.nearZ, p.farZ);
        p.view = cv;
        p.relief = 0;
        p.water = false;
        p.plain = p.onlyTracks = true;
        PhotoFxRelight(d, p);
    }
    if (g_on && g_haveLight && CameraView(cv)) {
        RelightParams p;
        const float* ax[3] = {cv.right, cv.up, cv.fwd};
        for (int i = 0; i < 3; ++i) {
            p.toSun[i] = g_light.toSun[0] * ax[i][0] + g_light.toSun[1] * ax[i][1] + g_light.toSun[2] * ax[i][2];
            p.up[i] = ax[i][1];
            p.sun[i] = g_light.sun[i];
            p.sky[i] = g_light.ambient[i];
        }
        p.tanX = cv.tanX;
        CameraClip(p.nearZ, p.farZ);
        D3DVIEWPORT9 vp{};
        d->GetViewport(&vp);
        p.rays = SunNow(cv, vp.Height ? (float)vp.Width / vp.Height : 16.0f / 9.0f);
        p.lite = RideBlurGuardLite();
        SunShade(p.shadeDir, p.shade);
        p.floor = g_floor;
        p.riderShade = 0.35f + 0.60f * Smooth(0.40f, 0.95f, g_place.fOwn);   // (what is painted dark is dark already)
        p.plain = SurfaceOn();
        p.relief = p.plain || (g_test.on && g_test.flatGround) || TestOff(kOffRelief) ? 0.0f : 1.0f;
        // not while a race gets going: eight bikes in view leave no room for it. (Going by the guard's first step it came and went while riding.) It comes and goes over a second.
        static float ao = 0;
        static DWORD aoAt = 0;
        const DWORD now = GetTickCount();
        const float dt = std::min((now - aoAt) / 1000.0f, 0.1f);
        aoAt = now;
        ao = std::clamp(ao + (RideBlurGuardCrowd() && !PhotoActive() ? -dt : dt), 0.0f, 1.0f);
        p.ao = TestOff(kOffAo) ? 0.0f : PhotoActive() ? 1.0f : ao;
        p.view = cv;
        p.tracks = DirtOn() && !TestOff(kOffTracks);
        if (TestOff(kOffWater)) p.water = false;
        FogFrame();
        const bool ok = PhotoFxRelight(d, p);
        if (!TestOff(kOffLooks)) { SunLook(d); DirtLook(d); SkyLook(d); FogLook(d); }
        static bool told = false;
        if (!told) { told = true; Log("realistic lighting: %s (%d shiny draws, %d index buffers known)", ok ? "running" : "no pass over the world", g_glossDraws, g_mapped); }
    }
}

void LightingRelease() {
    ArmsRelease();
    FogRelease();
    SurfaceRelease();
    if (g_ps) g_ps->Release();
    g_ps = nullptr;
    g_dev = nullptr;
    for (Timer& q : g_t) {
        for (IDirect3DQuery9** p : {&q.dis, &q.freq, &q.t[0], &q.t[1], &q.t[2], &q.t[3], &q.t[4]}) if (*p) { (*p)->Release(); *p = nullptr; }
        q.pending = false;
    }
    g_tNow = nullptr;
}

bool LightingLevel(LevelLight& out) { out = g_light; return g_haveLight; }
bool LightingBike(D3DMATRIX& world, D3DMATRIX& view, D3DMATRIX& proj) {
    world = g_world; view = g_view; proj = g_proj;
    return g_have;
}
