#pragma once

// Game / UI brightness sliders in the Display Options menu (values in BetterMTX.ini [Display]).
void InstallBrightness();
struct IDirect3DDevice9;
// Game Brightness as an exposure factor, in stops like photo mode's Exposure: 50 % = -1 EV (0.5), 100 % = 1, 150 % = +1 EV
// (2). The picture is exposed by Expose() in photo.hlsl: in Speed Blur's / Smooth Edges' last pass, photo mode's final
// pass, or PhotoFxExpose.
void BrightnessTestPresent(IDirect3DDevice9* dev);   // test load=N, before each Present
bool GameTalking();   // a career conversation is on screen (game thread)
float GameExposure();
float GameContrast();   // [Display] Contrast for Punch() in photo.hlsl, 0..0.78, 0 = the game's own
// Without shaders: a plain multiply blended over the bound target (factor, 1 = none; up to 2).
void BrightnessBlend(IDirect3DDevice9* dev, float factor, unsigned less = 0);   // less: levels taken off every channel, instead of the factor
