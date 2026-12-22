// Terrain telemetry from the bike physics (static analysis of MTX.exe, see context.md "Bike physics").
//   BP = bike physics object (vtable 0x61D240), BP+0x170 = owning skater (human class vtable 0x61E720,
//   byte +0x288 != 0 = local). Wheels: rear BP+0x174, front BP+0x29C (0x128 bytes each).
//   0x4BD9C0 (thiscall, ecx = BP, plain ret) probes both wheels at the end of each physics tick; its only
//   call is at 0x4C3676 inside BP::Update 0x4C3560. We wrap that call and sample right after the probe.
#include "terrain.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "log.h"
#include "test.h"

namespace {

constexpr uintptr_t kSite = 0x4C3676, kProbe = 0x4BD9C0;
constexpr uint32_t kBikeVtbl = 0x61D240, kHumanVtbl = 0x61E720;
constexpr int kWheel[2] = {0x174, 0x29C};

using Probe_t = void(__thiscall*)(void*);
Probe_t g_probe = nullptr;

SRWLOCK g_lock = SRWLOCK_INIT;
TerrainSample g_acc;
DWORD g_lastSeen = 0;
bool g_wasTouching[2] = {true, true};
uintptr_t g_prevBike = 0;   // bike the per-tick state below belongs to
int g_prevAir = 0;          // air counter on the previous physics tick (set earlier in BP::Update, not by the probe)
std::atomic<DWORD> g_lastAir{0};   // last physics tick player 1's bike was in the air

template <class T> T At(uintptr_t base, int off) { return *(const T*)(base + off); }

// Player 1's bike only: its skater must be the one cached at [[0x6D2C28]+0x4D8] (split-screen has two local riders).
bool IsPlayerOneBike(uintptr_t bp) {
    if (At<uint32_t>(bp, 0) != kBikeVtbl) return false;
    uintptr_t sk = At<uint32_t>(bp, 0x170);
    uintptr_t mgr = *(const uint32_t*)0x6D2C28;
    uintptr_t p1 = mgr ? At<uint32_t>(mgr, 0x4D8) : 0;
    // The cache is cleared when skaters are added and refilled lazily; the game then uses this lookup (0x4359A7).
    if (!p1 && mgr) p1 = ((uintptr_t(__thiscall*)(uintptr_t))0x489410)(mgr);
    if (!sk || sk != p1 || IsBadReadPtr((void*)sk, 0x290)) return false;
    return At<uint32_t>(sk, 0) == kHumanVtbl && At<uint8_t>(sk, 0x288) != 0;
}

void __fastcall ProbeHook(void* bp, void* /*edx*/) {
    g_probe(bp);
    uintptr_t b = (uintptr_t)bp;
    if (!IsPlayerOneBike(b)) return;
    TestBikeTick(b);   // debug only ([Debug] TracePad / BetterMTX-trace.txt)

    float speed = At<float>(b, 0x598);
    int air = At<int>(b, 0xA28);
    AcquireSRWLockExclusive(&g_lock);
    // New bike (restart, bike change) or physics resumed after a pause/crash respawn: forget the old state.
    if (b != g_prevBike || GetTickCount() - g_lastSeen > 250) {
        g_prevBike = b;
        g_prevAir = air;
        g_wasTouching[0] = g_wasTouching[1] = false;   // skip this tick's suspension jump (teleport/respawn)
    }
    g_acc.valid = true;
    g_acc.speed = speed;
    g_acc.inAir = air > 0;
    if (air > 0) g_lastAir = GetTickCount();
    for (int w = 0; w < 2; ++w) {
        uintptr_t W = b + kWheel[w];
        bool hit = At<uint8_t>(W, 0x120) != 0;
        bool touching = At<int>(W, 0xBC) <= 0;
        g_acc.touching[w] = touching;
        g_acc.terrain[w] = hit ? At<uint16_t>(W, 0xF2) : -1;
        float d = std::fabs(At<float>(W, 0xD0));
        // The first contact tick jumps from "no ground" (-1 m): that's the landing, not a bump.
        if (hit && touching && g_wasTouching[w] && std::isfinite(d)) g_acc.bump[w] += std::min(d, 0.1f);
        g_wasTouching[w] = hit && touching;
        float s = std::fabs(At<float>(W, 0x08));
        if (touching && std::isfinite(s)) g_acc.slide[w] = std::max(g_acc.slide[w], s);
    }
    if (g_prevAir > 0 && air <= 0) {
        float impact = std::fabs(At<float>(b, 0xAF8));
        if (std::isfinite(impact)) g_acc.landing = std::max(g_acc.landing, impact);
    }
    g_prevAir = air;
    ++g_acc.ticks;
    g_lastSeen = GetTickCount();
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace

int BikeLocalPlayer(uintptr_t bp) {
    if (IsPlayerOneBike(bp)) return 0;
    if (At<uint32_t>(bp, 0) != kBikeVtbl) return -1;
    const uintptr_t sk = At<uint32_t>(bp, 0x170);   // split-screen: the other local human rider
    if (!sk || IsBadReadPtr((void*)sk, 0x290)) return -1;
    return At<uint32_t>(sk, 0) == kHumanVtbl && At<uint8_t>(sk, 0x288) != 0 ? 1 : -1;
}

void InstallTerrainHook() {
    if (*(uint8_t*)kSite != 0xE8 || kSite + 5 + *(int32_t*)(kSite + 1) != kProbe) {
        Log("terrain hook: unexpected bytes, skipped");
        return;
    }
    g_probe = (Probe_t)kProbe;
    int32_t rel = (int32_t)((uintptr_t)&ProbeHook - (kSite + 5));
    DWORD old;
    VirtualProtect((void*)(kSite + 1), 4, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)(kSite + 1), &rel, 4);
    VirtualProtect((void*)(kSite + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)kSite, 5);
    Log("terrain hook installed");
}

bool TerrainHookActive() { return g_probe != nullptr; }

bool PlayerRiding() { return g_probe && GetTickCount() - g_lastSeen < 250; }
unsigned long MsSincePlayerRiding() { return g_probe && g_lastSeen ? GetTickCount() - g_lastSeen : 0xFFFFFFFFu; }

unsigned long MsSinceAirborne() {
    DWORD t = g_lastAir;
    return t ? GetTickCount() - t : 0xFFFFFFFFu;
}

TerrainSample TakeTerrainSample() {
    AcquireSRWLockExclusive(&g_lock);
    TerrainSample s = g_acc;
    if (GetTickCount() - g_lastSeen > 250) s.valid = false;   // paused, menus, loading
    for (int w = 0; w < 2; ++w) { g_acc.bump[w] = 0; g_acc.slide[w] = 0; }
    g_acc.landing = 0;
    g_acc.ticks = 0;
    ReleaseSRWLockExclusive(&g_lock);
    return s;
}

float TerrainRoughness(int t) {
    switch (t) {
        case 1: case 16: case 19: case 37: return 0.10f;   // smooth concrete, asphalt, sidewalk, wet concrete
        case 25: return 0.05f;                             // ice
        case 3: case 29: return 0.15f;                     // smooth metal, fibreglass
        case 2: case 14: case 15: return 0.35f;            // rough concrete, brick, tile
        case 26: return 0.30f;                             // snow
        case 22: return 0.40f;                             // dirt
        case 20: case 21: return 0.45f;                    // grass
        case 8: case 9: case 10: case 11: return 0.50f;    // wood
        case 27: return 0.35f;                             // sand (soft)
        case 18: return 0.70f;                             // gravel
        case 17: return 0.80f;                             // rock
        case 5: case 48: return 0.85f;                     // corrugated metal, tin roof
        case -1: return 0.0f;
        default: return 0.40f;                             // mud and everything else: like dirt
    }
}
