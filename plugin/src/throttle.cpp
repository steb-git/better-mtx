// Part throttle / part braking (see throttle.h). Bike physics (BP, vtable 0x61D240), static analysis plus a ride
// with the bike state finder (test.cpp), 2026-12-20:
//   BP::Update 0x4C3560 calls, in order: 0x4B94E0 engine (drive torque BP+0xA20 = BP+0xB08 * power BP+0x3C8 / speed,
//   then rev limiter / torque curve), 0x4B9270 brakes (front BP+0x374, rear BP+0x24C, only with the brake flag
//   BP+0xAD8), ..., 0x4B98C0 drive (rear wheel torque = BP+0xA20 - BP+0x24C, front = BP+0x374).
//   Gas flag BP+0xAD0, brake flag BP+0xAD8: every physics reader only tests them for non-zero.
// We wrap the brake call at 0x4C363E: after it, both torques for this tick are known and nothing has used them yet.
// Drive torque is power / speed, so less torque also means a lower top speed (where it meets the drag).
#include "throttle.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "config.h"
#include "log.h"
#include "terrain.h"
#include "test.h"

namespace {

constexpr uintptr_t kSite = 0x4C363E, kBrakes = 0x4B9270;
constexpr int kGasFlag = 0xAD0, kBrakeFlag = 0xAD8, kDrive = 0xA20, kBrakeFront = 0x374, kBrakeRear = 0x24C;

using Brakes_t = void(__thiscall*)(void*);
Brakes_t g_brakes = nullptr;
float g_gas[2] = {1, 1}, g_brake[2] = {1, 1};   // game thread only (pad update and physics)

void __fastcall BrakesHook(void* bp, void* /*edx*/) {
    g_brakes(bp);
    const uintptr_t b = (uintptr_t)bp;
    const int p = BikeLocalPlayer(b);
    if (p < 0) return;
    float gas = g_gas[p], brake = g_brake[p];
    if (g_test.on && g_test.gasScale > 0) gas = g_test.gasScale;   // background check on the menu demo bike
    if (gas < 1.0f && *(const int*)(b + kGasFlag)) {
        float& drive = *(float*)(b + kDrive);
        if (drive > 0) drive *= gas;   // (negative = engine braking / reverse: left alone)
    }
    if (brake < 1.0f && *(const int*)(b + kBrakeFlag)) {
        *(float*)(b + kBrakeFront) *= brake;
        *(float*)(b + kBrakeRear) *= brake;
    }
    if (g_test.on && p == 0) {   // background check: player 1 bike speed (BP+0x598) every 10 s
        static DWORD t0 = GetTickCount();
        static double sum = 0;
        static float top = 0;
        static unsigned n = 0, gasTicks = 0;
        const float v = std::fabs(*(const float*)(b + 0x598));
        sum += v; top = std::max(top, v); ++n;
        if (*(const int*)(b + kGasFlag)) ++gasTicks;
        if (GetTickCount() - t0 >= 10000) {
            Log("test throttle: factor %.2f, bike speed avg %.1f max %.1f, gas on %u of %u ticks", gas, sum / n, top, gasTicks, n);
            t0 = GetTickCount(); sum = 0; top = 0; n = gasTicks = 0;
        }
    }
}

}  // namespace

float ThrottleCurve(float pull, float pressPoint) {
    // From the press point to 90 % of the travel; the last 10 % is full. 15 % torque at the press point, then a
    // curve, so most of the travel is the gentle part.
    const float x = std::clamp((pull - pressPoint) / (0.90f - pressPoint), 0.0f, 1.0f);
    return x >= 1.0f ? 1.0f : 0.15f + 0.85f * std::pow(x, 1.5f);
}

void ThrottleSet(int player, float gas, float brake) {
    if (player < 0 || player > 1) return;
    g_gas[player] = gas;
    g_brake[player] = brake;
}

void InstallThrottleHook() {
    if (*(uint8_t*)kSite != 0xE8 || kSite + 5 + *(int32_t*)(kSite + 1) != kBrakes) {
        Log("throttle hook: unexpected bytes, skipped (gas and brake stay on/off)");
        return;
    }
    g_brakes = (Brakes_t)kBrakes;
    const int32_t rel = (int32_t)((uintptr_t)&BrakesHook - (kSite + 5));
    DWORD old;
    VirtualProtect((void*)(kSite + 1), 4, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)(kSite + 1), &rel, 4);
    VirtualProtect((void*)(kSite + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)kSite, 5);
    Log("throttle hook installed (part throttle / braking from the triggers: %s)", g_cfg.analogTriggers ? "on" : "off");
}
