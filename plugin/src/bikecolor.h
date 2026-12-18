#pragma once

// Lightbar colour from the current rider's bike manufacturer (MTX.exe).
// InstallBikeColorHook: call once on the game thread at startup, after MTX.exe has been verified
// and before the game's script system initialises (it patches the script CFunction table).
void InstallBikeColorHook();
// Re-read the manufacturer if a profile CFunction ran since the last call. Game thread, once per frame.
void BikeColorPoll();
// 0xRRGGBB of the current bike's manufacturer, or 0xFFFFFFFF if unknown. Thread-safe.
unsigned CurrentBikeColor();
// Manufacturer name for logging ("unknown" if none).
const char* CurrentBikeMaker();
