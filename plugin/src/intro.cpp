// Skip the startup movies ([Display] SkipIntro). Every movie goes through the script command PlayMovie (CFunction
// 0x4F1360), which calls 0x4231F0 (cdecl, the movie's name; builds "/Movies/<name>" and plays it to the end) at
// 0x4F137B. We wrap that call: while the game is still starting up, the movie isn't played and the script goes on.
// The intro in Options' movie list and the credits play as before.
#include "intro.h"

#include <windows.h>

#include <cstdint>
#include <cstring>

#include "config.h"
#include "log.h"
#include "patches.h"
#include "test.h"

namespace {

constexpr uintptr_t kSite = 0x4F137B, kPlay = 0x4231F0;
using Play_t = void(__cdecl*)(const char*);
Play_t g_play = nullptr;
DWORD g_t0 = 0;

void __cdecl PlayHook(const char* name) {
    const bool startup = !IntroStartupOver();
    const bool skip = (g_cfg.skipIntro || (g_test.on && g_test.skipIntro)) && startup;
    Log("movie: %s at %.1f s%s%s", name ? name : "?", (GetTickCount() - g_t0) / 1000.0, startup ? " (startup)" : "",
        skip ? ", skipped (SkipIntro)" : "");
    if (skip) return;
    g_play(name);
}

}  // namespace

bool IntroStartupOver() {
    static bool over = false;
    if (!over && GameInFrontEnd()) over = true;
    return over;
}

void InstallIntroHook() {
    g_t0 = GetTickCount();
    if (*(uint8_t*)kSite != 0xE8 || kSite + 5 + *(int32_t*)(kSite + 1) != kPlay) {
        Log("intro hook: unexpected bytes, skipped");
        return;
    }
    g_play = (Play_t)kPlay;
    const int32_t rel = (int32_t)((uintptr_t)&PlayHook - (kSite + 5));
    DWORD old;
    VirtualProtect((void*)(kSite + 1), 4, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)(kSite + 1), &rel, 4);
    VirtualProtect((void*)(kSite + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)kSite, 5);
    Log("intro hook installed (skip startup movies: %s)", g_cfg.skipIntro ? "on" : "off");
}
