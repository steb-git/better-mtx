// The other players' bikes in a network game: see net_riders.h.
// A rider ridden here has its bike physics object at [[rider+0x34C]+0x558], one ridden elsewhere at [[rider+0x348]+0x23C] (0x4AD8A0; byte rider+0x288 tells
// which). The race manager lists both kinds.
#include "net_riders.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <vector>
#include <cstring>

#include "camera.h"
#include "log.h"
#include "ruts.h"
#include "terrain.h"
#include "test.h"

namespace {
template <class T> T& Of(uintptr_t p, int off) { return *(T*)(p + off); }

// One bike ridden elsewhere. bike has the game's layout (0xBBC bytes; wheels at +0x174 and +0x29C), so that the ruts, the dirt and the fog read it as any
// other: filled in from where the rider goes and from the ground under both wheels, asked for with the game's own ray.
struct Known { const uint8_t* rider; DWORD seen; float pos[3], vel[3], speed, clock; bool moved; alignas(16) uint8_t bike[0xBC0]; };
Known g_known[8];
constexpr float kInch = 39.37f, kHalf = 29.5f;   // half the wheelbase

// 0x50A8C0 what to leave out, 0x50A920 from, 0x50A940 to (inches), 0x50AA90 look: as the game does for a wheel (0x4EFC60), with the player's own bike's feeler
// (it sets both ends anew for each look).
bool Ground(uint8_t* feeler, const float from[3], const float to[3]) {
    float a[4] = {from[0], from[1], from[2], 1}, b[4] = {to[0], to[1], to[2], 1};
    ((void(__thiscall*)(void*, int, int))0x50A8C0)(feeler, 0x10, 0);
    ((void(__thiscall*)(void*, float*))0x50A920)(feeler, a);
    ((void(__thiscall*)(void*, float*))0x50A940)(feeler, b);
    return ((bool(__thiscall*)(void*, int, int))0x50AA90)(feeler, 1, 0);
}

void Look(Known& k, uint8_t* feeler, const uint8_t* sent, const uint8_t* r, float dt) {
    const float *p = (const float*)(r + 0x40), *right = (const float*)(r + 0x60), *up = (const float*)(r + 0x70), *along = (const float*)(r + 0x80);
    const uintptr_t B = (uintptr_t)k.bike;
    // Where they are comes over the network. Nonsense (not a number, miles away): in the air, touching nothing, until it makes sense again.
    bool sane = true;
    for (int i = 0; i < 3; ++i) sane &= std::fabs(p[i]) < 1e6f && std::fabs(right[i]) < 10 && std::fabs(up[i]) < 10 && std::fabs(along[i]) < 10;
    if (!sane) {
        k.moved = false;
        Of<int>(B, 0xA28) = 1;
        for (int W : {0x174, 0x29C}) { Of<uint8_t>(B + W, 0x120) = 0; Of<int>(B + W, 0xBC) = 1; }
        return;
    }
    const float gone = std::hypot(std::hypot(p[0] - k.pos[0], p[2] - k.pos[2]), p[1] - k.pos[1]);
    const bool jump = !k.moved || gone > 60 + 2500 * dt;   // new, or put elsewhere
    const float ease = std::min(dt * 12, 1.0f);
    for (int i = 0; i < 3; ++i) { const float v = jump ? 0 : (p[i] - k.pos[i]) / dt; k.vel[i] = jump ? 0 : k.vel[i] + (v - k.vel[i]) * ease; k.pos[i] = p[i]; }
    k.moved = true;
    k.speed = *(const float*)(sent + 0x598);   // speed, gas and brake come over the network
    if (!(std::fabs(k.speed) < 200)) k.speed = 0;
    const float slide = (k.vel[0] * right[0] + k.vel[1] * right[1] + k.vel[2] * right[2]) / kInch;
    Of<uint32_t>(B, 0) = 0x61D240;
    Of<const uint8_t*>(B, 0x170) = r;
    Of<float>(B, 0x4C4) = dt;
    Of<float>(B, 0x598) = k.speed;
    Of<int>(B, 0xAD0) = *(const int*)(sent + 0xAD0);
    Of<int>(B, 0xAD8) = *(const int*)(sent + 0xAD8);
    int down = 0;
    for (int w = 0; w < 2; ++w) {
        const uintptr_t W = B + (w ? 0x29C : 0x174);
        const float s = w ? kHalf : -kHalf;
        float hub[3], from[3], to[3];
        for (int i = 0; i < 3; ++i) { hub[i] = p[i] + along[i] * s; from[i] = hub[i] + up[i] * 34; to[i] = hub[i] - up[i] * 40; }
        const bool hit = Ground(feeler, from, to);
        Of<uint8_t>(W, 0x120) = hit;
        const float* g = (const float*)(feeler + 0x78);
        // how far the ground is under the place where the tyre stands on a bike at rest
        const float under = hit ? (hub[0] - g[0]) * up[0] + (hub[1] - g[1]) * up[1] + (hub[2] - g[2]) * up[2] : 99.0f;
        const bool touch = hit && under < 5;
        down += touch;
        if (hit) {
            Of<uint16_t>(W, 0xF0) = *(const uint16_t*)(feeler + 0x50);
            Of<uint16_t>(W, 0xF2) = *(const uint16_t*)(feeler + 0x54);
            Of<uint32_t>(W, 0xF8) = *(const uint32_t*)(feeler + 0xA4);
            std::memcpy((void*)(W + 0x100), g, 12);
            std::memcpy((void*)(W + 0x74), feeler + 0x88, 12);
        }
        std::memcpy((void*)(W + 0x44), up, 12);
        Of<float>(W, 0xC8) = 0.21f;
        Of<float>(W, 0xCC) = touch ? 0.21f : -0.85f;
        Of<int>(W, 0xBC) = touch ? 0 : 1;
        Of<float>(W, 8) = touch ? slide : 0.0f;
    }
    int& air = Of<int>(B, 0xA28);   // as the game counts: up in the air, down on the ground
    air = down ? std::min(air, 0) - 1 : std::max(air, 0) + 1;
    float back[2];
    if (!jump) RutsBike(B, back);
}

void LogRiders() {
    static DWORD at = 0;
    if (GetTickCount() - at < 500) return;
    at = GetTickCount();
    __try {
        const uintptr_t skate = *(uintptr_t*)0x6D2C28;
        const uintptr_t rm = skate ? Of<uintptr_t>(skate, 0x4B0) : 0;
        const int n = rm ? Of<int>(rm, 0xC) : -1;
        Log("net riders: session %d, %d listed, player %08X, engines %d", (int)NetGame(), n, skate ? Of<uint32_t>(skate, 0x4D8) : 0, *(uint8_t*)0x6D3F14);
        for (int i = 0; i < n && i < 8; ++i) {
            const uintptr_t b = Of<uintptr_t>(rm, 0x2C + 4 * i);
            if (!b || IsBadReadPtr((void*)b, 0xB00)) { Log("net riders:  %d bike %08X unreadable", i, (unsigned)b); continue; }
            const uintptr_t r = Of<uintptr_t>(b, 0x170);
            if (!r || IsBadReadPtr((void*)r, 0x3D0)) { Log("net riders:  %d bike %08X vt %08X rider %08X unreadable", i, (unsigned)b, Of<uint32_t>(b, 0), (unsigned)r); continue; }
            Log("net riders:  %d bike %08X vt %08X rider %08X vt %08X local %d net %08X core %08X | rider at %.0f %.0f %.0f | bike at %.2f %.2f %.2f m, speed %.1f, air %d, gas %d", i, (unsigned)b, Of<uint32_t>(b, 0), (unsigned)r,
                Of<uint32_t>(r, 0), Of<uint8_t>(r, 0x288), Of<uint32_t>(r, 0x348), Of<uint32_t>(r, 0x34C), Of<float>(r, 0x40), Of<float>(r, 0x44), Of<float>(r, 0x48), Of<float>(b, 8), Of<float>(b, 0xC), Of<float>(b, 0x10), Of<float>(b, 0x598), Of<int>(b, 0xA28), Of<int>(b, 0xAD0));
            for (int w : {0x174, 0x29C}) {
                const uintptr_t W = b + w;
                Log("net riders:    %s: hit %d touch %d terrain %d press %.3f at %.0f %.0f %.0f normal %.2f, centre %.2f %.2f %.2f / %.2f %.2f %.2f", w == 0x174 ? "rear" : "front", Of<uint8_t>(W, 0x120), Of<int>(W, 0xBC) <= 0, Of<uint16_t>(W, 0xF2), Of<float>(W, 0xCC), Of<float>(W, 0x100), Of<float>(W, 0x104), Of<float>(W, 0x108),
                    Of<float>(W, 0x78), Of<float>(W, 0x54), Of<float>(W, 0x58), Of<float>(W, 0x5C), Of<float>(W, 0x64), Of<float>(W, 0x68), Of<float>(W, 0x6C));
            }
        }
        for (const Known& k : g_known) if (k.rider && GetTickCount() - k.seen < 250) {
            const uintptr_t B = (uintptr_t)k.bike;
            const float *a = (const float*)(k.rider + 0x80), *g = &Of<float>(B + 0x174, 0x100);
            Log("net bike: %08X at %.0f %.0f %.0f, along %.2f %.2f %.2f, moving %.0f %.0f %.0f in/s, speed %.1f, air %d, gas %d, brake %d | rear: hit %d terrain %d at %.0f %.0f %.0f, rut %.1f | front: hit %d", (unsigned)(uintptr_t)k.rider, k.pos[0], k.pos[1], k.pos[2], a[0], a[1], a[2],
                k.vel[0], k.vel[1], k.vel[2], k.speed, Of<int>(B, 0xA28), Of<int>(B, 0xAD0), Of<int>(B, 0xAD8), Of<uint8_t>(B + 0x174, 0x120), Of<uint16_t>(B + 0x174, 0xF2), g[0], g[1], g[2], RutsDepth(g), Of<uint8_t>(B + 0x29C, 0x120));
        }
        if (const uint8_t* me = PlayerRider()) { const float *a = (const float*)(me + 0x80), *p = (const float*)(me + 0x40); Log("net bike: mine %08X at %.0f %.0f %.0f, along %.2f %.2f %.2f, rut %.1f", (unsigned)(uintptr_t)me, p[0], p[1], p[2], a[0], a[1], a[2], RutsDepth(p)); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("net riders: unreadable"); }
}
}  // namespace

bool NetGame() {
    void* net = *(void**)0x6D2BF8;
    return net && ((bool(__fastcall*)(void*))0x4681E0)(net);
}

bool NetMenuOpen() {
    void* reg = *(void**)0x66F688;   // the screen elements by their ids (as mouse.cpp)
    return NetGame() && reg && ((void*(__fastcall*)(void*, void*, uint32_t))0x4209C0)(reg, nullptr, 0x65FDCC0C /* julie_vmenu_anchor */);
}

unsigned char* NetBikeOf(const void* rider) {
    for (Known& k : g_known) if (rider && k.rider == rider && GetTickCount() - k.seen < 250) return k.bike;
    return nullptr;
}

// Test option follow: somebody to ride with (user 2026-12-29: "is it possible for you to hop on and do a test play?"). Only the virtual pad is moved.
static void Follow() {
    static DWORD slowSince = 0, backUntil = 0, told = 0;
    static float backWay = 1;
    const DWORD t = GetTickCount();
    g_test.holdRt = g_test.holdLt = g_test.holdLx = 0;
    ListedBike o[8];
    const int n = NetGame() ? CameraOtherRiders(o, 8) : 0;
    const uint8_t *me = PlayerRider(), *part = me ? *(uint8_t* const*)(me + 0x34C) : nullptr, *mine = part ? *(uint8_t* const*)(part + 0x558) : nullptr;
    if (!n || !mine || *(const uint32_t*)mine != 0x61D240) { slowSince = t; return; }
    const float *p = (const float*)(me + 0x40), *right = (const float*)(me + 0x60), *along = (const float*)(me + 0x80);
    const float speed = *(const float*)(mine + 0x598);
    const uint8_t* to = nullptr;
    float away = 1e9f;
    for (int i = 0; i < n; ++i) {
        const float* q = (const float*)(o[i].rider + 0x40);
        const float d = std::hypot(q[0] - p[0], q[2] - p[2]);
        if (!o[i].rider[0x288] && d < away) { away = d; to = o[i].rider; }
    }
    if (!to) { slowSince = t; return; }
    const float *q = (const float*)(to + 0x40), *theirs = (const float*)(to + 0x60);
    const uint8_t* sent = nullptr;
    for (int i = 0; i < n; ++i) if (o[i].rider == to) sent = o[i].bike;
    const float their = sent ? std::fabs(*(const float*)(sent + 0x598)) : 0;
    float aim[2];
    if (their < 3 && away < 900) {   // they stand: a wide ring round them
        const float a = std::atan2(p[2] - q[2], p[0] - q[0]) + 0.7f;
        aim[0] = q[0] + std::cos(a) * 480; aim[1] = q[2] + std::sin(a) * 480;
    } else { aim[0] = q[0] + theirs[0] * 110; aim[1] = q[2] + theirs[2] * 110; }   // beside them, not into them
    const float dx = aim[0] - p[0], dz = aim[1] - p[2];
    const float turn = -std::atan2(dx * right[0] + dz * right[2], dx * along[0] + dz * along[2]);   // (that row points to the left)
    float want = away > 2500 ? 24.0f : their < 3 ? 8.0f : std::max(their + (away - 350) / 150, 6.0f);
    if (std::fabs(turn) > 0.6f) want = std::min(want, 7.0f);
    if (std::fabs(speed) > 1.2f) slowSince = t;
    if (t - slowSince > 3500) { backUntil = t + 1800; backWay = turn > 0 ? -1.0f : 1.0f; slowSince = backUntil; }
    if ((int)(backUntil - t) > 0) { g_test.holdLt = 1; g_test.holdLx = backWay; }   // against something: back out of it
    else {
        g_test.holdLx = std::clamp(turn * 1.6f, -1.0f, 1.0f);
        g_test.holdRt = speed < want ? std::clamp((want - speed) / 5 + 0.35f, 0.0f, 1.0f) : 0.0f;
        g_test.holdLt = speed > want + 4 ? 0.6f : 0.0f;
    }
    if (t - told > 2000) { told = t; Log("follow: %.0f in away, turn %.2f, speed %.1f of %.1f, theirs %.1f, stick %.2f, gas %.2f, brake %.2f", away, turn, speed, want, their, g_test.holdLx, g_test.holdRt, g_test.holdLt); }
}

static void Tick() {
    static LARGE_INTEGER f = {}, was = {};
    LARGE_INTEGER now;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&now);
    const float dt = (float)((double)(now.QuadPart - was.QuadPart) / f.QuadPart);
    if (dt <= 0.001f) return;   // keep the elapsed time for the next rider sample
    was = now;
    if (NetGame()) {
        ListedBike o[8];
        const int n = CameraOtherRiders(o, 8);
        uint8_t *me = PlayerRider(), *part = me ? *(uint8_t**)(me + 0x34C) : nullptr, *mine = part ? *(uint8_t**)(part + 0x558) : nullptr;
        uint8_t* feeler = mine && *(uint32_t*)mine == 0x61D240 ? *(uint8_t**)(mine + 0xB90) : nullptr;
        for (int i = 0; i < n && feeler; ++i) {
            if (o[i].rider[0x288]) continue;   // ridden here
            Known* k = nullptr;
            const DWORD t = GetTickCount();
            for (Known& q : g_known) if (q.rider == o[i].rider) k = &q;
            if (!k) for (Known& q : g_known) if (!q.rider || t - q.seen > 2000) { k = &q; break; }
            if (!k) break;
            if (k->rider != o[i].rider || t - k->seen > 500) { std::memset(k, 0, sizeof *k); k->rider = o[i].rider; }
            k->seen = t;
            // its own clock (60 a second) stands still at 0, and by that its engine sound tells how long the gas has been on: only a loop or two were heard
            k->clock += std::min(dt, 0.1f) * 60;
            Of<uint32_t>((uintptr_t)o[i].bike, 0x4D0) = 60 + (uint32_t)k->clock;
            Look(*k, feeler, o[i].bike, o[i].rider, std::min(dt, 0.1f));
        }
    }
}

// Test options race + follow: along the very line another rider took, in their ruts and at their pace.
static void FollowTrail() {
    struct P { float x, z, speed; };
    static std::vector<P> trail;
    static size_t mine = 0;
    static const uint8_t* lead = nullptr;
    static DWORD told = 0, slowSince = 0;
    ListedBike o[8];
    const int n = CameraOtherRiders(o, 8);
    const DWORD t = GetTickCount();
    const uint8_t *me = PlayerRider(), *part = me ? *(uint8_t* const*)(me + 0x34C) : nullptr, *bike = part ? *(uint8_t* const*)(part + 0x558) : nullptr;
    if (!n || !bike || *(const uint32_t*)bike != 0x61D240) { trail.clear(); lead = nullptr; mine = 0; return; }
    const float *p = (const float*)(me + 0x40), *right = (const float*)(me + 0x60), *along = (const float*)(me + 0x80);
    int who = -1;
    for (int i = 0; i < n; ++i) if (o[i].rider == lead) who = i;
    if (who < 0) {   // the one who starts nearest
        float d = 1e9f;
        for (int i = 0; i < n; ++i) { const float* q = (const float*)(o[i].rider + 0x40); if (const float e = std::hypot(q[0] - p[0], q[2] - p[2]); e < d) { d = e; who = i; } }
        lead = o[who].rider; trail.clear(); mine = 0;
    }
    const float *q = (const float*)(o[who].rider + 0x40), pace = std::fabs(*(const float*)(o[who].bike + 0x598));
    if (trail.empty() || std::hypot(q[0] - trail.back().x, q[2] - trail.back().z) > 30) trail.push_back({q[0], q[2], pace});
    float best = 1e9f;
    size_t at = mine;
    for (size_t i = mine; i < trail.size() && i < mine + 60; ++i) if (const float d = std::hypot(trail[i].x - p[0], trail[i].z - p[2]); d < best) { best = d; at = i; }
    mine = at;
    const float speed = *(const float*)(bike + 0x598);
    const P& to = trail[std::min(mine + 6 + (size_t)(std::fabs(speed) * 0.45f), trail.size() - 1)];
    const float dx = to.x - p[0], dz = to.z - p[2], turn = -std::atan2(dx * right[0] + dz * right[2], dx * along[0] + dz * along[2]);
    const float want = trail.size() - mine < 12 ? pace - 1 : std::max(trail[mine].speed + 1, 6.0f);
    g_test.holdLx = trail.size() < 8 ? 0 : std::clamp(turn * 2.0f, -1.0f, 1.0f);
    g_test.holdRt = speed < want ? 1.0f : 0.0f;
    g_test.holdLt = speed > want + 3 ? 0.5f : 0.0f;
    if (speed > 1.5f || trail.size() < 20) slowSince = t;
    if (t - slowSince > 2500) { g_test.holdRt = 0; g_test.holdLt = 1; g_test.holdLx = -g_test.holdLx; if (t - slowSince > 4000) slowSince = t; }
    if (t - told > 2000) { told = t; Log("follow: point %d of %d, %.0f in beside the line, speed %.1f of %.1f", (int)mine, (int)trail.size(), best, speed, want); }
}

void NetRidersTick() {
    if (g_test.on && g_test.follow) { if (g_test.race) FollowTrail(); else Follow(); }
    if (!(g_test.on && g_test.netLog)) { Tick(); return; }
    static LARGE_INTEGER f{};
    static double sum = 0, most = 0;
    static int n = 0;
    LARGE_INTEGER a, b;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    Tick();
    QueryPerformanceCounter(&b);
    LogRiders();   // (outside the timing)
    const double ms = (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
    sum += ms; most = std::max(most, ms);
    if (NetGame() && ++n == 300) { Log("net cost: %.3f ms a frame on the average, %.3f at most", sum / n, most); n = 0; sum = most = 0; }
    else if (!NetGame()) { n = 0; sum = most = 0; }
}
