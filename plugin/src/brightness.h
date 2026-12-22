#pragma once

// Game / UI brightness sliders in the Display Options menu (values in BetterMTX.ini [Display]).
void InstallBrightness();
struct IDirect3DDevice9;
// The game brightness as a blend over the bound target (percent, 100 = none). Speed Blur's redirect defers it into its
// last pass (PhotoFxDeferBrightness) and calls this only when it falls back to a plain copy.
void BrightnessBlend(IDirect3DDevice9* dev, int percent);
