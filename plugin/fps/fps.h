#pragma once
#include <cstddef>

// Internal callbacks from the native BetterMTX limiter and settings. The native regression harness
// supplies its stand-ins here; there is no separate ASI, export lookup or load-order dependency.
struct FpsHost {
    void (__cdecl* limiter)();
    int (__cdecl* cap)();
    void (__cdecl* frame)(double milliseconds);
    int (__cdecl* fpsLimit)();
    int (__cdecl* vsync)();
    void (__cdecl* log)(const char* text);
};

inline constexpr int kFpsLimits[] = {60, 75, 90, 120, 144, 165, 240, 360, 1, 0}; // Camera menu order
inline constexpr int kFpsLimitCount = sizeof kFpsLimits / sizeof kFpsLimits[0];
inline constexpr int FpsLimitIndex(int value) {
    for (int i = 0; i < kFpsLimitCount; ++i) if (kFpsLimits[i] == value) return i;
    return 0;
}

// Call after installing BetterMTX's precise limiter, before the game starts.
void InstallFpsUnlock(const FpsHost&);
bool FpsLegacyPresent(const char* installDir);   // never activate new timing alongside the obsolete companion
unsigned FpsTickCount(); // native 60 Hz clock, including menus; subtract unsigned for wrap
// Called from the existing game's CFunction registration hook; no runtime menu injection.
void FpsMenuRegistered();
bool FpsMenuAvailable();             // the verified hooks, menu rows and standard settings commands are all present
int FpsVSyncChoice(int configuredAtStartup);                // Auto (0) when the native menu is missing or the unlock is unavailable
inline constexpr unsigned FpsPresentationInterval(int choice, unsigned automatic) {
    return choice == 1 ? 1u : choice == 2 ? 0x80000000u : automatic; // D3DPRESENT_INTERVAL_ONE / IMMEDIATE
}
