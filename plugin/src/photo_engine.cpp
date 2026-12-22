// Photo mode, game side (MTX.exe 2004 build).
//  * Time: photo mode keeps the game paused (PauseGame: pause flag [[0x6D2C44]+0x30]). Paused, every particle system
//    already stops in place and is still drawn (CParticle::process 0x57D6D8 returns on the flag; drawing 0x57FA10 has
//    no time input); objects, the rider and bike emitters stop with the objects. What still moves is texture
//    animation: it reads Tmr::GetTime (0x56BED0, ms) at 0x59C45C (keyframe base [0x7656E0]), 0x5B2754 (keyframe
//    animation) and 0x5B2852 (UV wibble / scroll: water, scrolling textures). Those three calls get a clock that
//    stands still while photo mode runs.
//  * Pause menu: the Photo Mode item leaves the menu like Help does (motox_leave_julie_vmenu destroys it, then
//    spawns mtxe_photo_mode -> MTXE_PhotoMode). Back: RunScript motox_create_pause_menu with no parameters, which
//    takes launch_previous_menu from motox_previous_menu_from_pause and focuses the remembered item.
//  * Motion blur: the game's SetScreenBlur (0..255, a trail of earlier frames over the whole picture; needs its
//    render target [0x765700]). Native setter 0x575130 (cdecl int), getter 0x575150. The pause script already set
//    it to 0 (kill_blur), so 0 is what goes back.
//  * Rider poses: the animation component's play function 0x4342A0 (thiscall: anim, network message, from, to, loop,
//    blend period, speed, flags; ret 0x20) is what the riding code and PlayAnim start animations with. Its entry is
//    hooked to remember the rider's last call, so photo mode can start the riding animation again exactly as the
//    riding code did (the channel's controllers depend on those arguments) after a pose.
#include "photo_engine.h"

#include <windows.h>

#include <cstdint>
#include <cstring>

#include "log.h"

namespace {

bool Matches(uintptr_t a, const char* b, size_t n) { return !std::memcmp((void*)a, b, n); }
void WriteCall(uintptr_t site, void* fn) {
    uint8_t b[5] = {0xE8};
    int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    DWORD old;
    VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)site, b, 5);
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
}

using GetTime_t = int(__cdecl*)();
const GetTime_t GetTime = (GetTime_t)0x56BED0;
bool g_frozen = false;
int g_frozenAt = 0;
int g_timeShift = 0;   // time spent frozen: animations go on from where they stopped, not with a jump
bool g_timeHooks = false;

int __cdecl AnimTime() {
    if (g_frozen) return g_frozenAt;
    return GetTime() - g_timeShift;
}

using RunScript_t = void(__cdecl*)(uint32_t name, void* params, void* object, int, int);
const RunScript_t RunScript = (RunScript_t)0x40FBF0;

uint32_t Crc(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)((*s >= 'A' && *s <= 'Z') ? *s + 32 : *s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c;
}

RiderPlay g_riderPlay;

// Rider object [[0x6D2C28]+0x4D8]; an animation component: type crc "animation" at +4, its object at +0xC.
void __stdcall RecordPlay(const uint8_t* comp, const uint32_t* args) {
    const uint8_t* skate = *(uint8_t**)0x6D2C28;
    const uint8_t* obj = skate ? *(uint8_t**)(skate + 0x4D8) : nullptr;
    if (!obj || *(const uint8_t**)(comp + 0xC) != obj || *(const uint32_t*)(comp + 4) != 0x72AD7B23) return;
    g_riderPlay.comp = (void*)comp;
    std::memcpy(g_riderPlay.args, args, sizeof g_riderPlay.args);
}

__declspec(naked) void PlayEntryHook() {
    __asm {
        push ecx
        lea eax, [esp + 8]   // the arguments (past the saved ecx and the return address)
        push eax
        push ecx
        call RecordPlay
        pop ecx
        sub esp, 0x544       // the instruction the jump replaced
        push 0x4342A6
        ret
    }
}

}  // namespace

bool EngineLastRiderPlay(RiderPlay& out) {
    if (!g_riderPlay.comp) return false;
    out = g_riderPlay;
    return true;
}

void EngineReplayRiderAnim(const RiderPlay& p) {
    using Play_t = void(__thiscall*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    const uint32_t* a = p.args;
    const float noBlend = 0.0f;
    uint32_t blend;
    std::memcpy(&blend, &noBlend, 4);
    ((Play_t)0x4342A0)(p.comp, a[0], 0 /* no network message */, a[2], a[3], a[4], blend, a[6], a[7]);
}

void InstallPhotoEngine() {
    if (Matches(0x4342A0, "\x81\xEC\x44\x05\x00\x00\xA1\x50\x96\x66\x00", 11)) {
        const uint8_t jmp[6] = {0xE9, 0, 0, 0, 0, 0x90};
        uint8_t b[6];
        std::memcpy(b, jmp, 6);
        const int32_t rel = (int32_t)((uintptr_t)&PlayEntryHook - (0x4342A0 + 5));
        std::memcpy(b + 1, &rel, 4);
        DWORD old;
        VirtualProtect((void*)0x4342A0, 6, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)0x4342A0, b, 6);
        VirtualProtect((void*)0x4342A0, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)0x4342A0, 6);
    } else Log("photo mode: animation code differs, no rider poses");
    // all three or none (a half-frozen water surface would look odd)
    if (Matches(0x59C45C, "\xE8\x6F\xFA\xFC\xFF", 5) && Matches(0x5B2754, "\xE8\x77\x97\xFB\xFF", 5) &&
        Matches(0x5B2852, "\xE8\x79\x96\xFB\xFF", 5)) {
        WriteCall(0x59C45C, (void*)&AnimTime);
        WriteCall(0x5B2754, (void*)&AnimTime);
        WriteCall(0x5B2852, (void*)&AnimTime);
        g_timeHooks = true;
    }
    Log("photo mode: %s", g_timeHooks ? "texture animation can be frozen" : "texture animation code differs, it keeps moving");
}

void EngineFreezeTime(bool on) {
    if (on == g_frozen) return;
    if (on) {
        g_frozenAt = GetTime() - g_timeShift;
    } else {
        g_timeShift = GetTime() - g_frozenAt;
    }
    g_frozen = on;
}

bool EngineTimeFrozen() { return g_frozen; }

void EngineRunScript(const char* name) { RunScript(Crc(name), nullptr, nullptr, 0, 0); }

void EngineReturnToPauseMenu() {
    static const uint32_t kPauseMenu = Crc("motox_create_pause_menu");
    RunScript(kPauseMenu, nullptr, nullptr, 0, 0);
}

bool EngineScreenBlur(int amount) {
    if (!*(void* volatile*)0x765700) return false;   // the game made no blur target (not supported)
    if (amount < 0) amount = 0;
    if (amount > 255) amount = 255;
    if (((int(__cdecl*)())0x575150)() != amount) ((void(__cdecl*)(int))0x575130)(amount);
    return true;
}

// Is the game paused (the pause menu's PauseGame)?
bool EngineGamePaused() {
    uint8_t* fe = *(uint8_t**)0x6D2C44;
    return fe && fe[0x30];
}
