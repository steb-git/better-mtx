// Ruts (see ruts.h). World units are inches.
//  * The ground worn by wheels: a grid of points 2.5 in apart, in tiles, only where a wheel has been. Each point has the height of the level's own ground
//    there and how far it is worn down (h < 0) or piled up (h > 0). All riders wear the same grid, so lines that cross or are ridden again make one groove.
//  * The level's own ground: the game keeps every mesh's points and triangles in memory (0x5B6480: [+0x9C] points, [+0xA0] their places, [+0xA4] triangles,
//    [+0xA8] three 16-bit numbers each), in world inches.
//  * The wheels: after the game's ground probe (0x4BD9C0) a wheel's compression [+0xCC] and its change [+0xD0] (m) are lowered by the rut's depth; the
//    game's own spring lets the bike down. Slowly (0.3 in a step), or the spring pulls the wheel off the ground.
//  * The picture: before the riders are drawn (0x59C6DE) the ground's depth is taken out of the grooves and theirs put in (Open). The game then draws
//    ground that is laid over the ground, after the riders: so the old surface goes back first (0x59C972, Lid), over the sunk part of the wheels as well.
//    In the light's pass, after the sun's shadows, which would take the hole for shade, it is opened once more (RutsLight) and gets its colours.
//    Stencil bits: 1 the riders (rider_mask.cpp), 0x80 a groove, 0x40 for a moment.
#include "ruts.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "camera.h"
#include "config.h"
#include "dirt.h"
#include "display.h"
#include "gpu_prof.h"
#include "jobs.h"
#include "litter.h"
#include "log.h"
#include "patches.h"
#include "photo_mode.h"
#include "rider_mask.h"
#include "sun_map.h"
#include "map_cache.h"
#include "surface.h"
#include "surface_maps.h"
#include "terrain.h"
#include "test.h"
#include "water.h"
#include "shaders/photo_shaders.h"

namespace {

// tests (rutlog): the processor's time in each part, ms a second
enum { kTBike, kTShape, kTFill, kTOpen, kTLid, kTLight, kTimes };
double g_ms[kTimes], g_ab[2][kTimes];   // g_ab: with the helpers and the quick sine, and as before them
int g_abN[2];
struct Timed {
    int i; LARGE_INTEGER a;
    explicit Timed(int k) : i(k) { if (g_test.on) QueryPerformanceCounter(&a); }
    ~Timed() { if (!g_test.on) return; LARGE_INTEGER b, f; QueryPerformanceCounter(&b); QueryPerformanceFrequency(&f); { const double ms = (double)(b.QuadPart - a.QuadPart) * 1000 / (double)f.QuadPart; g_ms[i] += ms; g_ab[TestOld(kOldJobs | kOldWave)][i] += ms; } }
};

constexpr float kCell = 2.5f;
constexpr int kN = 32;                 // points along a tile's side
constexpr float kTile = kCell * kN;
constexpr size_t kTiles = 8000;        // the most (a lap of Budds Creek with eight riders is about 5000; 11 KB each); the one not used for longest goes
constexpr float kNear = 950;          // inches from the camera to which the grooves are real holes (flatter over the last 350)
constexpr float kFar = 6200;           // ... to which they are seen, flat and with fewer points (as the wheels' tracks)
constexpr float kHalf = 1050, kQuarter = 2100;   // from here on every second, every fourth point
constexpr float kFarPhoto = 12000;     // ... in Photo Mode
constexpr int kMaxV = 160000, kMaxI = 1200000, kRideV = 60000;   // room; what a ride uses of it (Photo Mode: all)
constexpr float kLevel = 50;           // a point of the grid further above or below a wheel than this is another floor's
constexpr float kOuter = 13.0f;        // a wheel's reach: its groove and the soil beside it

struct Vert { float x, y, z, h, sx, sz, dark; uint32_t damp; };   // dark: in the shadow of the rut's own wall
struct Tri { float x0, x1, z0, z1, u[3], v[3], y[3]; float damp; bool soil, named, loose; uint32_t rgb, mat; };   // from its texture (Judge)
struct Tile {
    int x = 0, z = 0, next = -1;
    float y0 = 0;
    unsigned used = 0;
    bool dirty = false, gathered = false;
    float h[kN][kN] = {}, y[kN][kN] = {};
    uint8_t st[kN][kN] = {};           // 0 not looked at, 1 soil, 2 none
    uint8_t damp[kN][kN] = {};         // 0 dry, 255 damp
    int lod = 0;                       // of its triangles: 0 all points, 1 every second, 2 every fourth
    std::vector<Tri> tris;
    std::vector<Vert> v;
    unsigned epoch = 0; int base = 0; // where its points are in the buffer
    std::vector<uint16_t> dug, all;    // triangles: the hole; the soil piled up beside it
    float low = 0, high = 0;           // from where to where its points reach, grooves and heaps with them (all points only)
};
std::vector<std::unique_ptr<Tile>> g_tiles;
struct Pos { int x, z; };
std::vector<Pos> g_pos;                // theirs, close together: every picture looks through them
std::unordered_map<uint64_t, int> g_at;   // a place's first tile; others above or below it follow by next
unsigned g_use = 0;

struct Mesh { const uint8_t* m; float c[3], r; float damp = 0.6f; bool soil = false, named = false, loose = false; uint32_t rgb = 0; };   // rgb: its texture's colour, 0 not known
std::vector<Mesh> g_meshes;
bool g_known = false;                  // it is this level's
const void* g_world[6] = {};
int g_worldN[6] = {};
std::unordered_map<const uint8_t*, bool> g_laid;   // see-through pictures lying on the soil: painted shadows, paths over grass (Laid)

struct Wheel { uintptr_t bp = 0; int w = 0; float at[3] = {}, down = 0; bool on = false, touched = false, air = false; DWORD t = 0; unsigned pic = 0; int blind = 0; };   // blind: steps since a picture had the holes
Wheel g_wheels[24];
DWORD g_looked = 0;                    // when the level's meshes were last looked at
DWORD g_shownAt = 0;                   // when a picture last had the holes
unsigned g_shownN = 0;                 // how many had them

uint64_t Key(int x, int z) { return (uint64_t)(uint32_t)x << 32 | (uint32_t)z; }

// what the level's meshes are and where they lie (the track editor frees, makes and turns them within one level)
uint64_t Sum(const WorldScene* s, const int* n) {
    uint64_t h = 14695981039346656037ull;
    const auto add = [&](const void* p, int k) { for (int i = 0; i < k; ++i) h = (h ^ ((const uint32_t*)p)[i]) * 1099511628211ull; };
    for (int i = 0; i < 6; ++i) for (int k = 0; k < n[i]; ++k) {
        const uint8_t* m = s[i].mesh[k];
        add(&m, 1);
        if (!m) continue;
        add(m + 4, 4);
        if (const float* p = *(const float* const*)(m + 0xA0); p && *(const int*)(m + 0x9C) > 0) add(p, 3);
    }
    return h;
}

void Sort();
void Laid(const WorldScene (&s)[6], const int (&n)[6]);
// The solid meshes of the level. Another level: nothing is worn yet.
void Meshes() {
    bool same = g_known;
    WorldScene s[6];
    const void* id[6];
    int n[6];
    for (int i = 0; i < 6; ++i) { n[i] = WorldSceneAt(i, s[i], id[i]) ? s[i].n : 0; same = same && id[i] == g_world[i] && n[i] == g_worldN[i]; }
    static uint64_t sum = 0;
    const bool gap = GetTickCount() - g_looked > 250;   // nothing is loaded or built between two steps of a ride
    g_looked = GetTickCount();
    if (same && !gap) return;
    const uint64_t now = Sum(s, n);
    if (same && now == sum) return;
    sum = now;
    RutsClear("the level's meshes changed");
    g_known = true;
    int tris = 0, without = 0;
    for (int i = 0; i < 6; ++i) {
        g_world[i] = id[i]; g_worldN[i] = n[i];
        for (int k = 0; k < n[i] && k < s[i].solid; ++k) {
            const uint8_t* m = s[i].mesh[k];
            if (!m || !WorldMeshShown(m)) continue;
            const unsigned* mat = *(const unsigned* const*)(m + 0x14);
            if (!mat || WaterMaterial(mat[2])) continue;
            if (!*(const void* const*)(m + 0xA0) || !*(const void* const*)(m + 0xA8)) { ++without; continue; }
            const float* b = (const float*)(m + 4);
            g_meshes.push_back({m, {b[0], b[1], b[2]}, b[3]});
            tris += *(const int*)(m + 0xA4);
        }
    }
    Sort();
    Laid(s, n);
    Log("ruts: %d meshes of ground and walls, %d triangles (%d without a copy)", (int)g_meshes.size(), tris, without);
}

// Which triangles lie where: found once for the level, in squares of two tiles (looking through all meshes for every new tile took over a millisecond a
// frame at the start of a race).
constexpr float kBin = kTile * 2;
struct Ref { uint64_t key; uint16_t mesh, tri; };
std::vector<Ref> g_refs;               // in order of their squares
std::vector<Ref> g_wide;               // those over very many squares
bool Corners(const Mesh& q, int i, const float* (&v)[3]) {
    const int n = *(const int*)(q.m + 0x9C);
    const float* p = *(const float* const*)(q.m + 0xA0);
    const uint16_t* ix = *(const uint16_t* const*)(q.m + 0xA8) + i * 3;
    if (ix[0] >= n || ix[1] >= n || ix[2] >= n) return false;
    for (int k = 0; k < 3; ++k) v[k] = p + ix[k] * 3;
    return true;
}
void Judge(const std::unordered_map<IDirect3DBaseTexture9*, double>& area);
IDirect3DBaseTexture9* TextureOf(const Mesh& q) { bool adds = false; return WorldTexture(*(const unsigned* const*)(q.m + 0x14), adds); }
void Sort() {
    g_refs.clear(); g_wide.clear();
    std::unordered_map<IDirect3DBaseTexture9*, double> area;
    for (size_t m = 0; m < g_meshes.size() && m < 65536; ++m) {
        const int k = *(const int*)(g_meshes[m].m + 0xA4);
        double& sum = area[TextureOf(g_meshes[m])];
        for (int i = 0; i < k && i < 65536; ++i) {
            const float* v[3];
            if (!Corners(g_meshes[m], i, v)) continue;
            const float ux = v[1][0] - v[0][0], uy = v[1][1] - v[0][1], uz = v[1][2] - v[0][2], wx = v[2][0] - v[0][0], wy = v[2][1] - v[0][1], wz = v[2][2] - v[0][2];
            const float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx, len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!(len > 1e-3f) || std::fabs(ny) < 0.4f * len) continue;   // a wall
            sum += len / 288;   // square feet
            const int x0 = (int)std::floor((std::min({v[0][0], v[1][0], v[2][0]}) - 1) / kBin), x1 = (int)std::floor((std::max({v[0][0], v[1][0], v[2][0]}) + 1) / kBin);
            const int z0 = (int)std::floor((std::min({v[0][2], v[1][2], v[2][2]}) - 1) / kBin), z1 = (int)std::floor((std::max({v[0][2], v[1][2], v[2][2]}) + 1) / kBin);
            if ((x1 - x0 + 1) * (z1 - z0 + 1) > 600) { g_wide.push_back({0, (uint16_t)m, (uint16_t)i}); continue; }
            for (int x = x0; x <= x1; ++x) for (int z = z0; z <= z1; ++z) g_refs.push_back({Key(x, z), (uint16_t)m, (uint16_t)i});
        }
    }
    std::sort(g_refs.begin(), g_refs.end(), [](const Ref& a, const Ref& b) { return a.key < b.key; });
    Judge(area);
}
// the level's ground nearest below (or just above) a point
const Mesh* GroundAt(float x, float y, float z, float below, float above, float& at) {
    const Mesh* on = nullptr;
    float best = below;
    const auto look = [&](const Ref& r) {
        const float* v[3];
        const Mesh& q = g_meshes[r.mesh];
        if (!Corners(q, r.tri, v)) return;
        const float *a = v[0], *b = v[1], *c = v[2], d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
        if (std::fabs(d) < 1e-4f) return;
        const float u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d, w = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d;
        if (u < -1e-3f || w < -1e-3f || u + w > 1.001f) return;
        const float h = u * a[1] + w * b[1] + (1 - u - w) * c[1];
        if (y - h < best && h - y < above) { best = y - h; at = h; on = &q; }
    };
    const uint64_t key = Key((int)std::floor(x / kBin), (int)std::floor(z / kBin));
    for (auto r = std::lower_bound(g_refs.begin(), g_refs.end(), key, [](const Ref& a, uint64_t k) { return a.key < k; }); r != g_refs.end() && r->key == key; ++r) look(*r);
    for (const Ref& r : g_wide) look(r);
    return on;
}
// The game paints shadows as see-through pictures a little above the ground, and they write their depth. A groove under one was closed again by it, with
// straight edges (user 2026-12-29, Daytona: "the shadow messes up with the rut"). Such meshes are found here once for a level; rider_mask.cpp draws them
// without writing depth.
void Bitmap(const char* name, const SurfacePicture& p);
void Laid(const WorldScene (&s)[6], const int (&n)[6]) {
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    g_laid.clear();
    int seen = 0;
    // a shadow: nowhere solid, or dark. 2: soil over soil and wheel marks, 3: plain shades, solid pictures that only their corners' alpha fades out: from close by
    // they covered the ruts, from afar the depth tests reach over them (user 2026-12-29: "disappear ... when i come close near it on certain areas").
    // (Sponsors' boards and mulch lie on the ground too: no groove shows through those.)
    std::unordered_map<IDirect3DBaseTexture9*, int> dark;
    const auto shadow = [&](const unsigned* mat) {
        bool adds = false;
        IDirect3DBaseTexture9* tx = WorldTexture(mat, adds);
        if (!tx || tx->GetType() != D3DRTYPE_TEXTURE) return 0;
        const auto known = dark.find(tx);
        if (known != dark.end()) return known->second;
        SurfacePicture p;
        double a = 0, lum = 0, solid = 0, c3[3] = {}, least = 1, most = 0;
        SurfaceStats st;
        if (SurfaceRead((IDirect3DTexture9*)tx, 64, p) && !p.px.empty()) {
            for (const uint32_t c : p.px) { const double w = (c >> 24) / 255.0; a += w; solid += w > 0.9; const double l = ((c >> 16 & 255) * 0.30 + (c >> 8 & 255) * 0.59 + (c & 255) * 0.11) / 255; lum += w * l; least = std::min(least, l); most = std::max(most, l); for (int i = 0; i < 3; ++i) c3[i] += c >> (16 - i * 8) & 255; }
            for (double& v : c3) v /= p.px.size();
            if (solid / p.px.size() > 0.97) st = surface_detail::Build(p).stats;
            lum /= std::max(a, 1e-6); a /= p.px.size(); solid /= p.px.size();
        }
        const bool earth = c3[0] > c3[2] && c3[1] - c3[2] > 0.12 * (c3[0] - c3[2]) && c3[1] < c3[0] * 1.25 && st.sat > 0.12f && st.metal <= 0;
        const int is = adds || a <= 0 ? 0 : solid < 0.05 || (lum < 0.22 && solid < 0.5) || (lum < 0.02 && solid < 0.97) ? 1 : solid > 0.97 && most - least < 0.03 ? 3 : mat[2] == 0x89FF9BC7 || solid > 0.97 && (earth || mat[2] == 0x3366E951 || mat[2] == 0x47D179B7 || mat[2] == 0xD00020CD || mat[2] == 0xA1603181) ? 2 : 0;   // (89..: a strip of dirt in Europe; Bayou's puddles; the three: wheel marks behind the start menu, grey, their corners colour them brown)
        if (g_test.on && g_test.rutLog) Log("ruts: see-through picture of %08X: %dx%d, alpha %.2f, solid %.2f, lum %.2f (%.2f to %.2f), rgb %.0f %.0f %.0f, sat %.2f, made %.2f, stripes %.2f, noise %.2f, metal %.0f -> %s", mat[2], p.w, p.h, a, solid, lum, least, most, c3[0], c3[1], c3[2], st.sat, st.made, st.stripes, st.noise, st.metal, is == 3 ? "shade" : is == 2 ? "soil" : is ? "shadow" : "no");
        return dark[tx] = is;
    };
    for (int i = 0; i < 6; ++i) for (int k = std::max(s[i].solid, 0); k < n[i]; ++k) {
        const uint8_t* m = s[i].mesh[k];
        if (!m || !WorldMeshShown(m)) continue;
        const unsigned* mat = *(const unsigned* const*)(m + 0x14);
        const int tris = *(const int*)(m + 0xA4);
        if (!mat || WaterMaterial(mat[2]) || tris <= 0 || !*(const void* const*)(m + 0xA0) || !*(const void* const*)(m + 0xA8)) continue;
        ++seen;
        const Mesh q{m};
        const int step = std::max(1, tris / 60);
        int all = 0, on = 0;
        float high = 0;
        for (int j = 0; j < tris; j += step) {
            const float* v[3];
            if (!Corners(q, j, v)) continue;
            const float ux = v[1][0] - v[0][0], uy = v[1][1] - v[0][1], uz = v[1][2] - v[0][2], wx = v[2][0] - v[0][0], wy = v[2][1] - v[0][1], wz = v[2][2] - v[0][2];
            const float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx, len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!(len > 1e-3f)) continue;
            ++all;
            if (std::fabs(ny) < 0.4f * len) continue;
            const float x = (v[0][0] + v[1][0] + v[2][0]) / 3, y = (v[0][1] + v[1][1] + v[2][1]) / 3, z = (v[0][2] + v[1][2] + v[2][2]) / 3;
            float at = 0;
            if (const Mesh* g = GroundAt(x, y, z, 9, 3, at); g && (g->soil || g->named || g->loose)) { ++on; high = std::max(high, y - at); }
        }
        // (a long shadow goes on over grass and walls: half of it is enough; plants and fences stand upright)
        if (!all || on * 2 < all) continue;
        const int kind = shadow(mat);
        if (!kind || (kind == 2 && on * 10 < all * 8)) {
            if (g_test.on && g_test.rutLog) {
                const float* b = (const float*)(m + 4);
                Log("ruts: covers the ground: material %08X, %d of %d of %d triangles, up to %.1f in above, at %.0f %.0f %.0f r %.0f", mat[2], on, all, tris, high, b[0], b[1], b[2], b[3]);
                static std::unordered_set<unsigned> told;
                bool adds = false;
                SurfacePicture p;
                if (IDirect3DBaseTexture9* tx = WorldTexture(mat, adds); told.insert(mat[2]).second && tx && tx->GetType() == D3DRTYPE_TEXTURE && SurfaceRead((IDirect3DTexture9*)tx, 128, p) && !p.px.empty()) { char name[80]; sprintf_s(name, "BetterMTX-test-photos\\cover_%08X.bmp", mat[2]); Bitmap(name, p); }
            }
            continue;
        }
        g_laid[m] = kind > 1;
        if (g_test.on && g_test.rutLog) { const float* b = (const float*)(m + 4); Log("ruts: laid on the ground: material %08X, %d of %d, up to %.1f in above, at %.0f %.0f %.0f r %.0f", mat[2], on, all, high, b[0], b[1], b[2], b[3]); }
    }
    QueryPerformanceCounter(&t1);
    Log("ruts: %d of %d see-through meshes lie on the soil, %.0f ms", (int)g_laid.size(), seen, 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart);
}
// Which textures are soil, once for the level (user 2026-12-28: "rutting happens on non-soil surfaces (eg: ramps, metal, traintracks)"). The game names
// little of its ground, so the picture says it: a level's soil is a few pictures over much ground, in the colours of earth, sand and grass. Planks, sheets
// of rusty metal and sleepers can be as brown and grainy, but there is little of each.
void Bitmap(const char* name, const SurfacePicture& p) {   // tests
    CreateDirectoryA("BetterMTX-test-photos", nullptr);
    const BITMAPFILEHEADER fh{0x4D42, (DWORD)(54 + p.px.size() * 4), 0, 0, 54};
    const BITMAPINFOHEADER ih{40, p.w, -p.h, 1, 32, BI_RGB};
    if (FILE* f = nullptr; !fopen_s(&f, name, "wb") && f) { fwrite(&fh, 14, 1, f); fwrite(&ih, 40, 1, f); fwrite(p.px.data(), 4, p.px.size(), f); fclose(f); }
}
void Judge(const std::unordered_map<IDirect3DBaseTexture9*, double>& area) {
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    double all = 0;
    for (const auto& a : area) all += a.second;
    struct Verdict { float damp = 0.6f; bool soil = false, named = false, loose = false; uint32_t rgb = 0; };   // rgb: its texture's colour, 0 not known
    std::unordered_map<IDirect3DBaseTexture9*, Verdict> is;
    std::unordered_set<IDirect3DBaseTexture9*> stones;
    IDirect3DBaseTexture9* most = nullptr;
    double mostArea = 0;
    for (const auto& [tx, a] : area) if (tx && a > mostArea) { most = tx; mostArea = a; }
    int read = 0, soils = 0;
    // joined: how much of its edge it shares with the level's soil, -1 for the large ones. A dirt jump is one piece with the ground round it, a ramp of
    // planks or metal stands on it (user 2026-12-28: "There are ramps which looks like there are rutt marks but it cant produce the depth")
    const auto look = [&](IDirect3DBaseTexture9* tx, double a, float joined) {
        SurfacePicture p;
        if (!SurfaceRead((IDirect3DTexture9*)tx, 128, p) || p.px.empty()) return;
        ++read;
        double r = 0, g = 0, b = 0, n = 0;
        for (const uint32_t c : p.px) if (c >> 31) { r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; ++n; }
        if (n < p.px.size() * 0.9) return;   // leaves, fences
        r /= n; g /= n; b /= n;
        const bool earth = r > b && (g - b) > 0.12 * (r - b) && g < r * 1.25;
        const SurfaceStats s = surface_detail::Build(p).stats;
        const float soil = s.metal > 0 ? 0.0f : SurfaceIsSoil(s);
        // bare rock and cement: pale with little colour (user 2026-12-28: "dont add deep rut onto cement/pure stone (like the one on the quarry)")
        const bool stone = s.lum > 0.58f && s.sat < 0.3f, vast = a > all * 0.1;
        if (stone) stones.insert(tx);
        Verdict v;
        v.rgb = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        v.damp = 1 - surface_detail::Step(0.28f, 0.55f, s.lum);   // pale soil is dry
        v.named = earth && !stone && s.metal <= 0 && (s.made < 0.6f || vast || joined > 0) && s.stripes < 0.6f && soil > 0.1f;   // where the game itself says dirt
        v.loose = !stone && s.metal <= 0 && (s.made < 0.6f || vast || joined > 0) && s.stripes < 0.6f && s.noise > 0.2f && s.sat > 0.055f;   // where it says gravel (Redwoods' trails). Rock has no colour at all
        v.soil = v.named && (joined > 0 ? soil > 0.4f && s.sat > 0.155f && s.made < 0.6f && s.stripes < 0.4f : a >= std::min(50000.0, all * 0.04) && soil > 0.4f);
        soils += v.soil;
        if (g_test.rutLog) Log("ruts: texture %03d of %.0f sq ft, rgb %.0f %.0f %.0f, lum %.2f, sat %.2f, soil %.2f, made %.2f, stripes %.2f, joined %.2f -> %s", read, a, r, g, b, s.lum, s.sat, soil, s.made, s.stripes, joined, v.soil ? "soil" : stone ? "stone" : v.named ? "soil only where named" : v.loose ? "gravel where named" : "hard");
        if (g_test.on && g_test.grounds) { char name[80]; sprintf_s(name, "BetterMTX-test-photos\\judge_%03d.bmp", read); Bitmap(name, p); }
        if (joined > 0 && stones.count(most)) v.loose = false;
        if (v.soil || is.find(tx) == is.end()) is[tx] = v;
    };
    for (const auto& [tx, a] : area) if (tx && a >= std::min(10000.0, all * 0.01) && tx->GetType() == D3DRTYPE_TEXTURE) look(tx, a, -1);
    // a level of bare rock, all of it "gravel" to the game (the quarry): no ruts there but in real soil
    if (stones.count(most)) for (auto& v : is) v.second.loose = false;
    // the smaller ones, by what they are joined to
    std::unordered_set<uint64_t> edge;
    const auto corner = [](const float* p) {
        const auto q = [](float x) { return (uint64_t)(int64_t)std::lround(x * 0.5f) & 0x1FFFFF; };
        return q(p[0]) << 42 | q(p[1]) << 21 | q(p[2]);
    };
    std::unordered_map<IDirect3DBaseTexture9*, std::pair<int, int>> shared;   // corners at the soil, all
    for (int pass = 0; pass < 2; ++pass) for (const Mesh& q : g_meshes) {
        IDirect3DBaseTexture9* tx = TextureOf(q);
        if (!tx) continue;
        const auto v = is.find(tx);
        const bool soil = v != is.end() && (v->second.soil || (v->second.loose && !v->second.named));
        if (soil != (pass == 0)) continue;
        const float* p = *(const float* const*)(q.m + 0xA0);
        for (int i = 0, n = *(const int*)(q.m + 0x9C); i < n; ++i) {
            const uint64_t k = corner(p + i * 3);
            if (!pass) edge.insert(k);
            else { auto& s = shared[tx]; ++s.second; s.first += edge.count(k) != 0; }
        }
    }
    for (const auto& [tx, s] : shared) {
        const auto a = area.find(tx);
        if (const float joined = s.second ? (float)s.first / s.second : 0; joined > 0.2f && a != area.end() && a->second > 300 && tx->GetType() == D3DRTYPE_TEXTURE) look(tx, a->second, joined);
    }
    for (Mesh& q : g_meshes) if (const auto v = is.find(TextureOf(q)); v != is.end()) { q.damp = v->second.damp; q.soil = v->second.soil; q.named = v->second.named; q.loose = v->second.loose; q.rgb = v->second.rgb; }
    // the arena behind the start menu: grey grain that its points colour brown, by the picture as good as concrete (user 2026-12-29: "i cant see the rutting on the menu screen")
    std::unordered_set<IDirect3DBaseTexture9*> grey;   // (each of the two under many materials)
    for (const Mesh& q : g_meshes) if (const unsigned id = (*(const unsigned* const*)(q.m + 0x14))[2]; id == 0xAC1675C7 || id == 0xB22D613C) if (auto* tx = TextureOf(q)) grey.insert(tx);
    if (!grey.empty()) for (Mesh& q : g_meshes) if (grey.count(TextureOf(q))) { q.soil = q.named = true; q.damp = 0.6f; q.rgb = 0xFF5C4833; }
    QueryPerformanceCounter(&t1);
    Log("ruts: %d kinds of soil among %d textures looked at, %.0f ms", soils, read, 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart);
}

// test option grounds: what this level's grounds look like and what the ruts take them for
void Grounds() {
    struct G { double area = 0; int tris = 0; unsigned mat = 0; };
    std::unordered_map<IDirect3DBaseTexture9*, G> all;
    for (const Mesh& q : g_meshes) {
        bool adds = false;
        const unsigned* mat = *(const unsigned* const*)(q.m + 0x14);
        IDirect3DBaseTexture9* tx = WorldTexture(mat, adds);
        if (!tx) continue;
        for (int i = 0, k = *(const int*)(q.m + 0xA4); i < k; ++i) {
            const float* v[3];
            if (!Corners(q, i, v)) continue;
            const float ux = v[1][0] - v[0][0], uy = v[1][1] - v[0][1], uz = v[1][2] - v[0][2], wx = v[2][0] - v[0][0], wy = v[2][1] - v[0][1], wz = v[2][2] - v[0][2];
            const float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx, len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!(len > 1) || std::fabs(ny) < 0.5f * len) continue;
            G& g = all[tx];
            g.area += len / 288; ++g.tris; g.mat = mat[2];
        }
    }
    std::vector<std::pair<IDirect3DBaseTexture9*, G>> l(all.begin(), all.end());
    std::sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return a.second.area > b.second.area; });
    CreateDirectoryA("BetterMTX-test-photos", nullptr);
    int n = 0;
    for (const auto& [tx, g] : l) {
        SurfacePicture p;
        if (tx->GetType() != D3DRTYPE_TEXTURE || !SurfaceRead((IDirect3DTexture9*)tx, 256, p)) continue;
        const SurfaceMap m = surface_detail::Build(p);
        const SurfaceStats& s = m.stats;
        float soil = -1, made = -1, damp = -1;
        SurfaceSoil(tx, soil, made, damp);
        Log("ground,%03d,%08X,%.0f,%d,%dx%d,sat %.3f,lum %.3f,sigma %.3f,noise %.3f,stripes %.3f,holes %.2f,print %.2f,green %.2f,metal %.0f,made %.2f,now soil %.2f made %.2f", n, g.mat, g.area, g.tris, p.w, p.h, s.sat, s.lum, s.sigma, s.noise, s.stripes, s.holes, s.print, s.green, s.metal, s.made, soil, made);
        char name[200];
        sprintf_s(name, "BetterMTX-test-photos\\ground_%03d.bmp", n++);
        Bitmap(name, p);
    }
    Log("ground,end,%d", n);
}

void Gather(Tile& t) {
    t.gathered = true;
    const float x0 = t.x * kTile - 1, z0 = t.z * kTile - 1, x1 = x0 + kTile + 2, z1 = z0 + kTile + 2;
    const auto add = [&](const Ref& r) {
        const float* v[3];
        const Mesh& q = g_meshes[r.mesh];
        if (!Corners(q, r.tri, v)) return;
        Tri o;
        o.x0 = std::min({v[0][0], v[1][0], v[2][0]}); o.x1 = std::max({v[0][0], v[1][0], v[2][0]});
        o.z0 = std::min({v[0][2], v[1][2], v[2][2]}); o.z1 = std::max({v[0][2], v[1][2], v[2][2]});
        if (o.x1 < x0 || o.x0 > x1 || o.z1 < z0 || o.z0 > z1 || std::min({v[0][1], v[1][1], v[2][1]}) > t.y0 + 260 || std::max({v[0][1], v[1][1], v[2][1]}) < t.y0 - 260) return;
        const float *a = v[0], *b = v[1], *c = v[2];
        const float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
        if (std::fabs(d) < 1e-4f) return;
        // u, v and the height as sums over x and z
        o.u[0] = (b[2] - c[2]) / d; o.u[1] = (c[0] - b[0]) / d; o.u[2] = -(o.u[0] * c[0] + o.u[1] * c[2]);
        o.v[0] = (c[2] - a[2]) / d; o.v[1] = (a[0] - c[0]) / d; o.v[2] = -(o.v[0] * c[0] + o.v[1] * c[2]);
        for (int i = 0; i < 3; ++i) o.y[i] = o.u[i] * (a[1] - c[1]) + o.v[i] * (b[1] - c[1]);
        o.y[2] += c[1];
        o.soil = q.soil; o.named = q.named; o.loose = q.loose; o.rgb = q.rgb; o.damp = q.damp; o.mat = (*(const unsigned* const*)(q.m + 0x14))[2];
        t.tris.push_back(o);
    };
    const uint64_t key = Key(t.x >> 1, t.z >> 1);
    for (auto r = std::lower_bound(g_refs.begin(), g_refs.end(), key, [](const Ref& a, uint64_t k) { return a.key < k; }); r != g_refs.end() && r->key == key; ++r) add(*r);
    for (const Ref& r : g_wide) add(r);
}
int g_gone = 0;                        // tiles given up for others since the level began
int Find(int x, int z, float y, bool make) {
    const auto at = g_at.find(Key(x, z));
    int first = at == g_at.end() ? -1 : at->second;
    for (int i = first; i >= 0; i = g_tiles[i]->next) if (std::fabs(g_tiles[i]->y0 - y) < 220) return i;
    if (!make) return -1;
    int i = (int)g_tiles.size();
    if (g_tiles.size() < kTiles) { g_tiles.push_back(std::make_unique<Tile>()); g_pos.push_back({}); }
    else {
        i = 0; ++g_gone;
        for (int k = 1; k < (int)g_tiles.size(); ++k) if (g_tiles[k]->used < g_tiles[i]->used) i = k;
        Tile& o = *g_tiles[i];
        int* link = &g_at[Key(o.x, o.z)];
        while (*link >= 0 && *link != i) link = &g_tiles[*link]->next;
        if (*link == i) *link = o.next;
        if (g_at[Key(o.x, o.z)] < 0) g_at.erase(Key(o.x, o.z));
        o = Tile{};
        const auto again = g_at.find(Key(x, z));
        first = again == g_at.end() ? -1 : again->second;
    }
    Tile& t = *g_tiles[i];
    g_pos[i] = {x, z};
    t.x = x; t.z = z; t.y0 = y; t.next = first; t.used = ++g_use;
    g_at[Key(x, z)] = i;
    return i;
}

int Cell(int g) { return g >> 5; }

// the level's ground at a point: the highest surface near y, where a wheel stands (where two cross, the upper one is seen)
const Tri* Under(Tile& t, int i, int j, float y, float reach, float& ground) {
    if (!t.gathered) Gather(t);
    const float x = (t.x * kN + i) * kCell, z = (t.z * kN + j) * kCell;
    float best = -reach;
    const Tri* on = nullptr;
    for (const Tri& q : t.tris) {
        if (x < q.x0 - 0.01f || x > q.x1 + 0.01f || z < q.z0 - 0.01f || z > q.z1 + 0.01f) continue;
        const float u = q.u[0] * x + q.u[1] * z + q.u[2], v = q.v[0] * x + q.v[1] * z + q.v[2];
        if (u < -1e-3f || v < -1e-3f || u + v > 1.001f) continue;
        const float at = q.y[0] * x + q.y[1] * z + q.y[2];
        if (at - y > best && at - y < reach) { best = at - y; ground = at; on = &q; }
    }
    return on;
}
void Look(Tile& t, int i, int j, float y, int terrain) {
    const Tri* on = Under(t, i, j, y, 16, t.y[i][j]);
    t.damp[i][j] = on ? (uint8_t)(on->damp * 255) : 160;
    // Daytona calls strips of its dirt rock (17), and the ruts stopped dead there (user 2026-12-28: "ruts seem to cut off when i go too far"): the picture says it
    // planks, concrete, paint: known by the texture. Where the level doesn't name its grounds, only what looks like soil
    t.st[i][j] = on && (!terrain || terrain == 17 ? on->soil : terrain == 18 ? on->loose : on->named) ? 1 : 2;
    if (terrain == 18) t.damp[i][j] = std::max<uint8_t>(t.damp[i][j], 140);   // (gravel's grey isn't dust)
}

constexpr float kPrint = 5.6f;
float Kernel(float r) {   // a tyre's print across
    if (r <= 0.8f) return 1;
    if (r >= kPrint) return 0;
    const float x = (r - 0.8f) / (kPrint - 0.8f);   // (soft over two points of the grid, or its edge stands in teeth)
    return 1 - x * x * (3 - 2 * x);
}

// A sine good to a thousandth: the ground's lumps took six real ones for every point under every wheel.
float Wave(float x) {
    x *= 0.15915494f;
    x -= (float)(int)(x + (x < 0 ? -0.5f : 0.5f));   // -0.5..0.5 of a turn
    const float y = x * (8 - 16 * std::fabs(x));
    return y * (0.775f + 0.225f * std::fabs(y));
}
float SideOf(float r) { return std::sin(3.1416f * std::pow(std::clamp((r - kPrint + 0.8f) / (kOuter - kPrint + 0.8f), 0.0f, 1.0f), 0.7f)); }   // how high the soil lies beside a rut, by the way from its middle
float SideQuick(float r) {
    constexpr int n = 256;
    static float k[n + 2] = {-1};
    if (k[0] < 0) for (int i = 0; i < n + 2; ++i) k[i] = SideOf(i * kOuter / n);
    const float x = std::clamp(r / kOuter, 0.0f, 1.0f) * n;
    const int i = (int)x;
    return k[i] + (k[i + 1] - k[i]) * (x - i);
}

void Soil(int i) { if (i >= 0) g_tiles[i]->dirty = true; }

// Wears the ground along a wheel's way from a to b (the same place: a round hole there): dose inches in the middle, never deeper than most.
// lean: to which side the wheel throws the soil, -1..1 (1: all to the side of (dz, -dx), as in a slide the outer one).
void Wear(const float a[3], const float b[3], float dose, float most, int terrain, float lean = 0) {
    constexpr float kLook = kOuter + 1.5f * kCell;   // the ground is known one point further, for whole squares
    constexpr float kFoot = 2.5f;                    // half a tyre's print along
    const float len = std::hypot(b[0] - a[0], b[2] - a[2]), dx = len > 0.05f ? (b[0] - a[0]) / len : 0, dz = len > 0.05f ? (b[2] - a[2]) / len : 0;
    const bool spot = len <= 0.05f;
    const int i0 = (int)std::ceil((std::min(a[0], b[0]) - kLook) / kCell), i1 = (int)std::floor((std::max(a[0], b[0]) + kLook) / kCell);
    const int j0 = (int)std::ceil((std::min(a[2], b[2]) - kLook) / kCell), j1 = (int)std::floor((std::max(a[2], b[2]) + kLook) / kCell);
    int have = -1, hx = 0, hz = 0;
    const bool slow = TestOld(kOldWave);
    const auto wave = [slow](float x) { return slow ? std::sin(x) : Wave(x); };
    for (int i = i0; i <= i1; ++i) for (int j = j0; j <= j1; ++j) {
        const float px = i * kCell - a[0], pz = j * kCell - a[2], along = px * dx + pz * dz;
        const float across = px * dz - pz * dx, r = spot ? std::sqrt(px * px + pz * pz) : std::fabs(across);
        if (r > kLook || (!spot && (along < -kFoot - 1.5f * kCell || along > len + kFoot + 1.5f * kCell))) continue;
        const int tx = Cell(i), tz = Cell(j), g = i & 31, k = j & 31;
        const float y = a[1] + (spot ? 0 : (b[1] - a[1]) * std::clamp(along / len, 0.0f, 1.0f));
        if (have < 0 || tx != hx || tz != hz) { have = Find(tx, tz, y, true); hx = tx; hz = tz; g_tiles[have]->used = ++g_use; }
        Tile& t = *g_tiles[have];
        if (!t.st[g][k]) { Look(t, g, k, y, terrain); t.dirty = true; }
        if (r > kOuter || t.st[g][k] != 1 || std::fabs(t.y[g][k] - y) > kLevel) continue;
        // how much of the print goes over it in this step
        const float part = spot ? 1.0f : (std::min(along + kFoot, len) - std::max(along - kFoot, 0.0f)) / (2 * kFoot);
        if (part <= 0) continue;
        float& h = t.h[g][k];
        const float was = h, d = dose * part, dry = 0.60f + 0.40f * t.damp[g][k] / 255.0f;   // hard and dusty: shallower
        // clods and chatter, about a foot and a half long
        const float clod = wave(i * 0.9f + 1.3f * wave(j * 0.6f)) * wave(j * 1.0f + 1.1f * wave(i * 0.7f));
        if (const float w = Kernel(r); w > 0.01f) {
            // ground isn't the same everywhere: deeper and shallower places along a rut
            const float lump = 0.80f + 0.13f * wave(i * 0.31f + 1.7f * wave(j * 0.17f)) * wave(j * 0.27f + 1.3f * wave(i * 0.13f)) + 0.07f * clod;
            const float deep = -h, cap = most * w * lump * dry;
            if (deep < cap) h = -std::min(cap, deep + d * (0.4f + 0.6f * dry) * w * (1 - std::max(deep, 0.0f) / (cap * 1.25f)));
        } else if (h > -0.05f) {   // thrown out to the sides: steep at the groove, running out away from it, in heaps, most of it where the wheel throws it
            const float side = slow ? SideOf(r) : SideQuick(r);
            const float heap = side * (0.72f + 0.42f * clod) * std::clamp(1 + 0.8f * lean * (across > 0 ? 1.0f : -1.0f), 0.25f, 1.8f) * dry;
            h = std::max(h, std::min(most * 0.40f * heap, h + d * 0.8f * heap));
        }
        if (std::fabs(h - was) < 1e-4f) continue;
        t.dirty = true;
        constexpr int E = 5;   // the tiles beside it show it too, and its shadow
        if (g <= E || g >= kN - 1 - E || k <= E || k >= kN - 1 - E)
            for (int p = -1; p <= 1; ++p) for (int q = -1; q <= 1; ++q)
                if ((p || q) && (p < 0 ? g <= E : p > 0 ? g >= kN - 1 - E : true) && (q < 0 ? k <= E : q > 0 ? k >= kN - 1 - E : true)) Soil(Find(tx + p, tz + q, y, false));
    }
}
float At(const float at[3]) {
    const float x = at[0] / kCell, z = at[2] / kCell;
    const int i = (int)std::floor(x), j = (int)std::floor(z);
    float sum = 0;
    for (int a = 0; a < 2; ++a) for (int b = 0; b < 2; ++b) {
        const int k = Find(Cell(i + a), Cell(j + b), at[1], false);
        if (k < 0) continue;
        const Tile& t = *g_tiles[k];
        const float h = t.h[(i + a) & 31][(j + b) & 31];
        if (h != 0 && std::fabs(t.y[(i + a) & 31][(j + b) & 31] - at[1]) <= kLevel) sum -= h * (a ? x - i : 1 - (x - i)) * (b ? z - j : 1 - (z - j));
    }
    return sum;
}

// how deep each ground can be worn (inches); 0: never
float MostOf(int terrain) {
    switch (terrain) {
        case 22: case 0: return 8.5f;     // dirt; not named
        case 27: case 26: return 10.0f;   // sand, snow
        case 20: case 21: return 6.0f;    // grass
        case 18: return 6.0f;             // gravel
        case 23: case 17: return 7.5f;    // packed dirt; "rock" that is soil by its picture (Look)
        default: return 0;
    }
}

template <class T> T& Of(uintptr_t b, int off) { return *(T*)(b + off); }

Wheel& WheelOf(uintptr_t bp, int w) {
    Wheel* old = g_wheels;
    for (Wheel& q : g_wheels) { if (q.bp == bp && q.w == w) return q; if (q.t < old->t) old = &q; }
    *old = Wheel{};
    old->bp = bp; old->w = w;
    return *old;
}

// ---- picture ----
IDirect3DDevice9* g_dev = nullptr;
IDirect3DVertexBuffer9 *g_vb = nullptr, *g_vbFar = nullptr;
IDirect3DIndexBuffer9* g_ib = nullptr;
IDirect3DVertexDeclaration9* g_decl = nullptr;
IDirect3DVertexShader9 *g_vs = nullptr, *g_vsZ = nullptr;   // g_vsZ: only where it is, for the passes that write depth and stencil
IDirect3DPixelShader9 *g_psNone = nullptr, *g_ps = nullptr;
IDirect3DStateBlock9* g_sb = nullptr;
bool g_fail = false;
struct Pool { unsigned epoch = 1; int head = 0; };
Pool g_pool[2];                            // the two buffers' present filling (the near tiles', the far ones'), how full they are
int g_nFar = 0;                            // triangles far off
int g_nv = 0, g_nDug = 0, g_nAll = 0, g_nHole = 0;   // of this picture; g_nHole: of the dug ones those with a hole, the others are flat so far off
bool g_open = false;                       // it has holes
float g_vp[4][4], g_cam[3], g_near = kNear, g_farEnd = kFar, g_half = kHalf, g_quarter = kQuarter;
float g_zoom = 1;   // Photo Mode: how much farther the ruts keep their depth and their points. By size in the picture, not by distance (user 2026-12-29: "loses depth when i zoom in/out of photo mode")
float g_sun[3] = {}, g_shade = 0;          // to the sun (world), how much its shadows count

bool Make(IDirect3DDevice9* d) {
    if (g_fail) return false;
    if (g_dev == d && g_sb) return true;
    RutsRelease();
    g_dev = d;
    static const D3DVERTEXELEMENT9 k[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, {0, 12, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, {0, 28, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0}, D3DDECL_END()};
    if (FAILED(d->CreateVertexBuffer(kMaxV * sizeof(Vert), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &g_vb, nullptr)) ||
        FAILED(d->CreateVertexBuffer(kMaxV * sizeof(Vert), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &g_vbFar, nullptr)) ||
        FAILED(d->CreateIndexBuffer(kMaxI * 4, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_DEFAULT, &g_ib, nullptr)) || FAILED(d->CreateVertexDeclaration(k, &g_decl)) ||
        FAILED(d->CreateVertexShader(kVsRut, &g_vs)) || FAILED(d->CreateVertexShader(kVsRutZ, &g_vsZ)) || FAILED(d->CreatePixelShader(kPsRutNone, &g_psNone)) || FAILED(d->CreatePixelShader(kPsRut, &g_ps)) || FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_sb))) {
        RutsRelease();
        g_fail = true;
        Log("ruts: not on this graphics card");
        return false;
    }
    return true;
}

// How dark a rut h inches deep is drawn (VS_Rut: how much of it there is, times the sky it has lost), and how deep one is that is drawn that dark. Far off
// one point stands for many: from their mean depth a narrow or shallow rut came out next to nothing, for its darkness goes by the depth twice over
// (user 2026-12-29: "the ruts sometimes disappear on far and on high speed").
float Much(float h) { return std::clamp(-h * 1.6f - 0.08f, 0.0f, 1.0f); }
float Darkness(float h) { return Much(h) * (1 - std::exp(std::min(h, 0.0f) * 0.34f)); }
float DepthOf(float dark) {
    constexpr int n = 256;
    constexpr float kStep = 12.0f / n;
    static float k[n + 1] = {-1};
    if (k[0] < 0) for (int i = 0; i <= n; ++i) k[i] = Darkness(-i * kStep);
    if (dark <= 0) return 0;
    const int i = (int)(std::upper_bound(k, k + n + 1, dark) - k);   // the first above it
    if (i > n) return -12.0f;
    return -(i - 1 + (dark - k[i - 1]) / std::max(k[i] - k[i - 1], 1e-6f)) * kStep;
}

// a tile's triangles. Several at a time, on the processor's other cores (jobs.h): it writes to its own tile only, and reads heights and grounds of those beside it.
constexpr int kEdge = 6, kSide = kN + 2 + 2 * kEdge;
struct FarPoint { float h, sx, sz, dark; int damp; };
struct Bench {   // a thread's own room for it
    float h[kSide][kSide], y[kSide][kSide], deep[kSide][kSide], soft[kSide][kSide], row[kSide][kSide], dk[kSide][kSide];
    uint8_t st[kSide][kSide], damp[kSide][kSide];
    int at[kSide][kSide], id[17][17];
    FarPoint sum[17][17];
    std::vector<uint16_t> beside;
};
Bench g_bench[kJobThreads];
void Shape(Tile& t, int lod, Bench& own) {
    t.dirty = false;
    t.v.clear(); t.dug.clear(); t.all.clear();
    t.epoch = 0;
    t.lod = lod;
    constexpr int B = kEdge, M = kSide;         // points -B .. kN + 1 + B
    auto &h = own.h, &y = own.y, &deep = own.deep, &soft = own.soft, &row = own.row, &dk = own.dk;
    auto &st = own.st, &damp = own.damp;
    auto& at = own.at;
    int side[3][3];
    for (int p = 0; p < 3; ++p) for (int q = 0; q < 3; ++q) side[p][q] = p == 1 && q == 1 ? -2 : Find(t.x + p - 1, t.z + q - 1, t.y0, false);
    for (int i = 0; i < M; ++i) for (int j = 0; j < M; ++j) {
        const int a = i - B, b = j - B, k = side[a < 0 ? 0 : a >= kN ? 2 : 1][b < 0 ? 0 : b >= kN ? 2 : 1];
        const Tile* o = k == -2 ? &t : k < 0 ? nullptr : g_tiles[k].get();
        h[i][j] = o ? o->h[a & 31][b & 31] : 0; y[i][j] = o ? o->y[a & 31][b & 31] : 0; st[i][j] = o ? o->st[a & 31][b & 31] : 0; damp[i][j] = o ? o->damp[a & 31][b & 31] : 160;
        at[i][j] = -1;
    }
    // where the soil ends (planks, the edge of what is known) the hole does too
    // steep walls stand in teeth on a grid: a light filter over the points
    bool plain = true;
    for (int i = 0; i < M; ++i) for (int j = 0; j < M; ++j) plain = plain && st[i][j] == 1;
    if (plain) {
        for (int i = 0; i < M; ++i) { row[i][0] = h[i][0]; row[i][M - 1] = h[i][M - 1]; for (int j = 1; j < M - 1; ++j) row[i][j] = (h[i][j - 1] + 2 * h[i][j] + h[i][j + 1]) * 0.25f; }
        for (int j = 0; j < M; ++j) { deep[0][j] = row[0][j]; deep[M - 1][j] = row[M - 1][j]; }
        for (int i = 1; i < M - 1; ++i) for (int j = 0; j < M; ++j) deep[i][j] = (row[i - 1][j] + 2 * row[i][j] + row[i + 1][j]) * 0.25f;
    }
    for (int i = 0; i < M && !plain; ++i) for (int j = 0; j < M; ++j) {
        float sum = 0, w = 0;
        for (int p = std::max(i - 1, 0); p <= std::min(i + 1, M - 1); ++p) for (int q = std::max(j - 1, 0); q <= std::min(j + 1, M - 1); ++q)
            if (st[p][q] == 1) { const float k = (p == i ? 2.0f : 1.0f) * (q == j ? 2.0f : 1.0f); sum += h[p][q] * k; w += k; }
        soft[i][j] = w > 0 ? sum / w : 0;
    }
    for (int i = 0; i < M && !plain; ++i) for (int j = 0; j < M; ++j) {
        bool edge = st[i][j] != 1;
        for (int p = std::max(i - 1, 0); p <= std::min(i + 1, M - 1); ++p) for (int q = std::max(j - 1, 0); q <= std::min(j + 1, M - 1); ++q) edge = edge || st[p][q] != 1;
        deep[i][j] = edge && soft[i][j] < 0 ? 0 : soft[i][j];
    }
    // towards the sun: what stands above the line to it
    const float flat = std::hypot(g_sun[0], g_sun[2]), rise = g_sun[1] / std::max(flat, 0.05f) * kCell;
    const auto dark = [&](int i, int j) {
        if (flat < 0.05f || g_sun[1] <= 0) return 0.0f;
        float over = 0;
        for (float s = 1; s <= 5; s += 1) {
            const float x = i + g_sun[0] / flat * s, z = j + g_sun[2] / flat * s;
            const int a = (int)x, b = (int)z;
            const float u = x - a, v = z - b;
            const float up = (deep[a][b] * (1 - u) + deep[a + 1][b] * u) * (1 - v) + (deep[a][b + 1] * (1 - u) + deep[a + 1][b + 1] * u) * v;
            over = std::max(over, up - deep[i][j] - s * rise);
        }
        return std::min(over / 1.6f, 1.0f);
    };
    if (lod) {   // far off: flat, each point stands for the ground round it
        const int s = 2 << (lod - 1), n = kN / s;
        using P = FarPoint;
        auto& sum = own.sum;
        for (int i = B - s; i <= B + kN + s; ++i) for (int j = B - s; j <= B + kN + s; ++j)
            if (i >= 0 && j >= 0 && i < M && j < M) dk[i][j] = deep[i][j] < -0.4f && i > 0 && j > 0 && i < M - 6 && j < M - 6 && i > 5 && j > 5 ? dark(i, j) : 0.0f;
        for (int a = 0; a <= n; ++a) for (int b = 0; b <= n; ++b) {
            P& q = sum[a][b];
            q = {};
            float w = 0, seen = 0;
            const bool old = TestOld(kOldFarRuts);
            int m = 0, wet = 0;
            for (int p = 1 - s; p < s; ++p) for (int r = 1 - s; r < s; ++r) {
                const int i = B + a * s + p, j = B + b * s + r;
                const float k = (float)((s - std::abs(p)) * (s - std::abs(r)));
                w += k;
                const float u = old ? 1.0f : Much(deep[i][j]);
                q.h += k * (old ? std::min(deep[i][j], 0.0f) : Darkness(deep[i][j]));
                q.sx += k * u * (deep[i + 1][j] - deep[i - 1][j]); q.sz += k * u * (deep[i][j + 1] - deep[i][j - 1]);
                q.dark += k * u * dk[i][j];
                if (st[i][j] == 1) { ++m; wet += damp[i][j]; }
            }
            if (!old) { q.h = DepthOf(q.h / w) * w; seen = std::max(Much(q.h / w), 0.02f); q.sx /= seen; q.sz /= seen; q.dark = std::min(q.dark / seen, w); }
            q.h /= w; q.sx /= w * 2 * kCell; q.sz /= w * 2 * kCell; q.dark /= w; q.damp = m ? wet / m : 160;
        }
        // the ground's height where no wheel has been near: from the level, close to what is known beside it
        const auto ground = [&](int a, int b, float& out) {
            const int i = B + a * s, j = B + b * s;
            if (st[i][j] == 1) { out = y[i][j]; return true; }
            float near_ = 0;
            bool any = false;
            for (int r = 1; r <= B && !any; ++r) for (int p = -r; p <= r && !any; ++p) for (int q = -r; q <= r && !any; ++q)
                if (std::max(std::abs(p), std::abs(q)) == r && i + p >= 0 && j + q >= 0 && i + p < M && j + q < M && st[i + p][j + q] == 1) { near_ = y[i + p][j + q]; any = true; }
            return any && Under(t, i - B, j - B, near_, 14, out) != nullptr;
        };
        auto& id = own.id;
        for (auto& r : id) std::fill(std::begin(r), std::end(r), -1);
        const auto point = [&](int a, int b) {
            if (id[a][b] == -1) {
                float g = 0;
                if (!ground(a, b, g)) id[a][b] = -2;
                else {
                    const P& q = sum[a][b];
                    id[a][b] = (int)t.v.size();
                    t.v.push_back({(t.x * kN + a * s) * kCell, g, (t.z * kN + b * s) * kCell, q.h, q.sx, q.sz, q.dark, D3DCOLOR_ARGB(255, q.damp, 0, 0)});
                }
            }
            return id[a][b];
        };
        for (int a = 0; a < n; ++a) for (int b = 0; b < n; ++b) {
            if (std::min({sum[a][b].h, sum[a + 1][b].h, sum[a][b + 1].h, sum[a + 1][b + 1].h}) > -0.06f) continue;
            const int p = point(a, b), q = point(a + 1, b), r = point(a, b + 1), e = point(a + 1, b + 1);
            if (p < 0 || q < 0 || r < 0 || e < 0) continue;
            const uint16_t k[6] = {(uint16_t)p, (uint16_t)q, (uint16_t)r, (uint16_t)q, (uint16_t)e, (uint16_t)r};
            t.all.insert(t.all.end(), k, k + 6);
        }
        return;
    }
    const auto put = [&](int i, int j) {
        if (at[i][j] < 0) {
            at[i][j] = (int)t.v.size();
            t.v.push_back({(t.x * kN + i - B) * kCell, y[i][j], (t.z * kN + j - B) * kCell, deep[i][j], (deep[i + 1][j] - deep[i - 1][j]) / (2 * kCell), (deep[i][j + 1] - deep[i][j - 1]) / (2 * kCell), dark(i, j), D3DCOLOR_ARGB(255, damp[i][j], 0, 0)});
        }
        return (uint16_t)at[i][j];
    };
    auto& beside = own.beside;
    beside.clear();
    for (int i = B; i < B + kN; ++i) for (int j = B; j < B + kN; ++j) {
        if (st[i][j] != 1 || st[i + 1][j] != 1 || st[i][j + 1] != 1 || st[i + 1][j + 1] != 1) continue;
        if (std::max({y[i][j], y[i + 1][j], y[i][j + 1], y[i + 1][j + 1]}) - std::min({y[i][j], y[i + 1][j], y[i][j + 1], y[i + 1][j + 1]}) > 20) continue;   // two floors
        const float lo = std::min({deep[i][j], deep[i + 1][j], deep[i][j + 1], deep[i + 1][j + 1]}), hi = std::max({deep[i][j], deep[i + 1][j], deep[i][j + 1], deep[i + 1][j + 1]});
        if (lo > -0.05f && hi < 0.05f) continue;
        const uint16_t a = put(i, j), b = put(i + 1, j), c = put(i, j + 1), e = put(i + 1, j + 1);
        // along the crease, not across it
        const bool turn = std::fabs(deep[i][j] - deep[i + 1][j + 1]) > std::fabs(deep[i + 1][j] - deep[i][j + 1]);
        const uint16_t k[6] = {a, b, turn ? c : e, turn ? b : a, e, c};
        auto& list = lo <= -0.05f ? t.dug : beside;
        list.insert(list.end(), k, k + 6);
    }
    t.all.assign(beside.begin(), beside.end());
    t.low = 1e9f; t.high = -1e9f;
    for (const Vert& p : t.v) { t.low = std::min(t.low, p.y + std::min(p.h, 0.0f)); t.high = std::max(t.high, p.y + std::max(p.h, 0.0f)); }
}
// Can any of it be in the picture? (g_vp is this picture's.) They are drawn nine times over.
bool InView(const Tile& t) {
    const float at[3] = {(t.x + 0.5f) * kTile, (t.low + t.high) * 0.5f, (t.z + 0.5f) * kTile};
    const float dx = at[0] - g_cam[0], dy = at[1] - g_cam[1], dz = at[2] - g_cam[2], half = (t.high - t.low) * 0.5f;
    const float r = std::sqrt(kTile * kTile * 0.5f + half * half) + 2 + 0.02f * std::sqrt(dx * dx + dy * dy + dz * dz);   // (they are moved a little towards the camera)
    for (int k = 0; k < 5; ++k) {   // left, right, bottom, top, near
        float n[4];
        for (int i = 0; i < 4; ++i) n[i] = k == 4 ? g_vp[2][i] : g_vp[3][i] + (k & 1 ? -1.0f : 1.0f) * g_vp[k >> 1][i];
        if (n[0] * at[0] + n[1] * at[1] + n[2] * at[2] + n[3] < -r * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])) return false;
    }
    return true;
}

// this picture's grooves in view, near and far
struct Seen { float z; Tile* t; };
// a buffer's tiles: points stay in it from one picture to the next, only new and changed ones are written, behind the others
bool Upload(int which, const std::vector<Seen>& l, int points) {
    Pool& p = g_pool[which];
    IDirect3DVertexBuffer9* const vb = which ? g_vbFar : g_vb;
    int fresh = 0;
    for (const Seen& s : l) if (s.t->epoch != p.epoch) fresh += (int)s.t->v.size();
    if (p.head + fresh > kMaxV) { ++p.epoch; p.head = 0; fresh = points; }
    if (!fresh) return true;
    Vert* pv = nullptr;
    if (FAILED(vb->Lock(p.head * sizeof(Vert), fresh * sizeof(Vert), (void**)&pv, p.head ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD))) return false;
    for (const Seen& s : l) {
        Tile& t = *s.t;
        if (t.epoch == p.epoch || t.v.empty()) continue;
        std::memcpy(pv, t.v.data(), t.v.size() * sizeof(Vert));
        pv += t.v.size();
        t.epoch = p.epoch; t.base = p.head;
        p.head += (int)t.v.size();
    }
    vb->Unlock();
    return true;
}
bool Fill(const CamView& cv) {
    const Timed timed(kTFill);
    g_nv = g_nDug = g_nAll = g_nFar = g_nHole = 0;
    static unsigned frame = 0;
    ++frame;
    static std::vector<Seen> seen, list[2];
    seen.clear(); list[0].clear(); list[1].clear();
    const float k = 1.0f / std::sqrt(1 + cv.tanX * cv.tanX);
    int waiting = 0;
    const bool photo = PhotoActive() || g_test.rutPhoto;
    const float farMost = photo ? kFarPhoto : kFar;
    g_zoom = photo && !TestOld(kOldRutZoom) ? std::clamp(1.6f * 0.84f / std::max(cv.tanX, 0.05f), 1.6f, 8.0f) : 1.0f;
    const float nearMost = kNear * g_zoom, halfMost = kHalf * g_zoom, quarterMost = std::min(kQuarter * g_zoom, farMost);
    const int room = g_test.rutCap ? g_test.rutCap : photo ? kMaxV : kRideV;
    for (size_t i = 0; i < g_tiles.size(); ++i) {
        const float dx = (g_pos[i].x + 0.5f) * kTile - cv.pos[0], dz = (g_pos[i].z + 0.5f) * kTile - cv.pos[2], d2 = dx * dx + dz * dz;
        if ((i & 63) == (frame & 63) && d2 > 4 * nearMost * nearMost)   // all its points aren't kept there, nor any where it isn't seen
            if (Tile& t = *g_tiles[i]; !t.v.empty() && (!t.lod || d2 > (farMost + 400) * (farMost + 400))) { std::vector<Vert>().swap(t.v); std::vector<uint16_t>().swap(t.dug); std::vector<uint16_t>().swap(t.all); t.dirty = true; }
        if (d2 > (farMost + 70) * (farMost + 70)) continue;
        const float flat = dx * cv.fwd[0] + dz * cv.fwd[2];
        if (d2 > 1e6f && flat < 0 && std::fabs(cv.fwd[1]) < 0.5f) continue;   // behind
        Tile* const p = g_tiles[i].get();
        const float dy = p->y0 - cv.pos[1];
        const float z = flat + dy * cv.fwd[1], x = dx * cv.right[0] + dy * cv.right[1] + dz * cv.right[2];
        if (z < -170 || (std::fabs(x) - z * cv.tanX) * k > 170) continue;
        seen.push_back({d2 + dy * dy, p});
        waiting += p->v.empty() && p->dirty;
    }
    if (seen.empty()) return false;
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.z < b.z; });
    int all = 0, dug = 0, far_ = 0, v[2] = {}, shaped = 0, coarse = 0;
    int allDrawn = 0, dugDrawn = 0;   // (the tiles out of the picture keep their place among the points, or the room for them would go to and fro)
    float end = farMost;
    const int most = waiting > 150 ? 48 : 10;
    // first which ones need their triangles made anew, then those all at once
    static std::vector<std::pair<Tile*, int>> jobs;
    jobs.clear();
    for (size_t n = 0; n < seen.size(); ++n) {
        Tile& t = *seen[n].t;
        const float z = seen[n].z;
        int want = z < g_half * g_half ? 0 : z < g_quarter * g_quarter ? 1 : 2;
        if (want > t.lod && z < (t.lod ? g_quarter * g_quarter : g_half * g_half) * 1.2f) want = t.lod;   // not to and fro at the border
        const bool other = want != t.lod;
        if (!want) {
            // the near ones at once, further away one after the other
            if ((t.dirty || other) && (z < 350 * 350 || other || t.v.empty() ? shaped < 24 : shaped < 5 && (n + frame) % 4 == 0)) { jobs.push_back({&t, 0}); ++shaped; }
        } else if ((t.dirty || other) && coarse < most && (other || t.v.empty() || (n + frame) % 16 == 0)) { jobs.push_back({&t, want}); ++coarse; }
    }
    {
        const Timed shaping(kTShape);
        DepthOf(0);   // its table, before several ask for it
        const float sunWas = g_sun[0];
        if (TestOld(kCheckJobs)) g_sun[0] *= 1 + (frame % 997) * 1e-5f;   // another sun for every picture: one value in six shows a different rounding
        const auto one = [&](int i, int w) { Shape(*jobs[i].first, jobs[i].second, g_bench[w]); };
        if (TestOld(kOldJobs)) for (int i = 0; i < (int)jobs.size(); ++i) one(i, 0);
        else Jobs((int)jobs.size(), one);
        if (TestOld(kCheckJobs)) {   // the same again on one thread: is it the same?
            static int tiles = 0, wrong = 0, near_ = 0, count = 0;
            static float most = 0;
            static DWORD told = 0;
            for (const auto& [t, lod] : jobs) {
                const auto v = t->v; const auto dug = t->dug, all2 = t->all;
                Shape(*t, lod, g_bench[0]);
                ++tiles;
                if (v.size() != t->v.size()) ++count;
                else for (size_t q = 0; q < v.size(); ++q) for (int e = 0; e < 7; ++e) most = std::max(most, std::fabs((&v[q].x)[e] - (&t->v[q].x)[e]));
                const int before = wrong;
                wrong += v.size() != t->v.size() || std::memcmp(v.data(), t->v.data(), v.size() * sizeof(Vert)) || dug != t->dug || all2 != t->all;
                if (!lod) near_ += wrong - before;
            }
            if (GetTickCount() - told > 5000) { told = GetTickCount(); Log("ruts check: %d tiles shaped by the helpers, %d not the same as on one thread (%d of them near ones, %d with another number of points), at most %.7f apart", tiles, wrong, near_, count, most); }
        }
        g_sun[0] = sunWas;
    }
    for (size_t n = 0; n < seen.size(); ++n) {
        Tile& t = *seen[n].t;
        const float z = seen[n].z;
        if (t.v.empty()) continue;
        // no room for all: from here on fewer points, never a gap with more behind it (user 2026-12-28)
        const auto fits = [&] { return v[t.lod ? 1 : 0] + (int)t.v.size() <= room && all + dug + far_ + (int)(t.all.size() + t.dug.size()) <= kMaxI; };
        if (!t.lod && !fits()) { g_half = std::min(g_half, std::max(std::sqrt(z), 300.0f)); Shape(t, 1, g_bench[0]); }
        if (t.lod == 1 && !fits()) { g_quarter = std::min(g_quarter, std::max(std::sqrt(z), 600.0f)); Shape(t, 2, g_bench[0]); }
        if (!fits()) { end = std::max(std::sqrt(z) - 70, 400.0f); break; }
        if (t.v.empty()) continue;
        const int w = t.lod ? 1 : 0;
        v[w] += (int)t.v.size();
        if (w) { far_ += (int)t.all.size(); list[1].push_back(seen[n]); continue; }
        all += (int)t.all.size(); dug += (int)t.dug.size();
        if (!TestOld(kOldRuts) && !InView(t)) continue;
        allDrawn += (int)t.all.size(); dugDrawn += (int)t.dug.size();
        list[0].push_back(seen[n]);
    }
    // flat, or gone, before the last one, and not from one picture to the next
    if (v[0] < room * 0.8f) g_half = std::min(g_half + (photo ? 60 * g_zoom : 8.0f), halfMost);
    if (v[1] < room * 0.8f) g_quarter = std::min(g_quarter + (photo ? 120 * g_zoom : 16.0f), quarterMost);
    g_near = std::min({g_half - 100, g_near + (photo ? 40 * g_zoom : 4.0f), nearMost});
    g_farEnd = std::min({end, g_farEnd + (photo ? 400 : 20), farMost});
    all = allDrawn; dug = dugDrawn;
    if (!all && !dug && !far_) return false;
    if (!Upload(0, list[0], v[0]) || !Upload(1, list[1], v[1])) return false;
    uint32_t* pi = nullptr;
    if (FAILED(g_ib->Lock(0, (all + dug + far_) * 4, (void**)&pi, D3DLOCK_DISCARD))) return false;
    uint32_t *a = pi, *b = pi + dug, *c = pi + dug + all;
    const auto copy = [](uint32_t* __restrict to, const std::vector<uint16_t>& from, int base) { const uint16_t* __restrict p = from.data(); const int n = (int)from.size(); for (int i = 0; i < n; ++i) to[i] = (uint32_t)(p[i] + base); return to + n; };
    int hole = 0;
    for (const Seen& s : list[0]) {
        a = copy(a, s.t->dug, s.t->base); b = copy(b, s.t->all, s.t->base);
        const float dx = (s.t->x + 0.5f) * kTile - cv.pos[0], dz = (s.t->z + 0.5f) * kTile - cv.pos[2], reach = g_near + kTile * 0.71f + 12;
        if (dx * dx + dz * dz < reach * reach || TestOld(kOldRuts)) hole = (int)(a - pi);
    }
    for (const Seen& s : list[1]) c = copy(c, s.t->all, s.t->base);
    g_ib->Unlock();
    static float nearLeast = 1e9f, farLeast = 1e9f;   // since the last line in the log
    static int lateMost = 0;
    nearLeast = std::min(nearLeast, g_near); farLeast = std::min(farLeast, g_farEnd); lateMost = std::max(lateMost, waiting);
    if (static DWORD told = 0; GetTickCount() - told > (g_test.on && g_test.rutLog ? 2000u : 30000u)) {
        told = GetTickCount();
        Log("ruts use: %d tiles (%d given up), %d in view (at most %d not ready), %d + %d points of %d, holes to %.0f in (least %.0f), seen to %.0f in (least %.0f)", (int)g_tiles.size(), g_gone, (int)seen.size(), lateMost, v[0], v[1], room, g_near, nearLeast, g_farEnd, farLeast);
        nearLeast = farLeast = 1e9f; lateMost = 0;
    }
    g_nv = g_pool[0].head; g_nDug = dug / 3; g_nAll = (dug + all) / 3; g_nFar = far_ / 3; g_nHole = hole / 3;
    return true;
}
using Draw_t = RiderMaskDraw;
Draw_t g_draw = nullptr;
struct Step { DWORD func, ref, mask, write, pass, z, zwrite; float bias, deep; };
void Do(IDirect3DDevice9* d, const Step& s, bool all = false, bool heaps = false, bool hole = false) {   // heaps: only the soil beside the grooves; hole: only where they are not flat
    d->SetRenderState(D3DRS_STENCILFUNC, s.func);
    d->SetRenderState(D3DRS_STENCILREF, s.ref);
    d->SetRenderState(D3DRS_STENCILMASK, s.mask);
    d->SetRenderState(D3DRS_STENCILWRITEMASK, s.write);
    d->SetRenderState(D3DRS_STENCILPASS, s.pass);
    d->SetRenderState(D3DRS_ZFUNC, s.z);
    d->SetRenderState(D3DRS_ZWRITEENABLE, s.zwrite);
    d->SetRenderState(D3DRS_DEPTHBIAS, *(const DWORD*)&s.bias);
    const float k[4] = {s.deep, g_near, 1 / (350.0f * g_zoom), s.bias == -2e-5f ? 0.004f : 0.0f};   // the grid's points lie on the level's triangles, its squares not quite: a little towards the camera
    d->SetVertexShaderConstantF(4, k, 1);
    const int from = heaps ? g_nDug : 0;
    if (const int n = (all ? g_nAll : hole ? g_nHole : g_nDug) - from; n > 0) {
        if (g_draw) g_draw(d, D3DPT_TRIANGLELIST, 0, 0, g_nv, from * 3, n);
        else d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, g_nv, from * 3, n);
    }
    if (all && !heaps && g_nFar) {
        d->SetStreamSource(0, g_vbFar, 0, sizeof(Vert));
        if (g_draw) g_draw(d, D3DPT_TRIANGLELIST, 0, 0, g_pool[1].head, g_nAll * 3, g_nFar);
        else d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, g_pool[1].head, g_nAll * 3, g_nFar);
        d->SetStreamSource(0, g_vb, 0, sizeof(Vert));
    }
}
void States(IDirect3DDevice9* d) {
    static const struct { D3DRENDERSTATETYPE s; DWORD v; } k[] = {{D3DRS_ZENABLE, TRUE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE},
        {D3DRS_FOGENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0}, {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_CLIPPING, TRUE}, {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_SLOPESCALEDEPTHBIAS, 0},
        {D3DRS_STENCILENABLE, TRUE}, {D3DRS_TWOSIDEDSTENCILMODE, FALSE}, {D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP}, {D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP}};
    for (const auto& e : k) d->SetRenderState(e.s, e.v);
    d->SetVertexDeclaration(g_decl);
    d->SetStreamSource(0, g_vb, 0, sizeof(Vert));
    d->SetStreamSourceFreq(0, 1);
    d->SetIndices(g_ib);
    d->SetVertexShader(TestOld(kOldRuts) ? g_vs : g_vsZ);
    d->SetPixelShader(g_psNone);
    d->SetVertexShaderConstantF(0, &g_vp[0][0], 4);
    const float cam[4] = {g_cam[0], g_cam[1], g_cam[2], g_farEnd};
    d->SetVertexShaderConstantF(5, cam, 1);
}
constexpr DWORD kKeep = D3DSTENCILOP_KEEP, kSet = D3DSTENCILOP_REPLACE;

// before the riders: the ground's depth out of the grooves, theirs in
void Open(IDirect3DDevice9* d) {
    const Timed timed(kTOpen);
    if (g_test.on && g_test.rutLog) {
        static DWORD at = 0; static int n = 0;
        ++n;
        ++g_abN[TestOld(kOldJobs | kOldWave)];
        if (static DWORD told = GetTickCount(); g_test.cpuAB && GetTickCount() - told > 12000) {
            told = GetTickCount();
            for (int m = 1; m >= 0; --m) Log("ruts ab %s: %d pictures, ms each: bikes %.3f, opening %.3f, of that shapes %.3f", m ? "old" : "new", g_abN[m], g_ab[m][kTBike] / std::max(g_abN[m], 1), g_ab[m][kTOpen] / std::max(g_abN[m], 1), g_ab[m][kTShape] / std::max(g_abN[m], 1));
            std::memset(g_ab, 0, sizeof g_ab); g_abN[0] = g_abN[1] = 0;
        }
        if (const DWORD t = GetTickCount(); t - at > 5000) {
            if (at) Log("ruts cost: ms a frame: bikes %.3f, opening %.3f (of that shapes %.3f, buffers with them %.3f), lid %.3f, light %.3f | %d + %d + %d far triangles, %d + %d points, %d tiles", g_ms[kTBike] / n, g_ms[kTOpen] / n, g_ms[kTShape] / n, g_ms[kTFill] / n, g_ms[kTLid] / n, g_ms[kTLight] / n, g_nDug, g_nAll, g_nFar, g_nv, g_pool[1].head, (int)g_tiles.size());
            at = t; n = 0;
            for (double& m : g_ms) m = 0;
        }
    }
    g_open = false;
    CamView cv;
    if (!RutsOn() || !CameraView(cv) || !RiderMaskOwn(d, g_draw)) return;
    g_shownAt = GetTickCount(); ++g_shownN;
    if (!g_tiles.empty()) Meshes();   // the level may have gone without a wheel turning since: its triangles with it
    if (!Make(d)) return;
    D3DMATRIX v, p;
    if (FAILED(d->GetTransform(D3DTS_VIEW, &v)) || FAILED(d->GetTransform(D3DTS_PROJECTION, &p))) return;
    for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) { g_vp[j][i] = 0; for (int k = 0; k < 4; ++k) g_vp[j][i] += v.m[i][k] * p.m[k][j]; }
    std::copy(cv.pos, cv.pos + 3, g_cam);
    if (!Fill(cv)) return;
    g_sb->Capture();
    States(d);
    Do(d, {D3DCMP_ALWAYS, 0x80, 0xFF, 0x80, kSet, D3DCMP_LESSEQUAL, FALSE, -2e-5f, 0});   // where the ground is seen
    Do(d, {D3DCMP_EQUAL, 0x80, 0x80, 0, kKeep, D3DCMP_ALWAYS, TRUE, 0, 1}, false, false, true);   // there the groove, whatever part of it
    Do(d, {D3DCMP_EQUAL, 0x80, 0x80, 0, kKeep, D3DCMP_LESS, TRUE, 0, 1}, false, false, true);     // ... and then what of it is nearest
    g_sb->Apply();
    g_open = true;
    ProfMark(d, "ruts open");
}
// after them: the old surface again
void Lid(IDirect3DDevice9* d) {
    const Timed timed(kTLid);
    if (!g_open || !RiderMaskOwn(d, g_draw)) return;
    g_sb->Capture();
    States(d);
    Do(d, {D3DCMP_EQUAL, 0xC1, 0x81, 0x40, kSet, D3DCMP_LESS, FALSE, 0, 0}, false, false, true);        // riders under it
    Do(d, {D3DCMP_EQUAL, 0xC1, 0xC1, 0, kKeep, D3DCMP_ALWAYS, TRUE, -16e-5f, 0}, false, false, true);   // a little nearer there: what is laid over the ground stays off them
    Do(d, {D3DCMP_EQUAL, 0x80, 0x81, 0, kKeep, D3DCMP_LESS, TRUE, 1e-5f, 0}, false, false, true);
    // (0x40 stays, on riders' pixels only: whoever reads it later asks for none of them)
    if (TestOld(kOldRuts)) Do(d, {D3DCMP_ALWAYS, 0, 0xFF, 0x40, kSet, D3DCMP_ALWAYS, FALSE, 0, 0});
    g_sb->Apply();
    ProfMark(d, "ruts lid");
}

int __cdecl OpenHook(int what) {   // 0x59C6DE: the riders and bikes
    if (auto* d = *(IDirect3DDevice9**)0x79CC4C; d && !*(volatile uint8_t*)0x7656E4) Open(d);
    return ((int(__cdecl*)(int))0x5B2180)(what);
}
int __cdecl LidHook(int what) {    // 0x59C972: what of them is see-through
    const int r = ((int(__cdecl*)(int))0x5B2180)(what);
    if (auto* d = *(IDirect3DDevice9**)0x79CC4C; d && !*(volatile uint8_t*)0x7656E4) Lid(d);
    return r;
}

}  // namespace

bool RutsOn() {
    if (TestOff(kOffRuts)) return false;
    if (g_test.on && g_test.ruts >= 0) return g_test.ruts > 0 && DirtOn();
    return g_cfg.ruts && DirtOn();
}

void InstallRuts() {
    static const uint8_t kOpen[5] = {0xE8, 0x9D, 0x5A, 0x01, 0x00}, kLid[5] = {0xE8, 0x09, 0x58, 0x01, 0x00};
    if (std::memcmp((const void*)0x59C6DE, kOpen, 5) || std::memcmp((const void*)0x59C972, kLid, 5)) { g_fail = true; Log("ruts: unexpected bytes, off"); return; }
    const struct { uintptr_t at; void* fn; } k[] = {{0x59C6DE, (void*)&OpenHook}, {0x59C972, (void*)&LidHook}};
    for (const auto& q : k) {
        DWORD old;
        const int32_t rel = (int32_t)((uintptr_t)q.fn - (q.at + 5));
        VirtualProtect((void*)(q.at + 1), 4, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)(q.at + 1), &rel, 4);
        VirtualProtect((void*)(q.at + 1), 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)q.at, 5);
    }
    Log("ruts: installed (%s)", g_cfg.ruts ? "on" : "off");
}

// The player's last steps (user 2026-12-29: "the unpause stumble on rut bug still happens"): written down only when a fall comes right after a pause.
struct RideStep { DWORD t; float dt, speed, y, vy, press[2], change[2], spring[2], down[2], rut[2]; int air, contact[2]; bool hit[2], on, gap; };
static RideStep g_step[96];
static unsigned g_stepN = 0;
static DWORD g_gapAt = 0;
void RutsFell(int cause) {
    const DWORD now = GetTickCount();
    static int told = 0;
    if (told >= 40) return;
    ++told;
    const bool after = g_gapAt && now - g_gapAt < 4000;
    { const RideStep& s = g_step[(g_stepN + 95) % 96]; Log("fall: cause %d, speed %.1f, air %d, down %.1f %.1f%s", cause, s.speed, s.air, s.down[0], s.down[1], after ? ", soon after a pause:" : ""); }
    if (!after) return;
    unsigned from = g_stepN > 96 ? g_stepN - 96 : 0;
    for (unsigned i = from; i < g_stepN; ++i) if (g_step[i % 96].gap) { from = std::max(from, i > 4 ? i - 4 : 0u); break; }
    for (unsigned i = from; i < g_stepN; ++i) {
        if (i >= from + 24 && i + 14 < g_stepN) continue;   // the first ones after the pause, and the last ones
        const RideStep& s = g_step[i % 96];
        Log("  %s%+5ld ms dt %.4f speed %.1f y %.3f vy %+.2f air %d on %d | rear hit %d contact %d press %.3f change %+.3f spring %.3f rut %.1f down %.1f | front %d %d %.3f %+.3f %.3f %.1f %.1f", s.gap ? "PAUSE " : "", (long)(s.t - g_gapAt), s.dt, s.speed, s.y, s.vy, s.air, s.on,
            s.hit[0], s.contact[0], s.press[0], s.change[0], s.spring[0], s.rut[0], s.down[0], s.hit[1], s.contact[1], s.press[1], s.change[1], s.spring[1], s.rut[1], s.down[1]);
    }
}

void RutsBike(uintptr_t bp, float (&back)[2]) {
    back[0] = back[1] = 0;
    const Timed timed(kTBike);
    if (g_fail || Of<uint32_t>(bp, 0) != 0x61D240) return;
    const DWORD now = GetTickCount();
    // only where the picture has the holes: not in split screen, with the game's own anti-aliasing, in the menus
    static DWORD last = 0, resumed = 0;   // after a pause the first steps can come before the first picture
    static bool was = false;
    if (now - last > 250) resumed = was ? now : now - 1000;
    if (g_test.on && g_test.rutStall && now - last > 250) { resumed = now - 450; g_shownAt = now - 1000; }
    last = now;
    // Counted in steps, not in time (user 2026-12-29: "the unpause stumble on rut bug still happens"): after a pause the game takes a few steps, then waits for the menu to go.
    // 400 ms of the clock ran out in there, the ruts counted as gone for a step or two, and the ground came up under both wheels.
    Wheel& rear = WheelOf(bp, 0);
    if (rear.pic != g_shownN) { rear.pic = g_shownN; rear.blind = 0; } else if (rear.blind < 1000) ++rear.blind;
    const bool on = RutsOn() && (TestOld(kOldRutPause) ? now - g_shownAt < 400 || now - resumed < 400 : g_shownN && rear.blind < 24);   // (the race behind the start menu too)
    was = on;
    static const int kAt[2] = {0x174, 0x29C};   // rear, front
    const float dt = std::clamp(Of<float>(bp, 0x4C4), 0.0f, 0.1f), steps = std::min(dt * 60, 3.0f), speed = std::fabs(Of<float>(bp, 0x598));
    const bool gas = Of<int>(bp, 0xAD0) != 0, brake = Of<int>(bp, 0xAD8) != 0;
    if (on) Meshes();
    if (static DWORD since = 0; g_test.on && g_test.grounds && on && g_known) { if (!since) since = now; else if (now - since > 4000) { Grounds(); g_test.grounds = false; } }
    static RideStep none;
    RideStep& note = BikeLocalPlayer(bp) == 0 ? g_step[g_stepN++ % 96] : none;
    note = {now, Of<float>(bp, 0x4C4), speed, Of<float>(bp, 0xC), Of<float>(bp, 0x1C)};
    note.air = Of<int>(bp, 0xA28); note.on = on;
    for (int w = 0; w < 2; ++w) {
        const uintptr_t W = bp + kAt[w];
        Wheel& s = WheelOf(bp, w);
        note.hit[w] = Of<uint8_t>(W, 0x120) != 0; note.contact[w] = Of<int>(W, 0xBC); note.press[w] = Of<float>(W, 0xCC); note.change[w] = Of<float>(W, 0xD0); note.spring[w] = Of<float>(W, 0xC8); note.down[w] = s.down;
        const bool gap = now - s.t > 250;   // a pause: it still stands as deep, or the spring throws the bike up
        // A pause is no gap in the rut (user 2026-12-29: "the unpause stumble on rut bug still happens"). The wheel goes on digging from where it stood: with its
        // pass begun anew a strip of the old ground was left standing right under it, twice, because the game takes a step or two and then waits for the menu to go.
        if (gap) { if (TestOld(kOldRutPause)) s.on = s.touched = false; note.gap = true; if (&note != &none) g_gapAt = now; }
        s.t = now;
        if (Of<int>(bp, 0xA28) > 0) s.air = true;
        if (!Of<uint8_t>(W, 0x120)) { s.on = s.touched = false; continue; }
        const float *g = &Of<float>(W, 0x100), *n = &Of<float>(W, 0x74), *a = &Of<float>(W, 0x44);
        const float press = Of<float>(W, 0xCC);
        if (!std::isfinite(g[0] + g[1] + g[2]) || !std::isfinite(n[1]) || !std::isfinite(press)) { s.on = false; continue; }
        const float wx = g[0] - s.at[0], wz = g[2] - s.at[2], travel = std::hypot(wx, wz);
        const float gone = std::hypot(travel, g[1] - s.at[1]);
        static int told = 0;   // tests: the first steps after a pause
        if (g_test.on && g_test.rutLog && BikeLocalPlayer(bp) == 0) {
            if (gap && w == 0) told = 24;
            if (told > 0) { --told; Log("ruts pause: %s%s dt %.4f speed %.1f gone %.1f in | press %.4f change %.4f spring %.4f | down %.2f | air %d contact %d", w ? "front" : "rear", gap ? " (first)" : "", Of<float>(bp, 0x4C4), speed, gone, press, Of<float>(W, 0xD0), Of<float>(W, 0xC8), s.down, Of<int>(bp, 0xA28), Of<int>(W, 0xBC)); }
        }
        const bool elsewhere = gone > 400 || (gap && gone > 12 + speed * 39.37f * dt * 2);
        if (gone > 90 || elsewhere) s.on = s.touched = false;
        if (elsewhere) s.down = 0;   // put elsewhere (a fast bike goes 12 in a step: after a pause the ground was suddenly back under it and threw the rider off)
        const bool touch = Of<int>(W, 0xBC) <= 0 || press - s.down * 0.0254f > 0.1f;   // (the game drops the contact for moments on bumps, the spring still pressed: ruts had gaps)
        const int terrain = Of<uint16_t>(W, 0xF2);
        float most = on && n[1] > 0.5f && !Of<uint32_t>(W, 0xF8) ? MostOf(terrain) : 0;
        if (float y; most > 0 && WaterAt(g[0], g[2], y) && g[1] < y + 1) most = 0;
        const float slide = std::min(std::fabs(Of<float>(W, 8)) / 4.0f, 1.0f);
        // Wear treats a short horizontal segment as a stationary hole. Keep the
        // start until the wheel has travelled far enough to leave a strip.
        const bool moving = travel > 0.05f;
        if (most > 0 && touch) {
            const float load = std::clamp(press / 0.21f, 0.35f, 2.0f);
            const float spin = w == 0 && gas ? 0.25f + 0.75f * std::clamp(1 - speed / 9.0f, 0.0f, 1.0f) : 0.0f, lock = brake && speed > 3 ? 0.5f : 0.0f;
            const float pace = std::min(speed / 22.0f, 1.0f);   // a slow bike leaves a mark, a fast one throws the ground out (user 2026-12-28: "depth should depend on the speed of the bike and how often it was treaded")
            const float work = std::clamp(0.25f * load + 0.8f * slide + 0.6f * spin + lock, 0.0f, 1.0f), deepest = most * (0.35f + 0.40f * pace + 0.25f * work);
            const float share = w == 0 ? 1.0f : 0.6f;
            // a wheel that slides or spins throws the soil against the way the bike points: to the outside of the turn
            const float *g0 = &Of<float>(bp + kAt[0], 0x100), *g1 = &Of<float>(bp + kAt[1], 0x100);
            if (s.on && moving) {
                const float hx = g1[0] - g0[0], hz = g1[2] - g0[2], hl = std::max(std::hypot(hx, hz), 1.0f);
                const float lean = std::clamp(-(hx * wz - hz * wx) / (hl * travel) * 2.5f, -1.0f, 1.0f);
                // a pass: every point under the wheel gets the same, however fast it goes by
                Wear(s.at, g, most * (0.29f + 0.18f * slide + 0.12f * spin + 0.08f * lock) * (0.6f + 0.4f * pace) * load * share * (g_test.on ? g_test.rutDeep : 1.0f), deepest, terrain, std::isfinite(lean) ? lean : 0.0f);
                LitterCrush(s.at, g);
                // (the player's come down out of the air: dirt.cpp)
                if (float dug[3]; w == 0 && speed > 2 && BikeLocalPlayer(bp) < 0 && RutsGround(g, dug)) { const float behind[3] = {-hx / hl, 0, -hz / hl}; LitterSpray(g, behind, speed, 0.25f + 0.5f * slide + 0.4f * spin, dt, dug); }
            }
            if (w == 0 && gas && speed < 3) Wear(g, g, most * 0.60f * dt * (1 - speed / 3), most, terrain);   // spinning on the spot
            if (!s.touched && s.on && s.air && Of<int>(bp, 0xA28) > -60) if (const float hit = std::min(std::fabs(Of<float>(bp, 0xAF8)) / 7.0f, 1.0f); hit > 0.15f) { s.air = false; Wear(g, g, most * 0.22f * hit, most, terrain); }   // landing, once each
        }
        if (!s.on || !touch || most <= 0 || moving) std::copy(g, g + 3, s.at);
        s.touched = touch;
        s.on = true;
        float want = most > 0 ? At(g) * std::clamp((n[1] - 0.5f) * 5.0f, 0.0f, 1.0f) : 0.0f;
        if (gap && TestOld(kOldRutPause)) want = s.down;
        if (g_test.on && g_test.rutSink >= 0) want = on ? g_test.rutSink : 0;
        const float before = s.down;
        note.rut[w] = want;
        if (touch || press - Of<float>(W, 0xC8) > -0.15f) s.down += std::clamp(want - s.down, -0.60f * steps, 0.30f * steps);
        else s.down = want;
        if (std::fabs(s.down) < 1e-3f && std::fabs(before) < 1e-3f) { s.down = 0; continue; }   // (below 0: up on the soil beside a rut)
        const float along = std::max(n[0] * a[0] + n[1] * a[1] + n[2] * a[2], 0.5f), unit = 0.025381f * n[1] / along, m = s.down * unit;
        if (!std::isfinite(m)) continue;
        Of<float>(W, 0xCC) -= m;
        Of<float>(W, 0xD0) -= m;
        for (int i = 0; i < 3; ++i) { Of<float>(W, 0x54 + 4 * i) -= a[i] * m; Of<float>(W, 0x64 + 4 * i) -= a[i] * m; }
        back[w] = (s.down - before) * unit;
        note.down[w] = s.down;
    }
    if (&note != &none && g_test.on && g_test.rutLog) {   // how even it goes on after a pause, against the second of riding before it
        static unsigned gapN = 0;
        if (note.gap) gapN = g_stepN;
        if (gapN && g_stepN == gapN + 24 && g_stepN > 80) {
            float d[2][2] = {}, v[2] = {};
            int flat = 0;   // steps on which the ruts counted as gone
            for (unsigned i = gapN - 3; i <= gapN + 21; ++i) flat += !g_step[i % 96].on;
            for (int k = 0; k < 2; ++k) for (unsigned i = k ? gapN - 3 : gapN - 27; i < (k ? gapN + 21 : gapN - 3); ++i) {
                const RideStep &a = g_step[i % 96], &b = g_step[(i + 1) % 96];
                for (int w = 0; w < 2; ++w) d[k][w] = std::max(d[k][w], std::fabs(b.down[w] - a.down[w]));
                v[k] = std::max(v[k], std::fabs(b.vy - a.vy));
            }
            Log("resume test: %s, speed %.1f, air %d, down %.1f %.1f | largest step of a wheel before %.2f %.2f, after %.2f %.2f in | of the bike's rise before %.2f, after %.2f m/s | ruts gone for %d steps", TestOld(kOldRutPause) ? "old" : "new", speed, note.air, note.down[0], note.down[1], d[0][0], d[0][1], d[1][0], d[1][1], v[0], v[1], flat);
            gapN = 0;
        }
    }
    if (g_test.on && g_test.rutLog && BikeLocalPlayer(bp) == 0) {
        static DWORD at = 0;
        if (now - at > 500) {
            at = now;
            const Wheel &r = WheelOf(bp, 0), &f = WheelOf(bp, 1);
            {   // what lies under it, all layers
                const int i = (int)std::floor(r.at[0] / kCell), j = (int)std::floor(r.at[2] / kCell), n = Find(Cell(i), Cell(j), r.at[1], false);
                char s[300] = {}; int k = 0;
                const float x = i * kCell, z = j * kCell;
                if (n >= 0) for (const Tri& q : g_tiles[n]->tris) {
                    const float u = q.u[0] * x + q.u[1] * z + q.u[2], v = q.v[0] * x + q.v[1] * z + q.v[2];
                    if (u > -1e-3f && v > -1e-3f && u + v < 1.001f && k < 240) k += sprintf_s(s + k, sizeof s - k, " %08X%s %+.1f", q.mat, q.soil ? " soil" : "", q.y[0] * x + q.y[1] * z + q.y[2] - r.at[1]);
                }
                Log("ruts under:%s", s);
            }
            Log("ruts test: on %d speed %.1f gas %d brake %d air %d | bike %.3f m | rear: terrain %d flags %04X touch %d rut %.2f down %.2f press %.3f spring %.3f slide %.1f | front: rut %.2f down %.2f press %.3f | at %.0f %.0f %.0f | %d tiles, %d + %d triangles",
                on, speed, gas, brake, Of<int>(bp, 0xA28), Of<float>(bp, 0xC), Of<uint16_t>(bp + 0x174, 0xF2), Of<uint16_t>(bp + 0x174, 0xF0), Of<int>(bp + 0x174, 0xBC) <= 0, At(r.at), r.down, Of<float>(bp + 0x174, 0xCC), Of<float>(bp + 0x174, 0xC8),
                Of<float>(bp + 0x174, 8), At(f.at), f.down, Of<float>(bp + 0x29C, 0xCC), r.at[0], r.at[1], r.at[2], (int)g_tiles.size(), g_nDug, g_nAll);
        }
    }
}

bool RutsDeepest(float (&at)[3], float& deep) {
    deep = 0;
    for (const auto& t : g_tiles) for (int i = 0; i < kN; ++i) for (int j = 0; j < kN; ++j)
        if (-t->h[i][j] > deep) { deep = -t->h[i][j]; at[0] = (t->x * kN + i) * kCell; at[1] = t->y[i][j]; at[2] = (t->z * kN + j) * kCell; }
    return deep > 0;
}

bool RutsLaid(const unsigned char* mesh) { return !g_laid.empty() && mesh && !g_test.noLaid && RutsOn() && [&] { const auto i = g_laid.find(mesh); return i != g_laid.end() && !(i->second && TestOld(kOldRutZoom)); }(); }

// tests: a rut worn right across the n-th nearest picture that lies on the ground
bool RutsAcross(int n, float (&at)[3]) {
    CamView cv;
    if (!CameraView(cv)) return false;
    Meshes();
    std::vector<std::pair<float, const uint8_t*>> l;
    for (const auto& [m, solid] : g_laid) { const float* b = (const float*)(m + 4); l.push_back({std::hypot(b[0] - cv.pos[0], b[2] - cv.pos[2]), m}); }
    std::sort(l.begin(), l.end());
    if (n < 0 || n >= (int)l.size()) return false;
    const Mesh q{l[n].second};
    float most = 0, dx = 1, dz = 0;
    for (int i = 0, k = *(const int*)(q.m + 0xA4); i < k; ++i) {   // through the middle of its largest triangle, across that one's longest side
        const float* v[3];
        if (!Corners(q, i, v)) continue;
        const float area = std::fabs((v[1][0] - v[0][0]) * (v[2][2] - v[0][2]) - (v[1][2] - v[0][2]) * (v[2][0] - v[0][0]));
        if (area <= most) continue;
        most = area;
        float side = 0;
        for (int a = 0; a < 3; ++a) { const float *p = v[a], *r = v[(a + 1) % 3], sx = r[0] - p[0], sz = r[2] - p[2], len = std::hypot(sx, sz); if (len > side) { side = len; dx = -sz / len; dz = sx / len; } }
        for (int a = 0; a < 3; ++a) at[a] = (v[0][a] + v[1][a] + v[2][a]) / 3;
    }
    float last[3] = {}, y = at[1];
    bool have = false;
    for (int i = -40; i <= 40; ++i) {
        float p[3] = {at[0] + dx * i * 6, 0, at[2] + dz * i * 6};
        if (!GroundAt(p[0], have ? y : at[1], p[2], 60, 60, y)) { have = false; continue; }
        p[1] = y;
        if (have) Wear(last, p, 8, 8, 0);
        std::copy(p, p + 3, last); have = true;
    }
    Log("ruts test: across %08X at %.0f %.0f %.0f, along %.2f %.2f", (*(const unsigned* const*)(q.m + 0x14))[2], at[0], at[1], at[2], dx, dz);
    return true;
}

// the ground's own colour there, without light or shadow, 0..255 (dirt.cpp: the mud)
bool RutsGround(const float at[3], float (&rgb)[3]) {
    const int i = (int)std::floor(at[0] / kCell), j = (int)std::floor(at[2] / kCell), n = g_tiles.empty() ? -1 : Find(Cell(i), Cell(j), at[1], false);
    if (n < 0) return false;
    float y;
    const Tri* on = Under(*g_tiles[n], i & 31, j & 31, at[1], 30, y);
    if (!on || !on->rgb) return false;
    rgb[0] = (float)(on->rgb >> 16 & 255); rgb[1] = (float)(on->rgb >> 8 & 255); rgb[2] = (float)(on->rgb & 255);
    return true;
}

bool RutsFloor(const float at[3], float& y, float (&rgb)[3]) {
    if (!g_known || GetTickCount() - g_looked > 200) return false;   // (the level may have gone)
    const Mesh* on = GroundAt(at[0], at[1], at[2], 70, 40, y);
    if (!on || !on->rgb) return false;
    rgb[0] = (float)(on->rgb >> 16 & 255); rgb[1] = (float)(on->rgb >> 8 & 255); rgb[2] = (float)(on->rgb & 255);
    return true;
}
float RutsDepth(const float at[3]) { return g_tiles.empty() ? 0 : At(at); }

void RutsClear(const char* why) {
    if (!g_tiles.empty()) Log("ruts: %d tiles gone (%s)", (int)g_tiles.size(), why);
    LitterClear();
    g_meshes.clear();   // they may be gone
    g_laid.clear();
    g_known = false;
    if (g_tiles.empty()) return;
    g_tiles.clear();
    g_gone = 0;
    g_pos.clear();
    g_at.clear();
    g_open = false;
    for (Wheel& w : g_wheels) w.on = false;   // they come up by themselves
}

void RutsLight(IDirect3DDevice9* d, IDirect3DSurface9* pic, IDirect3DSurface9* ds, unsigned w, unsigned h, const CamView& cv, const float toSun[3], float shade) {
    if (!g_open) return;
    const Timed timed(kTLight);
    g_open = false;
    g_draw = nullptr;
    IDirect3DSurface9 *rt = nullptr, *was = nullptr;
    D3DVIEWPORT9 vp{};
    d->GetRenderTarget(0, &rt);
    d->GetDepthStencilSurface(&was);
    d->GetViewport(&vp);
    g_sb->Capture();
    d->SetTexture(0, nullptr);
    d->SetTexture(1, nullptr);
    if (SUCCEEDED(d->SetRenderTarget(0, pic)) && SUCCEEDED(d->SetDepthStencilSurface(ds))) {
        const D3DVIEWPORT9 full{0, 0, w, h, 0, 1};
        d->SetViewport(&full);
        States(d);
        Do(d, {D3DCMP_EQUAL, 0xC0, 0x81, 0x40, kSet, D3DCMP_LESSEQUAL, FALSE, -12e-5f, 0});
        // (piled up soil only from here on: earlier, the ground the game lays over the ground would be missing under it)
        Do(d, {D3DCMP_EQUAL, 0xC0, 0xC1, 0, kKeep, D3DCMP_ALWAYS, TRUE, 0, 2});
        Do(d, {D3DCMP_EQUAL, 0xC0, 0xC1, 0, kKeep, D3DCMP_LESS, TRUE, 0, 2});
        d->SetVertexShader(g_vs);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);   // the near wall's back, just behind its edge, drew a dark line along it
        Do(d, {D3DCMP_EQUAL, 0, 0x01, 0, kKeep, D3DCMP_LESSEQUAL, TRUE, -2e-5f, 2}, true, true);   // the soil piled up beside them stands above the ground and hides what is behind it
        // its colours: twice the product with the ground's own
        float sun[2][4] = {};
        for (int i = 0; i < 3; ++i) sun[0][i] = toSun[0] * cv.right[i] + toSun[1] * cv.up[i] + toSun[2] * cv.fwd[i];
        const double now = CameraGameClock();
        static double last = now - 1.0 / 60;
        const float ticks = float(std::clamp((now - last) * 60, 0.0, 6.0));
        last = now;
        g_shade += (std::max(shade, 0.35f) - g_shade) * (1 - std::pow(0.9f, ticks));
        sun[0][3] = g_shade;
        if (std::fabs(sun[0][0] - g_sun[0]) + std::fabs(sun[0][1] - g_sun[1]) + std::fabs(sun[0][2] - g_sun[2]) > 0.04f) {   // another track's sun
            std::copy(sun[0], sun[0] + 3, g_sun);
            for (const auto& t : g_tiles) t->dirty = true;
        }
        d->SetPixelShader(g_ps);
        d->SetPixelShaderConstantF(0, &sun[0][0], 2);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        Do(d, {D3DCMP_EQUAL, 0, 0x01, 0, kKeep, D3DCMP_LESSEQUAL, FALSE, -2e-5f, 2}, true);
        ProfMark(d, "ruts light");
        LitterDraw(d, cv, g_vp, sun[0], g_near, g_zoom);
    }
    g_sb->Apply();
    d->SetRenderTarget(0, rt);
    d->SetDepthStencilSurface(was);
    d->SetViewport(&vp);
    if (rt) rt->Release();
    if (was) was->Release();
}

void RutsRelease() {
    LitterRelease();
    for (Pool& p : g_pool) { ++p.epoch; p.head = 0; }
    for (IUnknown* p : {(IUnknown*)g_vb, (IUnknown*)g_vbFar, (IUnknown*)g_ib, (IUnknown*)g_decl, (IUnknown*)g_vs, (IUnknown*)g_vsZ, (IUnknown*)g_psNone, (IUnknown*)g_ps, (IUnknown*)g_sb}) if (p) p->Release();
    g_vb = g_vbFar = nullptr; g_ib = nullptr; g_decl = nullptr; g_vs = g_vsZ = nullptr; g_psNone = g_ps = nullptr; g_sb = nullptr; g_dev = nullptr;
    g_open = false;
}
