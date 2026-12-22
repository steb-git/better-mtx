#pragma once
#include <cstdint>

// Live ride data for the local player's bike, sampled once per physics tick on the game thread
// (hook on the wheel ground-probe call at 0x4C3676), read by the haptics thread.
struct TerrainSample {
    bool valid = false;        // a local player bike was seen recently
    float speed = 0;           // forward speed, m/s (negative = rolling backwards)
    bool inAir = false;
    // per wheel: 0 = rear, 1 = front
    bool touching[2] = {};
    int terrain[2] = {-1, -1}; // TERRAIN_* - 10000 (16 asphalt, 18 gravel, 20 grass, 22 dirt, ...), -1 = none
    float bump[2] = {};        // summed |suspension compression change| since the last read, metres
    float slide[2] = {};       // max |sideways slide speed| since the last read, m/s
    float landing = 0;         // impact speed of a landing since the last read, m/s (0 = none)
    int ticks = 0;             // physics ticks since the last read
};

void InstallTerrainHook();
// Local player (0 = player 1, 1 = player 2) whose bike physics object this is, -1 = not a local player's bike.
int BikeLocalPlayer(uintptr_t bp);
// Returns the latest state and resets the accumulators (bump, slide, landing, ticks).
TerrainSample TakeTerrainSample();
// True once the physics hook is installed (then TerrainSample::valid means player 1 is riding).
bool TerrainHookActive();
// Player 1's bike physics ran in the last 250 ms (riding: not paused, in menus or loading).
bool PlayerRiding();
// Milliseconds since player 1's bike physics last ran (0xFFFFFFFF = never): a crash stops it until the respawn.
unsigned long MsSincePlayerRiding();
// Milliseconds since player 1's bike was last in the air (0xFFFFFFFF = never).
unsigned long MsSinceAirborne();
// 0..1 surface roughness for a terrain index (how much it buzzes while rolling).
float TerrainRoughness(int terrain);
