#pragma once
#include <d3d9.h>
#include <cstdint>

void InstallPs2Palette();
// (for the test) material: the game's, a call of 0x5B2980 being done with it. dirty: its colours have to go to the card anyway. Returns whether they have to.
bool __cdecl Ps2PaletteSubmit(const uint8_t* material, unsigned dirty);
HRESULT __stdcall Ps2PaletteUpload(IDirect3DDevice9* d, UINT first, const float* colours, UINT count);
