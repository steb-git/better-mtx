#pragma once
#include <windows.h>
#include <dinput.h>

using DirectInput8Create_t = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

void DInputSetReal(DirectInput8Create_t real);
HRESULT WINAPI HookedDirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID* out, LPUNKNOWN outer);

// Fixed instance GUIDs of the virtual pads; written to the game's settings as pad0/pad1.
const GUID& VirtualPadGuid(int player);
