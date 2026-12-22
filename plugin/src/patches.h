#pragma once
#include <cstdint>

// In-place patches to MTX.exe (2004 Aspyr build, sha256 01FE3D..BD21 before the LAA flag).
void ApplyGamePatches();

// Redirect an import thunk 'jmp dword ptr [slot]' at 'thunk' (6 bytes) to 'hook'. The hook reads the real function
// from the IAT slot at call time, so this works whatever DLL the slot is bound to (renamed/proxy imports in modded
// exes) and even if the plugin is loaded before the imports are bound. False if the thunk bytes differ.
bool HookImportThunk(uintptr_t thunk, uintptr_t slot, void* hook);

// PS2 Cross (gas) pressure of player 1 as last fed to the game, 0..255.
uint8_t GameGasPressure();
bool PS2PadHookActive();
// True on the main menu (the game's front end, with its riding demo in the background).
bool GameInFrontEnd();
// [Display] ButtonPrompts changed while running (game thread): switches between button icons and key names.
void ApplyButtonPrompts();
// Player 1's prompt style right now: 0 key names, 1 Xbox icons, 2 PlayStation icons.
int PromptStyleNow();
// Script CFunction: true when the help pages should show a PlayStation pad (player 1's controller / icon setting).
bool __cdecl MTXE_PlayStationPad(void* params, void* script);
