// Surface Detail (see surface.h).
//  * The game draws its world, the bikes and the riders with small ps_1_1 shaders it writes itself, one per kind of material: one to four textures
//    over each other, times the light painted into the vertices. A draw whose shader is one of those gets ours instead (PS_Surf1..4, PS_SurfR1..2
//    in photo.hlsl): the same colours, and bumps, shine and metal on them. No second draw; any other shader stays the game's.
//  * The maps come from the textures themselves (surface_maps.h), made by a thread of low priority when a texture is first drawn, so whatever a mod
//    puts there works too. Until a map is ready the draw is the game's own.
//  * The game keeps notes of what it has set: the pixel shader at 0x76585C, the textures at 0x765830. It only sets a shader again when its note
//    changes, so ours goes away again before any draw that isn't ours (SurfaceDrop).
#include "surface.h"
#include "flip.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "camera.h"
#include "config.h"
#include "lighting.h"
#include "log.h"
#include "looks.h"
#include "map_cache.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "surface_maps.h"
#include "upscale.h"
#include "test.h"
#include "shaders/photo_shaders.h"

namespace {
SRWLOCK g_changedLock = SRWLOCK_INIT;
std::vector<const void*> g_changed;
// Textures the game has just loaded (with a reference each). Their maps and sharper versions are fetched while the track loads, not when each first comes
// into view (user 2026-12-28: "New textures still take a few seconds before appearing").
std::vector<IDirect3DTexture9*> g_new;
bool g_own = false;          // our own textures being filled
DWORD g_drawThread = 0;      // the one that draws the world
DWORD g_worldAt = 0;         // when it last did
DWORD g_since = 0;           // a track's first picture, until all its textures are there
volatile bool g_hurry = false;   // a track is loading: nobody is riding
}

namespace {

// ---- maps ----------------------------------------------------------------------------------------------------------
enum class Has { Nothing, Asked, Map, None };   // None: can't be read, or leaves and people (the game's own shader is enough for them)
struct Entry { IDirect3DTexture9 *src = nullptr, *map = nullptr; Has has = Has::Nothing; float relief = 1, coat = 0, soil = 0, made = 0, damp = 0; IDirect3DTexture9* big = nullptr; int turn = 0; unsigned serial = 0; };   // relief, coat: on a bike (Bodywork)
constexpr int kSlots = 4096;   // a power of two
Entry g_maps[kSlots];
int g_used = 0;
size_t g_bytes = 0;
size_t g_bigBytes = 0;
float g_crisp = 1;       // the place's own share of the bumps (looks.h)
unsigned g_serial = 0;   // each asking its own number: another texture can get a freed one's address
struct Job { unsigned serial = 0; int levels = 1; uint64_t key = 0; BigTexture big; bool second = false; IDirect3DTexture9* src; D3DFORMAT fmt; int w, h, pitch; std::vector<uint8_t> raw; SurfaceMap map; };
int64_t Now() { LARGE_INTEGER n; QueryPerformanceCounter(&n); return n.QuadPart; }
double MsSince(int64_t t) { static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f); return (Now() - t) * 1000.0 / f.QuadPart; }
std::vector<Job*> g_todo, g_todo2, g_done;   // under g_lock
SRWLOCK g_lock = SRWLOCK_INIT;
HANDLE g_wake = nullptr;
double g_askMs = 0;                 // spent on reading textures this frame

unsigned Slot(const void* p) { return ((uintptr_t)p >> 4) * 2654435761u >> 20; }
Entry* Find(const IDirect3DTexture9* t) {
    for (unsigned h = Slot(t); g_maps[h].src; h = (h + 1) % kSlots) if (g_maps[h].src == t) return &g_maps[h];
    return nullptr;
}

void SaveSheet(const Job& j, const SurfacePicture& p) {   // background test surfdump: picture, bumps lit from the side, shine (metal in blue), as a .bmp
    static int n = 0;
    CreateDirectoryA("BetterMTX-test-photos", nullptr);
    char name[260];
    const SurfaceStats& s = j.map.stats;
    sprintf_s(name, "BetterMTX-test-photos\\tex%03d_%p_%s_sat%02d_lum%02d_sig%02d_noi%02d_str%02d_hol%02d_pri%02d_grn%02d.bmp", n++, j.src, s.metal > 0 ? "METAL" : "other", (int)(s.sat * 99), (int)(s.lum * 99),
              (int)(std::min(s.sigma * 4, 1.0f) * 99), (int)(std::min(s.noise, 1.0f) * 99), (int)(s.stripes * 99), (int)(s.holes * 99), (int)(s.print * 99), (int)(s.green * 99));
    const int W = j.map.w, H = j.map.h, k = std::max(W / p.w, 1);
    std::vector<uint32_t> px((size_t)W * 3 * H);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        const uint32_t m = j.map.levels[0][(size_t)y * W + x], b = m & 255;
        const float sx = ((int)((m >> 16) & 255) - 128) / 64.0f, sy = ((int)((m >> 8) & 255) - 128) / 64.0f, l = std::clamp((0.75f - sx * 0.6f - sy * 0.6f) / std::sqrt(1 + sx * sx + sy * sy), 0.0f, 1.0f);
        const uint32_t g = (uint32_t)(l * 255), q = b >= 128 ? (b - 128) * 2 : b * 2;
        uint32_t* r = &px[(size_t)(H - 1 - y) * W * 3];
        const uint32_t c = p.px[(size_t)std::min(y / k, p.h - 1) * p.w + std::min(x / k, p.w - 1)];
        r[x] = (c >> 24) < 96 ? 0xFF00FF : c;
        r[W + x] = g << 16 | g << 8 | g;
        r[W * 2 + x] = b >= 128 ? q : q << 16 | q << 8;
    }
    BITMAPFILEHEADER fh{0x4D42, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + px.size() * 4), 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)};
    BITMAPINFOHEADER ih{sizeof ih, W * 3, H, 1, 32, BI_RGB};
    if (FILE* f = nullptr; !fopen_s(&f, name, "wb") && f) { fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f); fwrite(px.data(), 4, px.size(), f); fclose(f); }
}

// a texture's bytes to a picture
void Decode(const Job& job, SurfacePicture& p) {
    const Job* j = &job;
    p.w = j->w; p.h = j->h;
    p.px.resize((size_t)p.w * p.h);
    if (j->fmt == D3DFMT_DXT1 || j->fmt == D3DFMT_DXT3 || j->fmt == D3DFMT_DXT5)
        surface_detail::DecodeDxt(j->raw.data(), j->pitch, j->fmt == D3DFMT_DXT1 ? 1 : j->fmt == D3DFMT_DXT3 ? 3 : 5, p);
    else for (int y = 0; y < p.h; ++y) for (int x = 0; x < p.w; ++x) {
        const uint8_t* r = j->raw.data() + (size_t)y * j->pitch;
        uint32_t c = 0;
        if (j->fmt == D3DFMT_A8R8G8B8 || j->fmt == D3DFMT_X8R8G8B8) { std::memcpy(&c, r + x * 4, 4); if (j->fmt == D3DFMT_X8R8G8B8) c |= 0xFF000000u; }
        else {
            uint16_t v;
            std::memcpy(&v, r + x * 2, 2);
            auto e = [](int a, int most) { return (uint32_t)(a * 255 / most); };
            if (j->fmt == D3DFMT_R5G6B5) c = 0xFF000000u | e(v >> 11, 31) << 16 | e((v >> 5) & 63, 63) << 8 | e(v & 31, 31);
            else if (j->fmt == D3DFMT_A4R4G4B4) c = e(v >> 12, 15) << 24 | e((v >> 8) & 15, 15) << 16 | e((v >> 4) & 15, 15) << 8 | e(v & 15, 15);
            else c = (j->fmt == D3DFMT_X1R5G5B5 || (v & 0x8000) ? 0xFF000000u : 0u) | e((v >> 10) & 31, 31) << 16 | e((v >> 5) & 31, 31) << 8 | e(v & 31, 31);
        }
        p.px[(size_t)y * p.w + x] = c;
    }
}
void Handover(Job* j) {
    AcquireSRWLockExclusive(&g_lock);
    g_done.push_back(j);
    ReleaseSRWLockExclusive(&g_lock);
}
void Second(Job* j) {   // the map is there: now the picture itself (its bytes go along)
    if (!j->levels || std::max(j->w, j->h) > 256 || (g_test.on && g_test.noBig)) return;
    Job* k = new Job;
    k->serial = j->serial; k->levels = j->levels; k->key = j->key; k->second = true; k->src = j->src; k->fmt = j->fmt; k->w = j->w; k->h = j->h; k->pitch = j->pitch;
    k->raw = std::move(j->raw);
    k->map.stats = j->map.stats;
    AcquireSRWLockExclusive(&g_lock);
    g_todo2.push_back(k);
    ReleaseSRWLockExclusive(&g_lock);
}
bool g_busy = false;   // under g_lock: the thread has one in its hands
DWORD WINAPI Worker(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    bool hurry = false;
    for (;;) {
        if (hurry != g_hurry) { hurry = g_hurry; SetThreadPriority(GetCurrentThread(), hurry ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL); }
        Job* j = nullptr;
        AcquireSRWLockExclusive(&g_lock);
        if (!g_todo.empty()) { j = g_todo.front(); g_todo.erase(g_todo.begin()); }
        else if (!g_todo2.empty()) { j = g_todo2.back(); g_todo2.pop_back(); }   // the maps first: they are quick; then the place one is at, not the menu before it
        g_busy = j != nullptr;
        ReleaseSRWLockExclusive(&g_lock);
        if (!j) { WaitForSingleObject(g_wake, INFINITE); continue; }
        if (j->second) {
            if (!BigCacheGet(j->key, j->big)) {
                SurfacePicture p;
                Decode(*j, p);
                j->big = upscale::Make(p, j->levels, j->map.stats.made);
                BigCachePut(j->key, j->big);
            }
            j->raw = {};
            AcquireSRWLockExclusive(&g_lock);
            g_done.push_back(j);
            ReleaseSRWLockExclusive(&g_lock);
            continue;
        }
        // on the disk from an earlier time? (the background test's pictures of them need the texture as well)
        const uint64_t key = j->key = MapCacheKey(j->raw.data(), j->raw.size(), j->w, j->h, j->fmt);
        const bool dump = g_test.on && g_test.surfDump;
        if (!dump && MapCacheGet(key, j->map)) { Second(j); Handover(j); continue; }
        SurfacePicture p;
        Decode(*j, p);
        j->map = surface_detail::Build(p);
        MapCachePut(key, j->map);
        if (dump && !j->map.levels.empty()) SaveSheet(*j, p);
        Second(j);
        Handover(j);
    }
}

// a texture seen for the first time (or written to since): its picture to the thread
void Ask(IDirect3DTexture9* t, Entry* old = nullptr) {
    if (g_used > kSlots / 2 && !old) return;
    unsigned h = Slot(t);
    if (old) { h = (unsigned)(old - g_maps); old->has = Has::None; }
    else {
        while (g_maps[h].src) h = (h + 1) % kSlots;
        t->AddRef();   // the address stays this texture's until we let it go
        g_maps[h] = {t, nullptr, Has::None};
        ++g_used;
    }
    D3DSURFACE_DESC d{};
    UINT level = 0;
    const UINT levels = t->GetLevelCount();
    if (FAILED(t->GetLevelDesc(0, &d)) || (d.Pool != D3DPOOL_MANAGED && !(FlipOn() && d.Pool == D3DPOOL_DEFAULT && !(d.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))))) return;
    while (std::max(d.Width, d.Height) > 256 && level + 1 < levels && SUCCEEDED(t->GetLevelDesc(level + 1, &d))) ++level;
    const bool dxt = d.Format == D3DFMT_DXT1 || d.Format == D3DFMT_DXT3 || d.Format == D3DFMT_DXT5;
    const bool wide = d.Format == D3DFMT_A8R8G8B8 || d.Format == D3DFMT_X8R8G8B8;
    if (!dxt && !wide && d.Format != D3DFMT_R5G6B5 && d.Format != D3DFMT_A4R4G4B4 && d.Format != D3DFMT_A1R5G5B5 && d.Format != D3DFMT_X1R5G5B5) return;
    if (d.Width < 8 || d.Height < 8 || std::max(d.Width, d.Height) > 1024) return;
    D3DLOCKED_RECT r{};
    if (FAILED(t->LockRect(level, &r, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK))) return;
    const size_t rows = dxt ? (d.Height + 3) / 4 : d.Height, row = dxt ? (d.Width + 3) / 4 * (d.Format == D3DFMT_DXT1 ? 8 : 16) : d.Width * (wide ? 4 : 2);
    Job* j = new Job;
    j->src = t; j->fmt = d.Format; j->w = (int)d.Width; j->h = (int)d.Height; j->pitch = (int)row; j->raw.resize(rows * row);
    j->serial = g_maps[h].serial = ++g_serial; j->levels = level ? 0 : (int)levels;   // (0: already large)
    for (size_t y = 0; y < rows; ++y) std::memcpy(&j->raw[y * row], (const uint8_t*)r.pBits + y * r.Pitch, row);
    t->UnlockRect(level);
    g_maps[h].has = Has::Asked;
    if (!g_wake) {
        g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        if (HANDLE th = CreateThread(nullptr, 0, &Worker, nullptr, 0, nullptr)) CloseHandle(th);
    }
    AcquireSRWLockExclusive(&g_lock);
    g_todo.push_back(j);
    ReleaseSRWLockExclusive(&g_lock);
    SetEvent(g_wake);
}

}  // namespace
bool SurfaceRead(IDirect3DTexture9* t, int most, SurfacePicture& p) {
    D3DSURFACE_DESC d{};
    UINT level = 0;
    if (!t || FAILED(t->GetLevelDesc(0, &d)) || (d.Pool != D3DPOOL_MANAGED && !(FlipOn() && d.Pool == D3DPOOL_DEFAULT && !(d.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))))) return false;
    const UINT levels = t->GetLevelCount();
    while ((int)std::max(d.Width, d.Height) > most && level + 1 < levels && SUCCEEDED(t->GetLevelDesc(level + 1, &d))) ++level;
    const bool dxt = d.Format == D3DFMT_DXT1 || d.Format == D3DFMT_DXT3 || d.Format == D3DFMT_DXT5, wide = d.Format == D3DFMT_A8R8G8B8 || d.Format == D3DFMT_X8R8G8B8;
    if ((!dxt && !wide && d.Format != D3DFMT_R5G6B5 && d.Format != D3DFMT_A4R4G4B4 && d.Format != D3DFMT_A1R5G5B5 && d.Format != D3DFMT_X1R5G5B5) || std::max(d.Width, d.Height) > 1024) return false;
    D3DLOCKED_RECT r{};
    if (FAILED(t->LockRect(level, &r, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK))) return false;
    const size_t rows = dxt ? (d.Height + 3) / 4 : d.Height, row = dxt ? (d.Width + 3) / 4 * (d.Format == D3DFMT_DXT1 ? 8 : 16) : d.Width * (wide ? 4 : 2);
    Job j;
    j.src = t; j.fmt = d.Format; j.w = (int)d.Width; j.h = (int)d.Height; j.pitch = (int)row; j.raw.resize(rows * row);
    for (size_t y = 0; y < rows; ++y) std::memcpy(&j.raw[y * row], (const uint8_t*)r.pBits + y * r.Pitch, row);
    t->UnlockRect(level);
    Decode(j, p);
    return true;
}
namespace {
IDirect3DTexture9 *g_clods = nullptr;   // a dug up track
IDirect3DTexture9 *g_flat = nullptr, *g_grain = nullptr;   // a map with nothing in it, for one texture of several that has none; the fine grain
IDirect3DTexture9* MapOf(IDirect3DTexture9* t, bool several, bool& never) {
    if (!t) return nullptr;
    if (Entry* e = Find(t); e && e->has != Has::Nothing) { never = e->has == Has::None; return e->map ? e->map : never && several ? g_flat : nullptr; }
    if (g_askMs < 1.2 && t->GetType() == D3DRTYPE_TEXTURE) { const int64_t at = Now(); Ask(t, Find(t)); g_askMs += MsSince(at); }
    return nullptr;
}

struct Own { bool was = g_own; Own() { g_own = true; } ~Own() { g_own = was; } };
bool Extras(IDirect3DDevice9* d) {
    if (g_flat && g_grain && g_clods) return true;
    const Own own;
    D3DLOCKED_RECT r{};
    if (!g_flat) {
        if (FAILED(d->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_flat, nullptr)) || FAILED(g_flat->LockRect(0, &r, nullptr, 0))) return false;
        *(uint32_t*)r.pBits = 0x80808010;
        g_flat->UnlockRect(0);
    }
    constexpr int n = 256;
    for (IDirect3DTexture9** t : {&g_grain, &g_clods}) {
    if (*t) continue;
    if (FAILED(d->CreateTexture(n, n, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, t, nullptr))) return false;
    std::vector<uint32_t> px = t == &g_clods ? surface_detail::Clods(n) : surface_detail::Grain(n);
    int w = n;
    for (UINT l = 0; l < (*t)->GetLevelCount(); ++l) {
        if (FAILED((*t)->LockRect(l, &r, nullptr, 0))) return false;
        for (int y = 0; y < w; ++y) std::memcpy((uint8_t*)r.pBits + y * r.Pitch, &px[(size_t)y * w], (size_t)w * 4);
        (*t)->UnlockRect(l);
        if (w == 1) break;
        const int W = w / 2;
        std::vector<uint32_t> q((size_t)W * W);
        for (int y = 0; y < W; ++y) for (int x = 0; x < W; ++x) for (int s = 0; s < 32; s += 8) {
            uint32_t c = 2;
            for (int k = 0; k < 4; ++k) c += (px[(size_t)(y * 2 + k / 2) * w + x * 2 + k % 2] >> s) & 255;
            q[(size_t)y * W + x] |= (c / 4) << s;
        }
        px.swap(q);
        w = W;
    }
    }
    return true;
}

// A bike's painted panels, stickers and seat: no bumps, a clear coat instead; its engine, frame and wheels keep theirs (user 2026-12-27: "for
// the bikes, dont do very heavy normals, just do metallic and roughness mapping that is noticeable. Except for ... the wheels/engine").
void Bodywork(const SurfaceStats& s, Entry& e) {
    using surface_detail::Step;
    const float print = Step(0.35f, 0.7f, s.print), colour = Step(0.19f, 0.32f, s.sat);
    e.relief = s.metal > 0 ? 0.6f : (1 - print) * (1 - colour) * Step(0.20f, 0.30f, s.noise);   // (an engine's picture is busy, a seat's or a plate's is not)
    e.coat = s.metal > 0 ? 0.0f : std::max(print, 0.55f * colour);
    e.made = s.made;
    e.damp = 1 - Step(0.28f, 0.55f, s.lum);   // pale soil is dry
    // dirt one rides on: not metal, no print, no planks or ribs, some colour (concrete and asphalt have none), grainy
    e.soil = s.metal > 0 ? 0.0f : SurfaceIsSoil(s);
}
} // namespace
float SurfaceIsSoil(const SurfaceStats& s) {
    return (1 - surface_detail::Step(0.35f, 0.65f, s.print)) * (1 - surface_detail::Step(0.45f, 0.7f, s.stripes)) * surface_detail::Step(0.09f, 0.17f, s.sat) * surface_detail::Step(0.08f, 0.2f, s.noise) * (1 - 0.5f * s.green);
}
namespace {
// a sharper texture for the card
IDirect3DTexture9* Upload(IDirect3DDevice9* d, const BigTexture& b) {
    IDirect3DTexture9 *t = nullptr, *from = nullptr;
    const D3DFORMAT f = b.alpha ? D3DFMT_DXT5 : D3DFMT_DXT1;
    const UINT n = (UINT)b.levels.size();
    const bool flip = FlipOn();   // (9Ex has no managed textures, and the stand-in would keep a second copy of each in the game's memory)
    if (FAILED(d->CreateTexture(b.w, b.h, n, 0, f, flip ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED, &t, nullptr)) || !t) return nullptr;
    if (flip && (FAILED(d->CreateTexture(b.w, b.h, n, 0, f, D3DPOOL_SYSTEMMEM, &from, nullptr)) || !from)) { t->Release(); return nullptr; }
    IDirect3DTexture9* to = flip ? from : t;
    bool ok = to->GetLevelCount() == n;
    for (UINT i = 0; i < n && ok; ++i) {
        D3DLOCKED_RECT r{};
        ok = SUCCEEDED(to->LockRect(i, &r, nullptr, 0));
        if (!ok) break;
        const size_t rows = (std::max(b.h >> i, 1) + 3) / 4, row = b.levels[i].size() / rows;
        for (size_t y = 0; y < rows; ++y) std::memcpy((uint8_t*)r.pBits + y * r.Pitch, &b.levels[i][y * row], row);
        to->UnlockRect(i);
    }
    if (flip) { ok = ok && SUCCEEDED(d->UpdateTexture(from, t)); from->Release(); }
    if (!ok) { t->Release(); return nullptr; }
    return t;
}
size_t BytesOf(IDirect3DTexture9* t) {
    D3DSURFACE_DESC s{};
    t->GetLevelDesc(0, &s);
    return (size_t)s.Width * s.Height * (s.Format == D3DFMT_DXT1 ? 2 : 4) / 3;
}
constexpr size_t kBigMost = 200u << 20;   // the game has 4 GB at most for everything
// what the thread has finished, a few a frame
void Collect(IDirect3DDevice9* d, double ms) {
    const Own own;
    const int64_t from = Now();
    for (int k = 0; k < 2 || MsSince(from) < ms; ++k) {
        Job* j = nullptr;
        AcquireSRWLockExclusive(&g_lock);
        if (!g_done.empty()) { j = g_done.back(); g_done.pop_back(); }
        ReleaseSRWLockExclusive(&g_lock);
        if (!j) return;
        Entry* e = Find(j->src);
        if (!e || e->serial != j->serial) { delete j; continue; }   // gone, or the game has written to it since
        if (j->second) {
            if (e && !e->big && !j->big.levels.empty() && g_bigBytes < kBigMost && (e->big = Upload(d, j->big)) != nullptr) g_bigBytes += BytesOf(e->big);
            delete j;
            continue;
        }
        if (e) Bodywork(j->map.stats, *e);
        if (e && !j->map.levels.empty() && !j->map.cut) {
            IDirect3DTexture9* m = nullptr;
            const UINT n = (UINT)j->map.levels.size();
            if (SUCCEEDED(d->CreateTexture(j->map.w, j->map.h, n, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m, nullptr)) && m) {
                int w = j->map.w, h = j->map.h;
                bool ok = true;
                for (UINT i = 0; i < n && ok; ++i) {
                    D3DLOCKED_RECT r{};
                    ok = SUCCEEDED(m->LockRect(i, &r, nullptr, 0));
                    if (ok) {
                        for (int y = 0; y < h; ++y) std::memcpy((uint8_t*)r.pBits + y * r.Pitch, &j->map.levels[i][(size_t)y * w], (size_t)w * 4);
                        m->UnlockRect(i);
                        g_bytes += (size_t)w * h * 4;
                    }
                    w = std::max(w / 2, 1); h = std::max(h / 2, 1);
                }
                if (ok) { e->map = m; e->has = Has::Map; } else { m->Release(); e->has = Has::None; }
            }
        } else if (e) e->has = Has::None;
        delete j;
    }
}

IDirect3DBaseTexture9 *g_bigBound[4] = {}, *g_bigSrc[4] = {};   // a sharper texture the card has now, and the one the game believes it has
// textures only we still hold (another level's) go, with their maps
void Sweep() {
    static bool again = false;
    static DWORD at = 0;
    const DWORD now = GetTickCount();
    if (now - at < 2000) return;
    at = now;
    bool any = false;
    std::vector<Entry> keep;
    keep.reserve(g_used);
    size_t bytes = 0, bigBytes = 0;
    int maps = 0, bigs = 0;
    for (Entry& e : g_maps) {
        if (!e.src) continue;
        e.src->AddRef();
        const ULONG n = e.src->Release();
        if (n == 1 && e.has != Has::Asked) {
            if (e.map) e.map->Release();
            if (e.big) e.big->Release();
            for (int i = 0; i < 4; ++i) if (g_bigSrc[i] == e.src) g_bigSrc[i] = g_bigBound[i] = nullptr;
            e.src->Release(); any = true; continue;
        }
        if (e.big) { bigBytes += BytesOf(e.big); ++bigs; }
        if (e.map) { D3DSURFACE_DESC d{}; e.map->GetLevelDesc(0, &d); bytes += (size_t)d.Width * d.Height * 16 / 3; ++maps; }
        keep.push_back(e);
    }
    g_bytes = bytes;
    g_bigBytes = bigBytes;
    if (any) {
        for (Entry& e : g_maps) e = {};
        for (const Entry& e : keep) { unsigned h = Slot(e.src); while (g_maps[h].src) h = (h + 1) % kSlots; g_maps[h] = e; }
        g_used = (int)keep.size();
    }
    static int told = -1;
    if (maps > 20 && maps != told && !again) { told = maps; int found, made; double mb; MapCacheCounts(found, made, mb); Log("surface detail: %d textures with maps, %.0f MB (since the start %d from the disk, %d made; %.0f MB there)", maps, bytes / 1048576.0, found, made, mb); }
    static int toldBig = 0;
    static DWORD bigAt = 0;
    if (std::abs(bigs - toldBig) >= 20 && now - bigAt > 10000) {
        toldBig = bigs; bigAt = now;
        int found, made; double mb;
        BigCacheCounts(found, made, mb);
        Log("surface detail: %d sharper textures, %.0f MB (since the start %d from the disk, %d made; %.0f MB there)", bigs, bigBytes / 1048576.0, found, made, mb);
    }
}

// ---- the game's shaders ----------------------------------------------------------------------------------------------
struct Kind { int layers = 0; float mix[2][4] = {}; };   // 0: not one of the known ones, the draw stays the game's
std::map<const void*, Kind> g_kinds;
struct Tokens {
    const uint32_t* p; const uint32_t* end;
    bool Take(std::initializer_list<uint32_t> t) {
        if ((size_t)(end - p) < t.size() || !std::equal(t.begin(), t.end(), p)) return false;
        p += t.size();
        return true;
    }
};
Kind Read(IDirect3DPixelShader9* ps) {
    Kind k;
    UINT size = 0;
    if (FAILED(ps->GetFunction(nullptr, &size)) || size < 16 || size > 4096) return k;
    std::vector<uint32_t> code(size / 4);
    ps->GetFunction(code.data(), &size);
    Tokens t{code.data(), code.data() + code.size()};
    if (!t.Take({0xFFFF0101})) return k;
    uint32_t n = 0;
    while (n < 4 && t.Take({0x42, 0xB00F0000 + n})) ++n;
    if (n == 1) {   // tex * colour, times 4 the light; twice the alpha of the vertices (or the mesh) times the texture's
        const bool own = t.Take({5, 0xB0070000, 0xB0E40000, 0xA0E40000, 5, 0x82070000, 0x90E40000, 0xB0E40000, 0x40000005, 0x81080000, 0x90FF0000, 0xB0FF0000, 0xFFFF});
        if (!own && !t.Take({5, 0x80070000, 0xB0E40000, 0xA0E40000, 5, 0x82070000, 0x90E40000, 0x80E40000, 0x40000005, 0x81080000, 0xA0FF0004, 0xB0FF0000, 0xFFFF})) return k;
        k.layers = 1;
        (own ? k.mix[0][3] : k.mix[1][2]) = 2;
        return k;
    }
    if (n < 2 || !t.Take({1, 0x80080000, 0xB0FF0000, 0x40000005, 0x81070000, 0xA0E40000, 0xB0E40000})) return k;
    k.mix[1][3] = 1;
    for (uint32_t i = 1; i < n; ++i) {
        if (!t.Take({5, 0x81070001, 0xA0E40000 + i, 0xB0E40000 + i})) return k;
        if (t.Take({0x40000005, 0x81180001, 0x90FF0000, 0xB0FF0000 + i})) k.mix[0][i - 1] = 1;
        else if (!t.Take({0x40000001, 0x80080001, 0xB0E40000 + i})) { if (i < 2) return k; k.mix[1][i - 2] = 1; }   // (the one before's still in the register)
        if (!t.Take({0x12, 0x80070000, 0x80FF0001, 0x80E40001, 0x80E40000})) return k;
    }
    if (t.Take({5, 0x81070000, 0x80E40000, 0x90E40000, 0xFFFF})) k.layers = (int)n;
    return k;
}

// ---- drawing ---------------------------------------------------------------------------------------------------------
IDirect3DDevice9* g_dev = nullptr;
constexpr int kShaders = 16;
IDirect3DPixelShader9* g_ps[kShaders] = {};   // 1..4 textures, 1..4 close to the camera, a rider's 1..2, a bike's 1..2, 1..4 close without the depth
bool g_failed = false, g_on = false, g_ready = false, g_held = false;
IDirect3DTexture9* g_bound[4] = {};
constexpr int kRows = 13;
float g_want[kRows][4], g_sent[kRows][4];      // c5..c17
float g_cam[3], g_place[3][4];
constexpr float kTile = 56.0f, kClods = 2.6f;   // inches: the clods' picture, and how high they are
int g_draws = 0, g_waiting = 0, g_nClose = 0;
DWORD g_stage[2][2];
D3DMATRIX g_stageM[2];

IDirect3DPixelShader9* GamePs() { return *(IDirect3DPixelShader9**)0x76585C; }
IDirect3DTexture9* GameTex(int s) { return ((IDirect3DTexture9**)0x765830)[s]; }

bool Begin(IDirect3DDevice9* d) {   // the frame's first draw of ours: the light, the coordinates and the samplers
    LevelLight l;
    D3DMATRIX v;
    if (!LightingLevel(l) || FAILED(d->GetTransform(D3DTS_VIEW, &v))) return false;
    auto turn = [&](const float w[3], float* o) {
        float s = 0;
        for (int j = 0; j < 3; ++j) { o[j] = w[0] * v.m[0][j] + w[1] * v.m[1][j] + w[2] * v.m[2][j]; s += o[j] * o[j]; }
        s = 1 / std::sqrt(std::max(s, 1e-9f));
        for (int j = 0; j < 3; ++j) o[j] *= s;
    };
    const float up[3] = {0, 1, 0};
    turn(l.toSun, g_want[0]);
    turn(up, g_want[3]);
    for (int i = 0; i < 3; ++i) { g_want[1][i] = l.sun[i]; g_want[2][i] = l.ambient[i]; }
    g_want[0][3] = 0.95f;
    g_want[1][3] = 0.75f;   // (both for the riders; the world's in SurfaceWorld)
    g_want[2][3] = 1.0f;
    g_want[3][3] = 0.012f;
    std::memset(g_sent, 0x7F, sizeof g_sent);
    static const D3DMATRIX kId = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    static const DWORD kGen[2] = {D3DTSS_TCI_CAMERASPACEPOSITION, D3DTSS_TCI_CAMERASPACENORMAL};
    for (DWORD i = 0; i < 2; ++i) {
        d->GetTextureStageState(4 + i, D3DTSS_TEXCOORDINDEX, &g_stage[i][0]);
        d->GetTextureStageState(4 + i, D3DTSS_TEXTURETRANSFORMFLAGS, &g_stage[i][1]);
        d->GetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE4 + i), &g_stageM[i]);
        d->SetTextureStageState(4 + i, D3DTSS_TEXCOORDINDEX, kGen[i] | (4 + i));
        d->SetTextureStageState(4 + i, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT3);
        d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE4 + i), &kId);
    }
    for (DWORD s = 4; s < 8; ++s) {
        static const DWORD k[][2] = {{D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP}, {D3DSAMP_MINFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MAGFILTER, D3DTEXF_LINEAR},
            {D3DSAMP_MIPFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MAXMIPLEVEL, 0}, {D3DSAMP_MIPMAPLODBIAS, 0}, {D3DSAMP_SRGBTEXTURE, FALSE}};
        for (const auto& e : k) d->SetSamplerState(s, (D3DSAMPLERSTATETYPE)e[0], e[1]);
        d->SetTexture(s, nullptr);
        g_bound[s - 4] = nullptr;
        if (s == 4) for (DWORD x : {8, 9}) for (const auto& e : k) d->SetSamplerState(x, (D3DSAMPLERSTATETYPE)e[0], e[1]);
    }
    d->SetTexture(8, g_grain);
    d->SetTexture(9, g_clods);
    // where on the ground a place in view space is, in repeats of the clods' picture, and the sun there
    for (int r = 0; r < 2; ++r) {
        const int ax = r * 2;
        const float cam = -(v._41 * v.m[ax][0] + v._42 * v.m[ax][1] + v._43 * v.m[ax][2]) / kTile;
        for (int j = 0; j < 3; ++j) g_place[r][j] = v.m[ax][j] / kTile;
        g_place[r][3] = cam - std::floor(cam);
    }
    const float len = 1 / std::sqrt(std::max(l.toSun[0] * l.toSun[0] + l.toSun[1] * l.toSun[1] + l.toSun[2] * l.toSun[2], 1e-9f)), flat = std::max(std::hypot(l.toSun[0], l.toSun[2]) * len, 0.25f);
    g_place[2][0] = l.toSun[0] * len / flat / kTile; g_place[2][1] = l.toSun[2] * len / flat / kTile;
    g_place[2][2] = std::clamp(l.toSun[1] * len / flat, 0.25f, 1.1f) / kClods;   // (a sun overhead would leave no shadows at all)
    g_place[2][3] = kTile * 255 / 32;
    CamView cv;
    if (CameraView(cv)) std::memcpy(g_cam, cv.pos, sizeof g_cam);
    return g_ready = true;
}

float g_deep = 1;       // the closest range's displacement and small shadows: with everything on only
bool Put(IDirect3DDevice9* d, bool rider, bool close, bool bike = false) {
    IDirect3DPixelShader9* game = GamePs();
    if (!game) return false;
    auto it = g_kinds.find(game);
    if (it == g_kinds.end()) {
        game->AddRef();   // the address stays this shader's
        it = g_kinds.emplace(game, Read(game)).first;
        if (g_test.on) Log("surface test: shader %p has %d textures", game, it->second.layers);
    }
    if (rider && g_test.on && g_test.surfDump) {   // which textures are the riders'
        static std::map<const void*, int> seen;
        IDirect3DTexture9* t = GameTex(0);
        D3DSURFACE_DESC sd{};
        if (t && !seen[t]++ && SUCCEEDED(t->GetLevelDesc(0, &sd))) Log("surface test: rider texture %p, %ux%u, sun %.2f bump %.2f, %d textures", t, sd.Width, sd.Height, g_want[6][0], g_want[6][3], it->second.layers);
    }
    const Kind& k = it->second;
    if (!k.layers || (rider && k.layers > 2)) return false;
    IDirect3DTexture9* m[4] = {};
    for (int i = 0; i < k.layers; ++i) {
        bool never = false;
        // (a bike's knobs, rims and spokes are cut out of their textures and have no map: a plain one, or they stay clean where the rest is muddy: a row
        // of light dots round the tyre, user's photos 2026-12-27)
        m[i] = MapOf(GameTex(i), k.layers > 1 || rider, never);
        if (!m[i]) { if (!never) ++g_waiting; return false; }
    }
    if (!g_ready) {
        if (!Begin(d)) return false;
        if (!rider) { g_want[0][3] *= g_crisp; g_want[1][3] *= g_crisp; g_want[3][3] *= g_crisp * g_deep; }   // (Begin has just put them back)
    }
    if (!rider) {
        // Gates, banners, boards: roughness from their picture, hardly any bumps (user 2026-12-27: "some textures on the starting gate on some tracks are too
        // sharp as if they were fed with DLSS5, can we tone them down and use roughness instead of normal mapping?")
        float made = 1;
        for (int i = 0; i < k.layers; ++i) if (const Entry* e = Find(GameTex(i))) made = std::min(made, e->made);
        const float keep = 1 - 0.88f * made;
        g_want[0][3] *= keep; g_want[3][3] *= keep; g_want[6][0] *= 1 - made;
    }
    if (!rider && close) {
        float soil = 0;
        for (int i = 0; i < k.layers; ++i) if (const Entry* e = Find(GameTex(i))) soil = std::max(soil, e->soil * (i ? 0.85f : 1.0f));
        g_want[7][0] = TestOff(kOffClods) ? 0.0f : soil;
        std::memcpy(g_want[10], g_place, sizeof g_place);
    }
    if (bike) if (const Entry* e = Find(GameTex(0))) {
        g_want[6][3] *= e->relief;
        g_want[7][0] = e->coat;
        g_want[7][2] = 1.0f + 0.35f * e->coat;
    }
    IDirect3DPixelShader9 *now = nullptr, *ours = g_ps[(bike ? 10 : rider ? 8 : !close ? 0 : g_deep > 0 ? 4 : 12) + k.layers - 1];
    d->GetPixelShader(&now);
    if (now) now->Release();
    if (now != ours) d->SetPixelShader(ours);
    g_held = true;
    for (int i = 0; i < k.layers; ++i) if (g_bound[i] != m[i]) { d->SetTexture(4 + i, m[i]); g_bound[i] = m[i]; }
    std::memcpy(g_want[4], k.mix, sizeof k.mix);
    for (int i = 0; i < kRows;) {   // the rows that changed
        if (!std::memcmp(g_want[i], g_sent[i], 16)) { ++i; continue; }
        int e = i + 1;
        while (e < kRows && std::memcmp(g_want[e], g_sent[e], 16)) ++e;
        d->SetPixelShaderConstantF(5 + i, g_want[i], e - i);
        std::memcpy(g_sent[i], g_want[i], (size_t)(e - i) * 16);
        i = e;
    }
    ++g_draws;
    return true;
}
float g_fine = 1;       // the closest range's grain and displacement: until the guard's third step, fading over a second
float g_reach = 1;      // how far the bumps are seen
float g_level[2][3];   // the level's own light, for the world after a rider

}  // namespace


bool SurfaceOn() { return g_on; }
bool SurfaceSoil(const IDirect3DBaseTexture9* t, float& soil, float& made, float& damp) {
    const Entry* e = Find((const IDirect3DTexture9*)t);
    if (!e || e->has != Has::Map) return false;
    soil = e->soil; made = e->made; damp = e->damp;
    return true;
}

namespace {
void DropChanged() {
    AcquireSRWLockExclusive(&g_changedLock);
    std::vector<const void*> c;
    c.swap(g_changed);
    ReleaseSRWLockExclusive(&g_changedLock);
    std::sort(c.begin(), c.end());
    c.erase(std::unique(c.begin(), c.end()), c.end());
    for (const void* p : c) if (Entry* e = Find((const IDirect3DTexture9*)p)) {
        if (e->map) e->map->Release();
        if (e->big) e->big->Release();
        for (int i = 0; i < 4; ++i) if (g_bigSrc[i] == e->src) g_bigSrc[i] = g_bigBound[i] = nullptr;
        e->map = e->big = nullptr;
        e->serial = ++g_serial;
        e->has = ++e->turn > 12 ? Has::None : Has::Nothing;   // (one that changes all the time stays the game's own)
    }
}
}  // namespace
namespace {
// the game's new textures to the thread. but: one still being filled
void AskNew(const IDirect3DTexture9* but, double ms) {
    std::vector<IDirect3DTexture9*> v;
    AcquireSRWLockExclusive(&g_changedLock);
    v.swap(g_new);
    ReleaseSRWLockExclusive(&g_changedLock);
    if (v.empty()) return;
    const int64_t from = Now();
    std::vector<IDirect3DTexture9*> later;
    for (IDirect3DTexture9* t : v) {
        if (t == but || MsSince(from) > ms) { later.push_back(t); continue; }
        if (!Find(t)) Ask(t);
        t->Release();
    }
    if (later.empty()) return;
    AcquireSRWLockExclusive(&g_changedLock);
    g_new.insert(g_new.begin(), later.begin(), later.end());
    ReleaseSRWLockExclusive(&g_changedLock);
}
}  // namespace

void SurfaceTextureChanged(const void* t);
namespace {
void HookSlot(void* obj, int slot, void* fn, void** orig) {
    void** vt = *(void***)obj;
    if (vt[slot] == fn) return;
    *orig = vt[slot];
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old);
    vt[slot] = fn;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
}
using LockTex_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
LockTex_t g_lockTex = nullptr;
HRESULT STDMETHODCALLTYPE LockTexHook(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* r, const RECT* part, DWORD flags) {
    if (!(flags & D3DLOCK_READONLY)) SurfaceTextureChanged(t);
    return g_lockTex(t, level, r, part, flags);
}
}  // namespace
namespace {
DWORD g_gap = 0;   // between the last two pictures of the world
// switched off: nobody fetches what is asked for or finished
void Drain() {
    std::vector<IDirect3DTexture9*> n;
    AcquireSRWLockExclusive(&g_changedLock);
    n.swap(g_new);
    ReleaseSRWLockExclusive(&g_changedLock);
    for (IDirect3DTexture9* t : n) t->Release();
    std::vector<Job*> all;
    AcquireSRWLockExclusive(&g_lock);
    for (std::vector<Job*>* v : {&g_todo, &g_todo2, &g_done}) { all.insert(all.end(), v->begin(), v->end()); v->clear(); }
    ReleaseSRWLockExclusive(&g_lock);
    if (all.empty()) return;
    for (Job* j : all) delete j;
    for (Entry& e : g_maps) if (e.src && e.has == Has::Asked) { e.has = Has::Nothing; e.serial = ++g_serial; }
}
}  // namespace
// Each picture of the world, whatever is switched on (camera.cpp)
void SurfaceFrame() {
    const DWORD now = GetTickCount();
    g_gap = now - g_worldAt;
    g_worldAt = now;
}
// Before each Present. No world for a while: a loading screen, there is time for everything.
void SurfaceIdle(IDirect3DDevice9* d) {
    if (!d || !g_cfg.surfaceDetail) return;
    if (!g_drawThread) g_drawThread = GetCurrentThreadId();
    if (GetCurrentThreadId() != g_drawThread) return;
    if (!FlipOn() && !g_lockTex) {   // (all textures share their functions; flip.cpp has its own hook)
        IDirect3DTexture9* t = nullptr;
        if (SUCCEEDED(d->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) && t) { HookSlot(t, 19, (void*)&LockTexHook, (void**)&g_lockTex); t->Release(); }
    }
    const bool idle = GetTickCount() - g_worldAt > 150;
    g_hurry = idle;
    AskNew(nullptr, idle ? 50.0 : 1.0);
    if (idle) { DropChanged(); Sweep(); Collect(d, 8.0); }
}

void SurfaceTextureChanged(const void* t) {   // (from any thread)
    if (!Find((const IDirect3DTexture9*)t)) {
        if (g_own || !g_drawThread || !g_cfg.surfaceDetail || GetCurrentThreadId() != g_drawThread) return;
        IDirect3DTexture9* n = (IDirect3DTexture9*)t;
        static const void* last = nullptr;
        if (t == last && !g_new.empty() && g_new.back() == n) return;   // its next size
        last = t;
        D3DSURFACE_DESC s{};
        if (n->GetLevelCount() < 2 || FAILED(n->GetLevelDesc(0, &s)) || s.Width < 8 || s.Height < 8) return;   // menus' pictures have one size
        AskNew(n, 1e9);   // those before it are complete
        n->AddRef();
        AcquireSRWLockExclusive(&g_changedLock);
        if (std::find(g_new.begin(), g_new.end(), n) == g_new.end()) g_new.push_back(n); else n->Release();
        ReleaseSRWLockExclusive(&g_changedLock);
        return;
    }
    AcquireSRWLockExclusive(&g_changedLock);
    g_changed.push_back(t);
    ReleaseSRWLockExclusive(&g_changedLock);
}

// The game reads most of its textures one to four sizes too sharp (made for 640 x 480): from afar that is grain and flicker, whatever is done to the
// picture later (user 2026-12-27: "i can still see pixellated textures that weren't properly blended from afar"). The right size now, and several
// places along the ground, so it stays sharp where it is seen flat. PS2 also clamps the bias without Smooth Edges.
namespace {
using SetSs_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
SetSs_t g_setSs = nullptr;
bool g_inWorld = false;
bool g_ps2Bias = false;
DWORD g_worldBias[4];
bool NegativeBias(DWORD v) {
    float f;
    std::memcpy(&f, &v, sizeof f);
    return f < 0;
}
HRESULT STDMETHODCALLTYPE SetSsHook(IDirect3DDevice9* d, DWORD s, D3DSAMPLERSTATETYPE t, DWORD v) {
    if (s < 4 && t == D3DSAMP_MIPMAPLODBIAS) {
        if (g_ps2Bias) g_worldBias[s] = v;
        if ((g_ps2Bias || (g_cfg.smoothEdges && g_cfg.lighting != Config::Lighting::PS2 && !(g_test.on && g_test.oldBias))) && NegativeBias(v)) v = 0;
    } else if (g_inWorld && s < 4 && t == D3DSAMP_MINFILTER && v == D3DTEXF_LINEAR) v = D3DTEXF_ANISOTROPIC;
    return g_setSs(d, s, t, v);
}
// The sharper version of a texture while the world is drawn. Whoever asks the card what it has gets the game's own: some of our code reads it.
using SetTex_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
using GetTex_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9**);
SetTex_t g_setTex = nullptr;
GetTex_t g_getTex = nullptr;
bool g_bigOn = false;
HRESULT STDMETHODCALLTYPE SetTexHook(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9* t) {
    if (s < 4) {
        g_bigBound[s] = g_bigSrc[s] = nullptr;
        if (g_bigOn && t) if (const Entry* e = Find((IDirect3DTexture9*)t); e && e->big) { g_bigBound[s] = e->big; g_bigSrc[s] = t; t = e->big; }
    }
    return g_setTex(d, s, t);
}
HRESULT STDMETHODCALLTYPE GetTexHook(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9** out) {
    const HRESULT hr = g_getTex(d, s, out);
    if (SUCCEEDED(hr) && s < 4 && out && *out && *out == g_bigBound[s]) { (*out)->Release(); *out = g_bigSrc[s]; (*out)->AddRef(); }
    return hr;
}
void Filters(IDirect3DDevice9* d, bool world) {
    HookSlot(d, 69, (void*)&SetSsHook, (void**)&g_setSs);
    if (world && (!(g_cfg.smoothEdges || g_cfg.lighting == Config::Lighting::PS2) || TestOff(kOffFilter) || (g_test.on && g_test.oldBias))) return;
    if (!world && !g_inWorld) return;
    g_inWorld = world;
    for (DWORD s = 0; s < 4; ++s) {
        g_setSs(d, s, D3DSAMP_MAXANISOTROPY, !world ? 1 : g_test.on && g_test.bigAB && (GetTickCount() / 2000) % 2 == 0 ? 4 : RideBlurGuardLite() && !PhotoActive() ? 4 : 8);
        g_setSs(d, s, D3DSAMP_MINFILTER, world ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR);
    }
}
}  // namespace

// The game caches the requested bias, not what the device received. A repeated value may never reach SetSsHook.
void SurfacePS2Bias(IDirect3DDevice9* d, bool world) {
    if (world) {
        if (g_cfg.lighting != Config::Lighting::PS2 || TestOff(kOffFilter) || (g_test.on && g_test.oldBias)) return;
        HookSlot(d, 69, (void*)&SetSsHook, (void**)&g_setSs);
    } else if (!g_ps2Bias) return;
    // The PS2 picks a texture's size by depth alone (TEX1 K, Q): on average the size a filter along the ground picks, not the blurrier one of the
    // longest side. Its K only evens out how large the textures lie, the bias the PC makes of it (K + 8) is no sharpness.
    Filters(d, world);
    g_ps2Bias = world;
    for (DWORD s = 0; s < 4; ++s) {
        if (world) d->GetSamplerState(s, D3DSAMP_MIPMAPLODBIAS, &g_worldBias[s]);
        if (NegativeBias(g_worldBias[s])) g_setSs(d, s, D3DSAMP_MIPMAPLODBIAS, world ? 0 : g_worldBias[s]);
    }
}

void SurfaceWorldBegin(IDirect3DDevice9* d) {
    if (d) Filters(d, true);
    if (d) { HookSlot(d, 64, (void*)&GetTexHook, (void**)&g_getTex); HookSlot(d, 65, (void*)&SetTexHook, (void**)&g_setTex); DropChanged(); }
    g_bigOn = d && g_cfg.surfaceDetail && (g_test.on && g_test.lighting >= 0 ? g_test.lighting > 0 : g_cfg.lighting == Config::Lighting::Better) && !(g_test.on && g_test.noBig) && (!(g_test.on && g_test.bigAB) || (GetTickCount() / 2000) % 2 != 0);
    if (!FlipOn() && g_flat) HookSlot(g_flat, 19, (void*)&LockTexHook, (void**)&g_lockTex);   // (all textures share it; flip.cpp has its own)
    g_ready = g_held = false;
    g_draws = g_waiting = g_nClose = 0;
    if (g_since) {
        AcquireSRWLockShared(&g_lock);
        const bool none = g_todo.empty() && g_todo2.empty() && g_done.empty();
        ReleaseSRWLockShared(&g_lock);
        if (none) { Log("surface detail: everything there %.1f s after the first picture", (GetTickCount() - g_since) / 1000.0); g_since = 0; }
    }
    g_askMs = 0;
    const bool want = g_test.on && g_test.surfAB && !g_test.bigAB ? (GetTickCount() / 2000) % 2 != 0 : g_test.on && g_test.surface >= 0 ? g_test.surface > 0 : g_cfg.surfaceDetail;
    g_on = d && want && !g_failed && LightingOn() && !TestOff(kOffSurface);
    if (d) Sweep();   // (also while it is off: the last track's textures must go)
    const DWORD gap = g_gap;
    if (d && !g_cfg.surfaceDetail) Drain();
    if (d && g_cfg.surfaceDetail) {   // (also under Classic: Better is then there at once)
        g_hurry = false;
        const int64_t from = Now();
        AskNew(nullptr, gap > 400 ? 60.0 : 1.0);
        if (gap > 400) {   // a track's first picture: the loading screen is still up, a moment longer until they are there (a new track's are made over the next seconds)
            g_hurry = true;
            for (bool more = true; more && MsSince(from) < 900;) {
                Collect(d, 50.0);
                AcquireSRWLockShared(&g_lock);
                more = !g_todo.empty() || !g_todo2.empty() || !g_done.empty() || g_busy;
                const bool wait = g_done.empty();
                ReleaseSRWLockShared(&g_lock);
                if (more && wait) Sleep(1);
            }
            g_hurry = false;
            g_worldAt = GetTickCount();   // (the wait itself is no loading screen: it went on and on)
        } else Collect(d, 1.5);
        if (gap > 400 && (g_since || MsSince(from) > 20)) {
            AcquireSRWLockShared(&g_lock);
            const size_t a = g_todo.size(), b = g_todo2.size(), c = g_done.size();
            ReleaseSRWLockShared(&g_lock);
            g_since = std::max(GetTickCount(), 1ul);
            Log("surface detail: a track's first picture: %d textures known, still to come %zu maps, %zu sharper, %zu to hand over (waited %.0f ms)", g_used, a, b, c, MsSince(from));
        }
    }
    if (!g_on) return;
    if (g_dev != d) {
        SurfaceRelease();
        static const DWORD* const kCode[kShaders] = {kPsSurf1, kPsSurf2, kPsSurf3, kPsSurf4, kPsSurf1C, kPsSurf2C, kPsSurf3C, kPsSurf4C, kPsSurfR1, kPsSurfR2, kPsSurfB1, kPsSurfB2, kPsSurf1L, kPsSurf2L, kPsSurf3L, kPsSurf4L};
        D3DCAPS9 c{};
        d->GetDeviceCaps(&c);
        bool ok = c.MaxSimultaneousTextures >= 8 && (c.PS20Caps.Caps & D3DPS20CAPS_GRADIENTINSTRUCTIONS);
        for (int i = 0; i < kShaders && ok; ++i) ok = SUCCEEDED(d->CreatePixelShader(kCode[i], &g_ps[i]));
        ok = ok && Extras(d);
        g_dev = d;
        if (!ok) { SurfaceRelease(); g_failed = true; g_on = false; Log("surface detail: this graphics card can't run it, off"); return; }
    }
    static DWORD at = 0;
    const DWORD now = GetTickCount();
    const float dt = std::min((now - at) / 1000.0f, 0.1f);
    at = now;
    g_fine = PhotoActive() ? 1.0f : std::clamp(g_fine + (RideBlurGuardGrainOff() ? -dt : dt), 0.0f, 1.0f);
    const PlaceLook* look = LookHere();
    g_crisp = look ? look->crisp : 1.0f;
    g_deep = PhotoActive() ? 1.0f : TestOff(kOffDeep) ? 0.0f : std::clamp(g_deep + (RideBlurGuardLite() ? -dt : dt), 0.0f, 1.0f);
    g_reach = PhotoActive() ? 1.0f : std::clamp(g_reach + (RideBlurGuardLite() ? -dt : dt), 0.0f, 1.0f);
}

int g_why[6];   // background test: what became of the world's draws (none, far, additive, ours, no shader or map)
// How far the world's bumps and shine go: less far when the card is busy, where they are hardly seen, moving there within a second
float SeenTo() { return 900 + 600 * g_reach; }
bool SurfaceWorld(IDirect3DDevice9* d, const unsigned char* mesh) {
    if (!g_on || !mesh) { ++g_why[0]; return false; }
    static int told = 0;
    if (g_test.on && told < 12 && (GetTickCount() - g_test.t0) / 1000 > 22) { const float* s = (const float*)(mesh + 4); ++told; Log("surface test: mesh %.0f %.0f %.0f r %.0f, camera %.0f %.0f %.0f, ready %d, flags %X", s[0], s[1], s[2], s[3], g_cam[0], g_cam[1], g_cam[2], g_ready, *(const unsigned*)mesh); }
    bool close = false;
    if (g_ready) {   // (the first draw of a frame goes without the distance)
        const float* s = (const float*)(mesh + 4);
        const float x = s[0] - g_cam[0], y = s[1] - g_cam[1], z = s[2] - g_cam[2], r = s[3] + SeenTo(), q = s[3] + 700, far2 = x * x + y * y + z * z;
        if (s[3] > 12000 || far2 > r * r) {
            bool never;
            ++g_why[1];
            if (!Find(GameTex(0))) MapOf(GameTex(0), false, never);   // ready by the time it is near
            return false;
        }
        close = far2 < q * q && g_fine > 0;
        g_nClose += close;
    }
    DWORD dst = 0;
    d->GetRenderState(D3DRS_DESTBLEND, &dst);
    if (dst != D3DBLEND_INVSRCALPHA && dst != D3DBLEND_ZERO) {   // glows and the like
        ++g_why[2];
        static unsigned seen = 0;
        if (g_test.on && !(seen & 1u << (dst & 31))) { seen |= 1u << (dst & 31); Log("surface test: a mesh with target blend %lu", dst); }
        return false;
    }
    if (g_ready) { std::memcpy(g_want[1], g_level[0], 12); std::memcpy(g_want[2], g_level[1], 12); }
    g_want[3][3] = 0.012f * g_crisp * g_deep;
    g_want[0][3] = 0.95f * g_crisp;
    g_want[7][3] = std::max(1.0f - g_crisp, 0.0f) * 1.3f;   // mip levels
    g_want[1][3] = 0.75f * g_crisp;
    const float part[4] = {g_fine * g_crisp, SeenTo(), kClods * g_deep, 1};
    std::memcpy(g_want[6], part, 16);
    const bool first = !g_ready;
    const bool ok = Put(d, false, close);
    ++g_why[ok ? 3 : 4];
    if (first && g_ready) { std::memcpy(g_level[0], g_want[1], 12); std::memcpy(g_level[1], g_want[2], 12); }
    return ok;
}

bool SurfaceRider(IDirect3DDevice9* d, const SurfacePart& p) {
    if (!g_on) return false;
    if (!g_ready) { if (!Begin(d)) return false; std::memcpy(g_level[0], g_want[1], 12); std::memcpy(g_level[1], g_want[2], 12); }
    std::memcpy(g_want[1], p.sunCol, 12);
    std::memcpy(g_want[2], p.sky, 12);
    const float part[4] = {p.sun, p.reflect, p.rim, p.bump};
    std::memcpy(g_want[6], part, 16);
    const float more[3][4] = {{p.coat, p.bike ? 0.0f : 1.6f, p.smooth, p.bike ? 1.0f : 0.0f}, {p.ground[0], p.ground[1], p.ground[2], p.wet}, {p.mudCol[0], p.mudCol[1], p.mudCol[2], p.mud}};
    std::memcpy(g_want[7], more, sizeof more);
    std::memcpy(g_want[10], p.space, sizeof p.space);
    g_want[3][3] = p.byTexture;
    g_want[0][3] = 0.95f;
    g_want[1][3] = 0.75f;
    return Put(d, true, false, p.bike);
}

void SurfaceDrop(IDirect3DDevice9* d) {
    if (!g_held) return;
    g_held = false;
    IDirect3DPixelShader9* now = nullptr;
    d->GetPixelShader(&now);
    if (!now) return;
    now->Release();
    for (IDirect3DPixelShader9* p : g_ps) if (now == p) { d->SetPixelShader(GamePs()); return; }   // else the game has set its own meanwhile
}

void SurfaceWorldEnd(IDirect3DDevice9* d) {
    Filters(d, false);
    g_bigOn = false;
    SurfaceDrop(d);
    if (!g_ready) return;
    g_ready = false;
    for (DWORD s = 4; s < 8; ++s) { d->SetTexture(s, nullptr); g_bound[s - 4] = nullptr; }
    d->SetTexture(8, nullptr);
    d->SetTexture(9, nullptr);
    for (DWORD i = 0; i < 2; ++i) {
        d->SetTextureStageState(4 + i, D3DTSS_TEXCOORDINDEX, g_stage[i][0]);
        d->SetTextureStageState(4 + i, D3DTSS_TEXTURETRANSFORMFLAGS, g_stage[i][1]);
        d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE4 + i), &g_stageM[i]);
    }
    static bool told = false;
    if (!told && g_draws > 20) { told = true; Log("surface detail: running (%d draws with bumps and shine, %d waiting for their maps)", g_draws, g_waiting); }
    static DWORD at = 0;
    if (g_test.on && GetTickCount() - at > 3000) { at = GetTickCount(); Log("surface test: %d draws (%d close), %d waiting, %d textures, %.0f MB", g_draws, g_nClose, g_waiting, g_used, g_bytes / 1048576.0);
        Log("surface test: the world: %d without, %d far, %d additive, %d ours, %d no map or shader", g_why[0], g_why[1], g_why[2], g_why[3], g_why[4]); }
    std::memset(g_why, 0, sizeof g_why);
}

void SurfaceRelease() {   // the maps stay: they outlive a reset, as the game's own textures do
    for (IDirect3DPixelShader9*& p : g_ps) { if (p) p->Release(); p = nullptr; }
    g_dev = nullptr;
    g_ready = g_held = false;
}
// ---- background test matprobe=N: how the game draws its world ------------------------------------------------------------
namespace {
struct Seen { int draws = 0; unsigned tris = 0; std::map<const void*, int> tex; };
struct Shader { int draws = 0; unsigned tris = 0; std::string code; float c[5][4]; int textures = 0; bool rider = false; };
std::map<const void*, Shader> g_probePs;
std::map<std::string, Seen> g_seen;
int g_state = 0;   // 0 waiting, 1 this frame, 2 done
}  // namespace

void SurfaceProbe(IDirect3DDevice9* d, const unsigned char* mesh, unsigned prims, bool world, bool rider) {
    if (!g_test.on || !g_test.matProbeAt || g_state == 2) return;
    if (!g_state) {
        if ((GetTickCount() - g_test.t0) / 1000 < (DWORD)g_test.matProbeAt) return;
        g_state = 1;
        D3DCAPS9 c{};
        d->GetDeviceCaps(&c);
        Log("matprobe: ps %lX, ps 2.x caps %lX, flow %d, temps %d, slots %d; stages %lu, textures at once %lu, vs %lX", c.PixelShaderVersion, c.PS20Caps.Caps, c.PS20Caps.DynamicFlowControlDepth,
            c.PS20Caps.NumTemps, c.PS20Caps.NumInstructionSlots, c.MaxTextureBlendStages, c.MaxSimultaneousTextures, c.VertexShaderVersion);
    }
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    DWORD fvf = 0;
    d->GetVertexShader(&vs); d->GetPixelShader(&ps); d->GetFVF(&fvf);
    char b[900];
    int n = sprintf_s(b, "%s fvf %lX%s%s", rider ? (world ? "rider mesh" : "rider other") : world ? "mesh" : "other", fvf, vs ? " VS" : "", ps ? " PS" : "");
    if (ps) {
        Shader& s = g_probePs[(const char*)ps + (rider ? 1 : 0)];
        s.rider = rider;
        ++s.draws; s.tris += prims;
        if (s.code.empty()) {
            UINT size = 0;
            ps->GetFunction(nullptr, &size);
            std::string raw(size, 0);
            ps->GetFunction(raw.data(), &size);
            for (UINT i = 0; i + 3 < size; i += 4) { char h[12]; sprintf_s(h, "%08X", *(const uint32_t*)&raw[i]); s.code += h; }
            d->GetPixelShaderConstantF(0, &s.c[0][0], 5);
            for (DWORD i = 0; i < 4; ++i) { IDirect3DBaseTexture9* t = nullptr; d->GetTexture(i, &t); if (t) { ++s.textures; t->Release(); } }
        }
    }
    if (vs) vs->Release();
    if (ps) ps->Release();
    if (world && mesh) {
        static int said = 0;
        IDirect3DBaseTexture9* own = nullptr;
        d->GetTexture(0, &own);
        if (own) own->Release();
        DWORD dst = 0;
        d->GetRenderState(D3DRS_DESTBLEND, &dst);
        const uint32_t* m = *(const uint32_t* const*)(mesh + 0x14);
        if (m && own && said < 40 && (dst != D3DBLEND_ZERO || said < 6)) {
            ++said;
            std::string l;
            for (int i = 0; i < 48; ++i) {
                char h[40]; sprintf_s(h, " %d:%X", i, m[i]); l += h;
                if (m[i] > 0x10000 && !IsBadReadPtr((const void*)(uintptr_t)m[i], 64)) for (int j = 0; j < 16; ++j) if (((const void* const*)(uintptr_t)m[i])[j] == own) { sprintf_s(h, "<-tex+%d>", j); l += h; }
                if ((const void*)(uintptr_t)m[i] == own) l += "<-is the texture>";
            }
            Log("material probe: dst %lu, mesh fvf %lX (+0x38 %X), stride %u:%s", dst, fvf, *(const uint32_t*)(mesh + 0x38), mesh[0x18], l.c_str());
        }
    }
    IDirect3DBaseTexture9* t0 = nullptr;
    for (DWORD s = 0; s < 4; ++s) {
        DWORD v[8] = {};
        static const D3DTEXTURESTAGESTATETYPE k[8] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
        for (int i = 0; i < 8; ++i) d->GetTextureStageState(s, k[i], &v[i]);
        if (v[0] == D3DTOP_DISABLE) break;
        IDirect3DBaseTexture9* t = nullptr;
        d->GetTexture(s, &t);
        n += sprintf_s(b + n, sizeof b - n, " | %lu: %s op %lu(%lu,%lu) a %lu(%lu,%lu) uv %lX tt %lX", s, t ? "tex" : "-", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
        if (t) t->Release();
        if (!s) t0 = t;
    }
    static const struct { D3DRENDERSTATETYPE s; const char* n; } r[] = {{D3DRS_ALPHABLENDENABLE, "blend"}, {D3DRS_ALPHATESTENABLE, "atest"}, {D3DRS_ZWRITEENABLE, "zw"}, {D3DRS_ZFUNC, "zf"}, {D3DRS_FOGENABLE, "fog"},
        {D3DRS_LIGHTING, "lit"}, {D3DRS_SPECULARENABLE, "spec"}, {D3DRS_CULLMODE, "cull"}, {D3DRS_STENCILENABLE, "st"}, {D3DRS_SRGBWRITEENABLE, "srgb"}};
    n += sprintf_s(b + n, sizeof b - n, " |");
    for (const auto& e : r) { DWORD v = 0; d->GetRenderState(e.s, &v); n += sprintf_s(b + n, sizeof b - n, " %s %lu", e.n, v); }
    Seen& e = g_seen[b];
    ++e.draws; e.tris += prims; ++e.tex[t0];
    static int told = 0;
    CamView cv;
    if (world && mesh && told < 60 && CameraView(cv)) {   // is it a bounding sphere at +4?
        ++told;
        const float* f = (const float*)(mesh + 4);
        D3DSURFACE_DESC sd{};
        D3DPOOL pool = D3DPOOL_DEFAULT;
        DWORD levels = 0;
        if (t0 && t0->GetType() == D3DRTYPE_TEXTURE) { ((IDirect3DTexture9*)t0)->GetLevelDesc(0, &sd); pool = sd.Pool; levels = t0->GetLevelCount(); }
        const uint32_t* mat = *(const uint32_t* const*)(mesh + 0x14);
        Log("matprobe: mesh %p material %08X flags %08X sphere %.0f %.0f %.0f r %.0f, %.0f from the camera; %u triangles; texture %ux%u format %d, %lu levels, pool %d", mesh, mat ? mat[2] : 0, *(const uint32_t*)mesh, f[0], f[1], f[2], f[3],
            std::sqrt((f[0] - cv.pos[0]) * (f[0] - cv.pos[0]) + (f[1] - cv.pos[1]) * (f[1] - cv.pos[1]) + (f[2] - cv.pos[2]) * (f[2] - cv.pos[2])), prims, sd.Width, sd.Height, sd.Format, levels, pool);
    }
}

void SurfaceProbeEnd() {
    if (g_state != 1) return;
    g_state = 2;
    for (const auto& [k, e] : g_seen) Log("matprobe: %4d draws, %6u tris, %3zu textures: %s", e.draws, e.tris, e.tex.size(), k.c_str());
    g_seen.clear();
    for (const auto& [k, e] : g_probePs) Log("matprobe: %sshader %d draws %u tris, %d textures bound, c0 %.2f %.2f %.2f %.2f c1 %.2f %.2f %.2f %.2f c4 %.2f %.2f %.2f %.2f code %s", e.rider ? "rider " : "", e.draws, e.tris, e.textures,
        e.c[0][0], e.c[0][1], e.c[0][2], e.c[0][3], e.c[1][0], e.c[1][1], e.c[1][2], e.c[1][3], e.c[4][0], e.c[4][1], e.c[4][2], e.c[4][3], e.code.c_str());
}