# PS2 rendering: evidence and implementation plan

## Scope

1. Use the existing level script state. Do not import lighting tables or grade scenes by eye.
2. Restore distance fog before the HUD with the existing readable world depth. Compare against GS vertex fog, especially silhouettes, sky and translucent draws. Leave Better's separate ground mist alone.
3. Compare unmodified PC captures with the same starting views before changing transfer, geometry, material or shadow code. Require draw-level evidence before adding another effect. Keep Xbox out of the selector until independently verified.

## Sources

US NTSC, SYSTEM.CNF 1.01, SLUS_203.99 (PCSX2 CRC 5920CED6), ELF SHA-256 `e9d7c0a90eff515bf818c07f46a60f31ec10bcd5567bd45be75152a9a919fd59`. PC: BetterMTX's supported LAA executable `36dafab235753363b4746626e42cbda0402ddca3977cb2ccd97482af8c29bf20`. Addresses below are virtual, not file offsets.

MTX.HED has 8,580 little-endian offset/length pairs followed by zero-terminated paths aligned to four bytes. WAD base on this image: `0x1C086000`. Comparing `Levels/*/*_scripts.qb` against gzip-decoded retail and installed PC `*_scriptsZqb` using `tools/qbdis.py` and shared names: all 29 light blocks agree, two pairs lack the block. `scripts/Game/Levels.qb` (`set_level_lights`) feeds ambient, directional lights, modulation and fog to the engine. A nonzero distance enables fog for a non-default load; zero disables it.

The PS2 `.geom.ps2` is outside `Pre/<level>scn.pre`; its `.tex.ps2` is inside. PC `scnZpre` contains `.scn.xbx` and `.tex.xbx` despite running on PC. Main scene sizes in bytes after PRE decompression (sky excluded):

| Level | PS2 geometry | PC scene | PS2 textures | PC textures | GS FOGCOL |
|---|---:|---:|---:|---:|---|
| Compound | 3311504 | 2428762 | 2343888 | 2864248 | 505050 |
| Everglades | 4051984 | 3724029 | 2231308 | 2824440 | 645050 |
| Rock Quarry | 2845968 | 2904246 | 1329200 | 2051172 | 78918C |
| Redwoods | 2317792 | 1876288 | 1387872 | 1616848 | 826464 |

Different containers and sizes do not prove different source art. Material and vertex equivalence remains unverified.

## Renderer audit

* EE: `0x217438/58` enable/disable, `0x217478` distance, `0x2174D0` exponent (platform stub `0x15EA08`), `0x217508` RGBA. `0x15E9E8/0x15E9F8` store enable and start. `0x15EA10` keeps low 24 bits and saturates A/128. `0x18BE28` clamps enabled gain to 0.003–0.997; `0x18BF1C` writes RGB. `0x17CD4C–0x17CD9C` takes z = negative view Z; visibility is 1 up to start or when disabled, otherwise `1 + gain * (start/z - 1)`. That is the path for single objects; level geometry differs, see "Fog start". `0x16871C–0x168768` scales visibility by 255.99 and packs it into the high byte. This is EE evidence, not a disassembly of every VU program.
* GS: PCSX2 2.9.271 software captures, native scale, automatic 4:3, FXAA, anisotropy, Shade Boost, TV shader and widescreen patches off. Free Ride, default chase, no throttle. GIF path 3 shows FOGCOL (0x3D, BGR hex above) matching scripts; also zero on some passes. PRIM 0x7C/0x17C enables textured, shaded, fogged, blended strips. TEX1_1 `0xF8000000120` has linear magnification and mip filtering. ALPHA_1 includes `0x44` (source alpha interpolation) and `0x0A` (source only); RGBAQ includes `0x80808080`. Register writes alone don't establish a full-screen effect.
* In Compound, Everglades, Quarry and Redwoods, packed XYZF2 at Z=0 includes F=185, 115, 95 and 175 respectively, consistent with truncating `255.99 * (1 - A/128)` for A=35, 70, 80 and 40. There are also F=255 draws. With PRMODECONT clear, PRMODE `0x250` selects context 2, TEST_2 `0x5080B` and ALPHA_2 `0x3000000066`: `(0 - Cd) * 48/128 + Cd`. This retains 62.5% of the destination, close to PC `0x5BC3A0`'s projected shadow factor 160/255 (ZERO/SRCCOLOR). This does not prove equal shadow projections, mask coverage or caster positions.
* PC script entry points `0x4F1EB0/C0`, `0x4F8030`, `0x4F8080` dispatch to `0x578DA0/DC0/DE0`. Read enable (byte `0x73E230`), distance (float `0x65ED60`) and RGBA (`0x65ED7C`). `0x5A2560` scales alpha by 1/128. `0x5A24B0` writes D3DRS_FOGENABLE (28) but `0x5A24E8` forces it off, as does `0x5BB340` case 19 at `0x5BB59A`. Restoring that switch alone would give a linear end at start + 7200. Sample enable before `0x59CCFA` disables fog for UI (`0x59CCFF`); blur resolves at `0x59CD04` and the flag returns at `0x59CD0E`.
* PS2 `GetGammaValues`/`ApplyChangeGamma` (`0x212210/18`) just return true. PC `0x5B92DE` supplies RGB 0.14/0.13/0.12 to `0x5B1040`; `0x5B0F80` builds a display ramp `65536 * (i/256)^(1/((2*x+0.5)*1.3))`. Presentation-dependent, not a world shader. No evidence yet for a PS2 full-frame gamma, saturation, bloom or glare pass.

## Reference protocol

Keep captures and IDBs local, not in Git. Capture the first stationary chase view and a GIF dump with Shift+F8. Compare equivalent crops, not raw stretched pixels. The supplied PC/PCSX2 pairs have mean ground RGB (x 22–35%, y 62–76%) of 93/115/64 vs 57/72/39, 101/96/76 vs 64/60/48, 188/184/162 vs 141/137/121 and 44/38/30 vs 28/24/18 respectively. Unknown display transfer and mod settings: these are not calibration targets.

## First native comparison
Use the same career Free Ride start, default chase and no throttle. Local `comparison.png` columns: unmodified retail PC, BetterMTX Original PS2, PCSX2. PC used Proton/WineD3D at 1280×1024, no soft shadows, blur, vignette, extra dirt or edge smoothing. Values are mean screenshot RGB (0–255), not linear light. Framing, motion on the Redwoods slope and uncalibrated display transfer prevent pixel-level conclusions.

| Crop | Stock PC | Original PS2 preset | PCSX2 |
|---|---|---|---|
| Compound ground | 66/79/42 | 66/79/42 | 57/72/39 |
| Everglades deck | 72/67/50 | 73/67/50 | 64/61/48 |
| Quarry ground | 147/140/122 | 147/140/122 | 141/137/121 |
| Redwoods ground | 50/42/31 | 34/28/21 | 38/33/25 |
| Quarry sky (x 63–78%, y 2–13%) | 159/201/235 | 148/165/162 | 149/165/155 |
| Quarry far wall (x 12–23%, y 33–39%) | 67/65/60 | 100/99/85 | 89/90/79 |

The preset restores fog, not the entire PS2 renderer. It uses neutral world exposure and contrast, retaining the user's sliders for the other modes. One RGB-only SRCALPHA/INVSRCALPHA draw reads the existing INTZ depth before the HUD. For normalized depth d and clip planes n,f, with start = script distance / gain, `start/z = start/f + (1-d)*start*(f-n)/(n*f)`. This is a per-pixel approximation to interpolated GS vertex fog. It cannot separate translucent layers, fog-exempt draws or individual vertices on triangles crossing the start plane. Without readable depth this pass is unavailable. No per-level overrides, frame history, extra color copy or ISO import.

### Regression procedure and observed results

* Install over clean retail, repeat, then uninstall. Both installs produced `qb.pre` SHA-256 `77a677e402674a86bf86c1e1995bd9bb995067ddcc15cd238344628c5673ed28`; uninstall restored the original menu and executable byte for byte. The community package needs a separate install test.
* Pause Quarry, open Display → Advanced → Lighting. Cycle Original PS2 → Classic PC → Better → Original PS2. The world changed live behind the menu. Leaving the page saved 0 for Classic and 2 for PS2; restarting restored PS2 without changing brightness 125 or contrast 7. Check the photo orbit and HUD separately.
* Proton/WineD3D: 1920×1080 exclusive and borderless, Minneapolis at night and Atlanta indoors (GS FOGCOL `0x464D4D` and `0x808080`), Butterfinger FMX and the four outdoor starts. Stadium flyovers and grid slots differ; compare qualitatively. The virtual display had to advertise 1080p for exclusive mode. DXVK failed to start on this virtual display.
* Background race: eight riders, limiter 30, 2560×2048. Quarry: 60 setting, 1920×1080 base, 2× supersampling, sharpening 4, confirmed 3840×2160 depth and saved images. With `BMTX_TEST=quit=29,start=7,ride=9,prof=4,bshot=17,bshots=2,level=RockQuarry`, four median fog GPU query intervals were 5.89–6.46 ms on software rendering; a 10 s sample averaged 0.047 ms of instrumented BetterMTX CPU work, not fog alone. This is not hardware GPU performance or proof of hitting either cap.
* Outstanding: replay, Windows and hardware GPU profiling, and transparency. No Xbox preset or claim of parity.

## World mip bias and rider shadows

Original PS2 clamps negative world sampler biases on stages 0–3, including the depth-only path when Speed Blur and Smooth Edges are off. Requested bias is restored before HUD; effects settings remain independent. In isolated Everglades tests negative bound-stage samples fell from 1,185/2,566 to zero, and paired foliage motion residual fell from 0.931 to 0.776. See "Mip selection" for what the bias means.

SLUS-20399 projects the rider shadow onto X/Z over a 128-inch square (EE 0x1761A0, 0x17C418); shadow type 1 is vertical at distance 72 (0x1C9DFC). On PC the caster target is reconstructed from the existing 72-inch view at 0x5856C0. Original PS2 changes the view and both projection scales from 2/120 to 2/128 without altering the blend. The height limits are described under "Shadows in high jumps". Both native loops advance their caster iterator (0x57CAB0) to null, so the hook restores the original matrix even when casters are skipped. A preset transition invalidates prior crowd mask reuse.

In four GS dumps the projected shadows use context-2 ALPHA 0x3000000066, TEST 0x5080B, and a 256-square texture. The blend retains 0.625 of the destination, consistent with PC 160/255; a global blend or gamma change is not justified. Matched Quarry and Everglades captures moved the shadow beneath the rider. Previous shadow terrain ratios were 0.626 and 0.631.

Isolated Proton/DXVK tests:

- Eight-rider Miami grid: 33,351 receiver draws and 41,760 restores in PS2; zero matrix mismatches. Classic was also checked. Paused preset transitions PS2 → Classic → Better → PS2 restored correctly under direct config changes.
- Freestyle ramp approach, jump and landing: no near rejection in 15,497 overlapping sphere tests; Miami had zero in 100,745 tests. Actual sphere near was 2, distinct from receiver-ortho near 80. The PC's far plane rejected high airborne receivers; see "Shadows in high jumps" for the fix.
- Uninstrumented eight-rider Miami event-driven replay produced twelve 3840×2160 images with soft shadows and exited normally. Directly invoking the replay script from the console crashed; that route is excluded from successful tests.

Manual feedback on the shadow candidate, native Windows, split-screen and unlocked-FPS regression remain pending. The existing Classic/Better modes and regular installation are unchanged.

## Clear-depth sky fog

The four native GS captures contain 112, 724, 40 and 44 nondegenerate all-Z=0 XYZF2 strip/fan triangles respectively, with uniform F values 185, 115, 95 and 175 (full scripted fog). Raw F=255/Z=0 records alone do not establish an unfogged sky. This supports correcting the depth-clear endpoint, not exempting all translucent materials from fog.

D3D9 INTZ clears to 1.0; treating it as a finite far-plane point underestimates the sky's fog opacity. The PS_ConsoleFog shader now uses start/z=0 at exactly depth 1.0, retaining the existing finite-depth formula below 1.0. The regenerated Pixel Shader Model 3.0 bytecode is 392 bytes and matches the compiled shader object.

Isolated 1920×1080 Proton A/B runs on Rock Quarry and Everglades with the previous shadow binary and new shader completed controlled 22-second runs, captured four images, and restored the earlier isolated binary. Each measured 10.02 game seconds in 10.02 real seconds. Coarse separate-frame comparisons are illustrative only; matched depth-masked sky/foreground, transparent surfaces, clear-depth overlays and far-plane geometry still require validation. This is not full per-material PS2 fog parity.

## 16-bit display copy

This corrects the renderer audit's statement that there is no evidence for a PS2 full-frame pass. EE `0x170490` builds one: the finished 32-bit frame, HUD included, is copied into a PSMCT16S display buffer (FRAME `0x0A0A008C`) with ALPHA `0x7F00000064`, DTHE on and DIMX `0x6273041573621504`. FIX is `(255 - blur) >> 1` (`0x151820`), so 127 is the value without screen blur.

The dither matrix holds each of -4..3 twice, and the result is cut to five bits. Iterated to its steady state, the copy takes exactly 5 levels off every input from 8 to 247. Reading both buffers from the video memory in two GS dumps gives:

| Scene | Drawn mean RGB | Displayed mean RGB | Shift |
|---|---|---|---|
| Compound start | 55.8/66.4/38.3 | 51.1/61.7/33.6 | -4.7 |
| Rock Quarry start | 132.8/133.8/121.2 | 128.0/129.0/116.4 | -4.8 |

The shift is -4.5 to -5.4 in every brightness band above 8, slightly less below that because black clips. Compound ground was drawn at 62/77/44 and displayed at 57/72/39; the stock PC capture above has 66/79/42.

The Original PS2 preset subtracts 5 levels after the 2D drawing (PC `0x59CD04`). The visible 640x448 dither pattern, the cut to 32 levels and the ceiling of 248 are left out on purpose. Videos do not pass through this hook. Measured in the game: see "In-game results".

## 16-bit palettes

About half of the PS2 textures have a palette in PSMCT16 (CPSM 2), which the GS expands as `v << 3`, so white is 248. The PC has the same pictures as DXT1, expanded as `v * 255 / 31`. That predicts PS2 = 248/255 * PC (0.9725) for these and no difference for 32-bit palettes. Textures were paired by checksum, or by picture where the checksum differs, and compared texel by texel over all levels, bikes, riders and spectators:

| PS2 palette | Textures | PS2 / PC | Mean difference | After * 248/255 |
|---|---:|---:|---:|---:|
| Levels, 16-bit | 1,995 | 0.9741 | -2.78 | +0.10 |
| Levels, 32-bit (control) | 2,181 | 1.0020 | +0.45 | not applied |
| Models, 16-bit | 293 | 0.9718 | -3.14 | -0.30 |
| Models, 32-bit (control) | 227 | 1.0023 | +0.56 | not applied |

Every world shader the PC game writes (`0x5BD540`) multiplies each texture by its own material colour, c0 to c3. Original PS2 scales that constant by 248/255 on its way to the card (`0x5BB294`, `0x5BB307`) for the 2,198 textures that are 16-bit wherever they were found (`ps2_palette_table.h`). The game only sends colours again when they change, so `0x5B2D0C` also compares which textures are 16-bit. No texture is changed and no colour is quantised. 81 textures that differ between places are left out, as are textures without a safe pair. `ps2_palette_test` covers the choice, alpha, and switching to Classic and Better.

## Mip selection

The PC scene files carry the PS2's K for each texture pass; -11.1 there is -11.0625 in the GS register. The PC turns it into a bias of `min(K + 8, 0)` (`0x5B3D48`, `0x5B46A8`). PS2 level minus the level a footprint-based sampler picks at 640x448, area-weighted median:

| Scene | Longest side of the footprint | Shortest side |
|---|---:|---:|
| Compound start | -1.71 | -0.38 |
| Rock Quarry start | -1.29 | -0.14 |

With K the PS2 lands near the shortest side, which is what anisotropic filtering picks. K evens out how large textures lie on the geometry; it is not a request for sharpness on top of a footprint. So Original PS2 keeps the bias at 0 and now always filters the world anisotropically, not only with Smooth Edges. Higher resolutions then pick finer levels than the PS2 did, on purpose. The PS2's hard steps between levels (nearest mip) are not copied.

## Vertex colours and materials: no difference

`.geom.ps2` holds colours as VIF V3-8 followed by V4-16 positions in 1/16 units, relative to each packet. 500 packets each from Compound and Rock Quarry were placed against the PC scenes, all 1,000 successfully, 54,132 vertices:

| Scene | Material colour | PS2 = PC vertex * material |
|---|---|---:|
| Compound | plain (0.5) | 99.0% within 2 levels |
| Compound | coloured | 98.1% |
| Rock Quarry | plain (0.5) | 99.8% |
| Rock Quarry | coloured | 100.0% |

The PS2 has the material colour multiplied into the vertices, the PC multiplies in the shader. Nothing to correct.

## Fog and shadows: checked against the draws

* GS fog F is a straight line in GS Z: 100% (Compound) and 92.5% (Rock Quarry) of the partly fogged vertices within one step. Z is linear in 1/z, and so is `start/z` in PS_ConsoleFog, so both agree inside a triangle.
* All 1,236 vertices of unfogged Rock Quarry draws lie before the start plane of the captures: no fog-exempt world draws in these views.
* Triangles across the start plane are the exception (GS interpolates past the bend). They cover 0.8% and 2.6% of the picture and change it by 0.02 levels at most on average. Not worth a pass.
* Projected shadows: 256x256, ALPHA `0x3000000066` (keeps 0.625), nearest filtering. Strength matches the PC. The blocky nearest edge is left out on purpose.

## Fog start

The fog of level geometry does not begin at the script's distance but at **distance / gain**. EE `0x18C748` puts the gain into the [3][3] of the projection, so the clip w is gain * z. VU1 `0x72`-`0x16B` limits w to the script's distance and takes `1 - gain + gain * min(1, distance / w)`, which is `1 - gain + distance / z`.

| Scene | Script distance | Gain | distance / gain | Measured in the GS dump |
|---|---:|---:|---:|---:|
| Compound | 1000 | 0.273 | 3657 | 3658 |
| Rock Quarry | 2000 | 0.625 | 3200 | 3197 |

The dumps give GS Z = 8392718 + 2^23 / z. The scale of z was checked with the shadow texture, which is 128 inches wide on the ground: median length ratio 1.000 and 1.002. An earlier reading took the texture Q for 1/w and put the start at the script's distance. The preset then fogged everything between the two distances, 6 to 8 levels too bright.

Bikes, riders and other single objects take the EE path above, which begins at the script's distance. One pass over the depth buffer cannot tell them apart, so a rider farther away than that distance has less fog than on the PS2.

## Shadows in high jumps

VU1 `0x2DB` leaves a triangle without shadow when it is outside the 128-inch square or 48.5 inches or more above the caster's origin (clip mask 0x1F). It has no limit below. The PC's far plane dropped the shadow 428 inches above the ground. Original PS2 now uses the PS2's limits.

A test build moved only the shadow's camera, with the rider standing at Rock Quarry. Darkened pixels: 12,179 at 0 inches, 12,135 at 450, 12,377 at 3,000; with the ground 40 inches above the origin 12,545, at 60 inches 400. The old limits gave no shadow at 450. A real jump of that height was not photographed.

## Dust and smoke

The PC draws its sprites in `0x5A5F10` (slot `0x63531C`) with `MODULATE2X` for colour and alpha. That equals the GS's `texture * vertex / 128`; the textures, the scripts (`motox_particlesys`, `DustParticles`, `MotoxBike`) and the number of sprites (9 on the PC, 9 or 10 in the captures) agree too. Yet the exhaust looked thicker on the PC.

The difference is rounding. The GS multiplies the alphas and blends in whole numbers, both rounded down, and the exhaust's alpha only runs from 15 to 0 of 128. Ten of its sprites over dark ground, calculated: 20/19/34 added on the GS, 29/28/45 with the PC's rounding.

`ps2_particles.cpp` puts the shader `PS_GsSprite` in where the game sets "no shader" (`0x5A600F`), only in this preset and only for plain alpha or additive blends. Added over the rider's shadow, Rock Quarry, standing (six pictures averaged; PCSX2 is one frame from a slightly different camera):

| | R/G/B |
| --- | --- |
| before | 26/29/39 |
| now | 19/22/30 |
| PCSX2 | 12/12/16 |

So it is closer, not proven equal. Classic and Better: 99.99% and 99.92% of the still pixels identical, none more than 2 levels off. With Speed Blur on, this preset no longer gets the plugin's brown tint of dust: the tint steps aside for a shader, and the PS2 has none.

`kPsGsSprite` was compiled with Wine's `d3dcompiler_47`, with the swizzles that `ps_2_0` forbids replaced; `tools/build_shaders.ps1` makes it with `fxc`.

## In-game results

BetterMTX with a registered copy of the game, Wine with DXVK on a Radeon 780M, 1280x1024, free ride start, chase camera, all other effects off. The camera stands farther back than on the PS2, so the boxes were set on the same objects in both pictures.

| Place | PCSX2 | Original PS2 | Classic PC |
|---|---|---|---|
| Compound ground | 57/72/39 | 58/73/38 | 64/80/45 |
| Compound gate | 30/27/18 | 32/28/19 | 37/33/24 |
| Compound bank | 52/48/28 | 55/51/29 | 61/57/35 |
| Everglades deck | 64/61/48 | 65/62/48 | 72/68/54 |
| Rock Quarry ground | 142/137/121 | 141/137/121 | 146/142/126 |
| Rock Quarry far wall | 86/88/76 | 87/89/78 | |
| Rock Quarry hills | 131/132/111 | 131/133/112 | |
| Rock Quarry sky | 145/159/150 | 148/164/158 | |
| Redwoods ground | 38/33/25 | 41/36/27 | 34/30/24 |

* The Quarry sky stays 3 to 8 levels brighter. The PS2's dome has vertex colour 114/130/139, a 32-bit palette and fog F=95; the textures have the same mean on both and the PC picture fits the same tint. What is left is most likely another patch of cloud plus about one level of GS rounding; no missing colour was found.
* Checked by eye: Compound, Everglades, Rock Quarry, Redwoods, Minneapolis, Bayou, Hawaii, Daytona, Southwick, Freestyle 1, an eight-rider race, a freestyle run with its HUD, chase and head cameras, the menus, and changing the preset while riding and while paused. Compound, Everglades, Rock Quarry, Redwoods, Bayou and Daytona were seen again after the fog start was corrected, the rest only before.
* Graphics card time for a frame: 1920x1080 1.2 to 1.4 ms (fog 0.13), 3840x2160 through 2x supersampling 5.2 to 5.4 ms against 3.55 in Classic.
* Against the build before these PS2 fixes, pixels that stand still: Classic 99.99% identical at Rock Quarry and 100.00% at Everglades, Better 99.92% at Rock Quarry, none more than 2 levels apart. One earlier Everglades pair differed by a few levels both ways without a colour shift; two later pairs, one of them old against old, did not. Tracks with a start gate put the rider at a random gate and cannot be compared this way.

Split screen, tried with two riders in Southwick and Denver: both halves, HUDs and shadows are drawn, and the fog reaches both. Against Classic, the far rows of Southwick shift by -12/-7/+11 in the upper half and -12/-8/+11 in the lower one.

Supersampling switched while riding (1x, 2x, 1x, 3x, 1x), Proton (proton-cachyos-slr, its DXVK) on a real screen, this preset: each switch is done in about 20 ms and the pictures are right. On the hidden test display, where DXVK cannot show a picture, the same switch hangs, also with the build from before the PS2 work in Classic: a limit of that test display.

## Not verified

* Native Windows. Nearly all tests ran on a hidden display, where DXVK draws but cannot show the picture; only the supersampling run was on a real screen.
* A replay with the present build. The ghost race, an eight-rider race and its finish screen draw as they should, but none of them shows a recorded run or a replay camera.
* Dust and dirt while riding, and transparent surfaces, were seen but not measured against the PS2. Only the exhaust was.
* GhostTown crashes when the test mode loads it (`0x5A06DD`, a missing texture), in Classic and with older builds too.
