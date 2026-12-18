// Bike manufacturer -> lightbar colour.
//
// MTX.exe facts (base 0x400000):
//   Script CFunction table 0x65ADA0 ({const char* name, bool (__cdecl* fn)(CStruct* params, CScript*)}),
//   registered at script init by 0x4FE938 (push 0x65ADA0; call 0x409680). Patching entries before
//   that runs redirects every script call of that CFunction.
//   Skater module: *(*(u8**)0x6D2C28 + 0xDC)            (0x487CC0)
//     current profile index: module+0x34                 (0x50E480, used by GetCurrentSkaterProfileIndex)
//     profile by index:      *(module + 0x14 + i*4)      (0x4A0E20, used by Get/SetSkaterProfileInfo)
//     profile info CStruct:  profile + 0xE4               (SetSkaterProfileInfo appends params there)
//   CStruct::GetChecksum 0x411100 (thiscall: name, u32* out, bool required; ret 0xC), follows <...> includes.
//   Checksums are THPS crc32 of the lowercase name, no final xor ("player" = 0x67E6859A, verified).
#include "bikecolor.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "log.h"

namespace {

constexpr uint32_t kBikeManufacturer = 0x89628A7C;

struct Maker { uint32_t checksum; const char* name; unsigned rgb; };
const Maker kMakers[] = {
    {0xC625BD8B, "Honda", 0xFF0000},       // pure: any blue makes the LED look pink (E00010 did)
    {0xF21F97C8, "Yamaha", 0x0030FF},
    {0x35F33A97, "Suzuki", 0xFFC800},
    {0xC4E4051B, "Kawasaki", 0x00FF00},    // pure green (a little blue tints it cyan)
    {0x8F89E764, "KTM", 0xFF5000},
    {0x12A7D8F3, "Husqvarna", 0xC0C8FF},
    {0x3513D5C7, "Adams", 0xFFFFFFFF},
    {0xFC2C815B, "Generic", 0xFFFFFFFF},
    {0xC71FD904, "Gehenna", 0x8000FF},
    {0x3816536E, "Police", 0x0040FF},
    {0xF7AA020C, "SlipKnot", 0xFF0000},
    {0x1B5DEFB4, "Dutch", 0xFF6600},      // MTX PRO: Dutch RM500 (Dutch orange)
    {0x4593570D, "Speeder", 0x00C8FF},    // MTX PRO: BikeStarWars "Speeder" SW250
};

std::atomic<unsigned> g_color{0xFFFFFFFF};
std::atomic<const char*> g_maker{"unknown"};
uint32_t g_lastChecksum = 0;

using CFunc_t = bool(__cdecl*)(void* params, void* script);
using GetChecksum_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, uint32_t* out, int required);
const GetChecksum_t GetChecksum = (GetChecksum_t)0x411100;

// Read the current profile's bike_manufacturer. Game thread only. 0 = not available.
uint32_t ReadManufacturer() {
    uint32_t value = 0;
    __try {
        uint8_t* game = *(uint8_t**)0x6D2C28;
        if (!game) return 0;
        uint8_t* mod = *(uint8_t**)(game + 0xDC);
        if (!mod) return 0;
        int idx = *(int*)(mod + 0x34);
        if (idx < 0 || idx >= 64) return 0;
        uint8_t* profile = *(uint8_t**)(mod + 0x14 + idx * 4);
        if (!profile) return 0;
        if (!GetChecksum(profile + 0xE4, nullptr, kBikeManufacturer, &value, 0)) return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return value;
}

void Refresh() {
    uint32_t c = ReadManufacturer();
    if (!c || c == g_lastChecksum) return;
    g_lastChecksum = c;
    for (const Maker& m : kMakers) {
        if (m.checksum != c) continue;
        g_maker = m.name;
        g_color = m.rgb;
        Log("bike manufacturer: %s", m.name);
        return;
    }
    g_maker = "unknown";
    g_color = 0xFFFFFFFF;
    Log("bike manufacturer: unknown checksum %08X", c);
}

// ---- CFunction wrappers ------------------------------------------------------------------------
struct Hooked { const char* name; uintptr_t entry; uintptr_t expect; CFunc_t orig; };
Hooked g_hooks[] = {
    {"GetCurrentSkaterProfileIndex", 0x65C0D8, 0x506D20, nullptr},
    {"SetSkaterProfileInfo", 0x65CCE0, 0x5041B0, nullptr},
    {"SetSkaterProfileInfoByName", 0x65CD00, 0x503F50, nullptr},
    {"SetSkaterProfileProperty", 0x65CCF8, 0x504290, nullptr},
    {"GetMotoxRiderInfo", 0x65D458, 0x4E51D0, nullptr},
    {"SelectCurrentSkater", 0x65BD00, 0x5059A0, nullptr},
};

// Stack-transparent wrappers. The original CFunction must run at exactly the stack depth the script interpreter
// gives it: some read locals they never wrote when a script passes unexpected params (MTX PRO 1.0's
// MotoXgameflow.qb calls GetMotoxRiderInfo with player = <a name>, so its index local stays uninitialised).
// Vanilla, the leftover stack value happens to be harmless; one extra C frame from a normal wrapper changed it
// into garbage and the game crashed at 0x4A0E24. Even running our code after the call (on the game's stack)
// would change what later calls find there. So each stub only sets a flag and jumps to the original: no stack
// writes at all, the game sees exactly what it sees without the plugin. The colour is refreshed once per frame
// from the game thread (BikeColorPoll, called by the pad packet hook).
CFunc_t g_orig[6] = {};
volatile long g_dirty = 0;

#define MTXE_STUB(I)                                                                 \
    __declspec(naked) void Stub##I() {                                               \
        __asm { mov dword ptr g_dirty, 1 }                                           \
        __asm { jmp dword ptr g_orig[I * 4] }                                        \
    }
MTXE_STUB(0)
MTXE_STUB(1)
MTXE_STUB(2)
MTXE_STUB(3)
MTXE_STUB(4)
MTXE_STUB(5)
#undef MTXE_STUB

const CFunc_t kWrappers[] = {(CFunc_t)&Stub0, (CFunc_t)&Stub1, (CFunc_t)&Stub2,
                             (CFunc_t)&Stub3, (CFunc_t)&Stub4, (CFunc_t)&Stub5};
static_assert(sizeof(g_orig) / sizeof(g_orig[0]) == sizeof(g_hooks) / sizeof(g_hooks[0]));
static_assert(sizeof(kWrappers) / sizeof(kWrappers[0]) == sizeof(g_hooks) / sizeof(g_hooks[0]));

bool PatchEntry(Hooked& h, CFunc_t wrapper) {
    const char* name = *(const char**)h.entry;
    uintptr_t fn = *(uintptr_t*)(h.entry + 4);
    if (IsBadReadPtr(name, 1) || std::strcmp(name, h.name) || fn != h.expect) return false;
    h.orig = (CFunc_t)fn;
    DWORD old;
    if (!VirtualProtect((void*)(h.entry + 4), 4, PAGE_READWRITE, &old)) return false;
    *(CFunc_t*)(h.entry + 4) = wrapper;
    VirtualProtect((void*)(h.entry + 4), 4, old, &old);
    return true;
}

}  // namespace

void InstallBikeColorHook() {
    // GetChecksum entry bytes: push ebx; push esi; mov esi,[ecx]; xor bl,bl
    if (std::memcmp((void*)0x411100, "\x53\x56\x8B\x31\x32\xDB", 6)) {
        Log("bike colour: GetChecksum bytes differ, disabled");
        return;
    }
    // Registration site 0x4FE938: push 0x65ADA0
    if (std::memcmp((void*)0x4FE938, "\x68\xA0\xAD\x65\x00", 5)) {
        Log("bike colour: CFunction table registration differs, disabled");
        return;
    }
    int ok = 0;
    for (size_t i = 0; i < sizeof(g_hooks) / sizeof(g_hooks[0]); ++i) {
        g_orig[i] = (CFunc_t)g_hooks[i].expect;   // the stubs jump here; set before the table entry points at them
        if (PatchEntry(g_hooks[i], kWrappers[i])) ++ok;
        else Log("bike colour: %s entry differs, not hooked", g_hooks[i].name);
    }
    Log("bike colour hooks: %d/%d", ok, (int)(sizeof(g_hooks) / sizeof(g_hooks[0])));
}

void BikeColorPoll() {
    if (!g_dirty) return;
    g_dirty = 0;
    Refresh();
}

unsigned CurrentBikeColor() { return g_color; }
const char* CurrentBikeMaker() { return g_maker; }
