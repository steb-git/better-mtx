#pragma once
#include <windows.h>

// Keyboard and mouse buttons held in the game window, from the window messages the game thread takes off its queue
// (keys.cpp). Replaces GetKeyboardState / GetAsyncKeyState on the game thread, which now and then stall it for
// 2-10 ms (2026-12-19 measurement).
void KeysInstall(HWND gameWindow);   // once the game window exists (any thread)
bool KeyHeld(int vk);                // false while another program is in front
bool KeysFront();                    // the game is the program in front (clears the table when it isn't)
bool KeyDown(int vk);                // the table alone: after KeysFront(), for loops over all keys
// Mouse movement in screen pixels and wheel clicks (120 per notch) since the last call (game thread).
void KeysTakeMouse(int& dx, int& dy, int& wheel);
// Puts the pointer at (x, y) on screen without that jump counting as movement (game thread).
void KeysMouseRecenter(int x, int y);
