#pragma once
#include <cstdint>
#include <d3d9.h>

// Photo mode (photo_mode.cpp), after Forza Horizon's: opened from the pause menu (Photo Mode item). The game stays
// paused with time frozen; an orbit camera around the bike or a free camera; a settings list on the left made of the
// game's own menu pieces (QB pages from tools\menu_settings.py); photos saved to Pictures\MTX Mototrax Captures.

// Script CFunctions (QB pages):
bool __cdecl MTXE_PhotoMode(void* params, void* script);       // can it start? (and starts it)
bool __cdecl MTXE_PhotoGet(void* params, void* script);        // option_read_script: value = list index
bool __cdecl MTXE_PhotoSet(void* params, void* script);        // option_write_script
bool __cdecl MTXE_PhotoPoseAnim(void* params, void* script);  // mtxe_photo_pose: anim
bool __cdecl MTXE_PhotoBar(void* params, void* script);        // slider: bar_id, bar_scale
bool __cdecl MTXE_PhotoExit(void* params, void* script);       // Back from the page
bool __cdecl MTXE_PhotoKeyboard(void* params, void* script);   // keyboard prompts?
bool __cdecl MTXE_PhotoPlayStation(void* params, void* script);   // PlayStation prompts?
bool __cdecl MTXE_PhotoPage(void* params, void* script);       // page = the tab shown (0..2)

bool PhotoActive();
// Photo mode's Rider: Hide: the player's rider and bike (and so their shadow) aren't drawn (rider_mask.cpp).
// Game thread, once a frame before the world is drawn: input, camera.
void PhotoTick();
// Render thread (= game thread), from DrawAllHook: before the game's 2D drawing (filters) ...
void PhotoBeforeUi(IDirect3DDevice9* dev);
// ... and after it and the game's blur pass (the photo, the shutter flash).
void PhotoAfterUi(IDirect3DDevice9* dev);
// The game's 2D drawing (the settings list, messages) is hidden: UiDraw skips it.
bool PhotoHidesGameUi();
// The game gets no controller / keyboard input but what PhotoMenuPad says while photo mode runs (patches.cpp).
bool PhotoBlocksInput();
// What the game's menu gets meanwhile: bit 0 up, 1 right, 2 down, 3 left (d-pad / arrow keys), 4 back (B / Esc).
uint32_t PhotoMenuPad();
// Device reset: free GPU resources.
void PhotoDeviceLost();
