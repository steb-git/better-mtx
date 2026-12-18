#pragma once
#include <string>

// [Display] WindowMode = fullscreen | windowed | borderless (see display.cpp).
void InstallDisplayMode();
// Switch the window mode while the game runs (game thread). Windowed <-> borderless moves the window; to or from
// fullscreen goes through the game's own lost-device reset on the next frame.
void DisplaySetMode(const std::string& mode);
