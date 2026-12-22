#pragma once
// Race vignette (Advanced Display > Vignette, [Display] Vignette: 0 off, 1 sides, 2 top, 3 both). vignette.cpp.
struct IDirect3DDevice9;
// Each frame before the HUD (not in photo mode): fades in while riding, out in menus and pauses.
void VignetteBeforeUi(IDirect3DDevice9* dev);
// The kind chosen (0 off, 1 sides, 2 top, 3 both): photo mode's Vignette / Top Shade presets
int VignetteChosen();