#pragma once
#include <cstdint>

// The game-side pieces of photo mode (photo_engine.cpp): MTX.exe addresses for freezing time, the pause menu and
// the game's own screen blur.
void InstallPhotoEngine();
// Freeze everything that still moves while the game is paused (particles, texture animation, ...).
void EngineFreezeTime(bool on);
bool EngineTimeFrozen();
// Leave photo mode: bring the pause menu back (game thread, outside a script call).
void EngineReturnToPauseMenu();
// Runs a QB script with no parameters (game thread, outside a script call).
void EngineRunScript(const char* name);
// The game's own motion blur (SetScreenBlur), 0 = off .. 255. False if it can't be driven.
bool EngineScreenBlur(int amount);
// The game is paused (PauseGame).
bool EngineGamePaused();
// The rider's last animation start (the animation component's play function, 0x4342A0) and starting it again that
// way, without a blend or a network message (photo mode's Rider Pose puts the riding animation back with it).
struct RiderPlay { void* comp = nullptr; uint32_t args[8] = {}; };   // args[0] = the animation's checksum
bool EngineLastRiderPlay(RiderPlay& out);
void EngineReplayRiderAnim(const RiderPlay& p);
