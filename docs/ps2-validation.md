# Independent supplemental PS2 validation

Baseline is rootBrz/Claude's feature/ps2-rendering commit 2fb915d. Their restoration and in-game findings take precedence; the following is complementary, not a merge of the earlier review branch. No source changes have been made.

## Original PS2 airborne frames

A real PS2 Rock Quarry free ride on a user-owned disc, PCSX2 OpenGL software renderer, captured an actual jump (the resulting HUD reported a jump record of 68.9 ft; that is traveled distance, not measured vertical height). Draw data was saved from the original GS. The screenshots and GS dumps are local evidence, not distributed assets.

Decoded the four recorded fields of each GS dump, packed GIF PRIM/PRMODE and XYZ vertices, counting nondegenerate submitted triangles only under the projected-receiver signature: context 2, ALPHA 0x3000000066, TEST 0x5080B, FRAME 0xFF000000000A0000, ZBUF 0x1010000D2, 256-square shadow texture TEX0 0xE20213E00, FGE off. This excludes the approximately 4,000 triangles of a separate context-2 offscreen pass with TEST 0x30000 and FRAME 0x20401F0, despite that pass also carrying the same alpha/texture state.

| Local capture suffix | Visible scene | Receiver triangles per field |
|---|---|---|
| 032834 | approach | 11 / 11 / 11 / 11 |
| 032834_(2) | approach | 15 / 15 / 12 / 12 |
| 032835 | takeoff | 10 / 11 / 11 / 11 |
| 032835_(2) | airborne | 0 / 0 / 0 / 0 |
| 032842 | landing and jump HUD | 23 / 23 / 23 / 23 |
| 032842_(2) | ground | 28 / 28 / 28 / 28 |
| 032842_(3) | ground | 31 / 31 / 31 / 31 |

The airborne screenshot actually shows no projected ground shadow. However, the position/framing does not establish a visible ground receiver within the caster's 128-inch footprint. It therefore is not evidence for a finite height cutoff and does not invalidate the VU1 receiver clip investigation in the new baseline. A controlled matching receiver geometry and measured caster height would be needed. No change to rootBrz's shadow code is proposed.

## Checks retained from the earlier build

The previous 6c6e7a9 hardware DXVK review established exact RGB subtraction across 6,220,800 channels in two levels and during live PS2→Classic→Better→PS2 transitions; the original PS2 display, palette and sampler code is byte-for-byte unchanged in 2fb915d. The actual live readback mean shifts were -4.9975, 0, 0 and -4.9625, with zero alpha changes. Those are historical tests of the unchanged pass, not a repeat of rootBrz's new supersampling or split-screen tests.

Native Windows remains untested. The exact upstream toolchain build and the local cross-build must be distinguished. The latter uses the earlier local MSVC-compatible clang-cl setup, source-identical prebuilt controller objects, scalar Opus, and a temporary Clang force-include guard restored after compiling. The unrelated existing SBC C++ test does not compile under this cross-toolchain; the production ASI and palette-test targets do.

## Moving particles on the new baseline

Built the exact 2fb915d production ASI, then a separate diagnostic binary that can bypass only PS_GsSprite while keeping the new shadow/fog/palette/display code and the stock particle draw, material, and blend state. In two actual Rock Quarry free rides, the same native placement and gas-input sequence went from rest through dust, the pond, airborne jump and crash. Both recorded eight native final-present captures, held 60.0 FPS after loading on RX 7800 XT / Proton-DXVK and exited at the scheduled quit without native exceptions. The new fog start logged 3200.0, matching rootBrz's analysis.

| Latest diagnostic | Draw-hook calls (last sample) | Eligible plain alpha calls | Shader set | Cleared at end of draw |
|---|---:|---:|---:|---:|
| PS2 shader active | 20,032 | 3,112 | 3,112 | 3,112 |
| Shader-only bypass control | 20,053 | 3,036 | 0 | 0 |

No additive case was encountered in these two PS2-only runs; they do not exercise the non-PS2 path. All eligible native calls applied and cleared the shader as designed. Throttle summaries matched the previous gameplay path (gas on 298 of ~600 ticks, then 508/509, speeds avg/max 10.3/26.7 then 13.1/18.3). The capture timings were not frame-exact; differing speedometer values, animated dust/water and camera positions preclude trustworthy pixel-level effect subtraction between the runs. The images demonstrate intact water/splash, dust, rider and HUD during movement and the long jump; they are not proof that the moving dust matches actual PS2 opacity. There is no verified regression or basis to change the new shader. The console draw captures above exercise a different route and bike, so they are not directly aligned to these PC pictures.

Earlier GS draw audit of the four stationary reference captures (Compound, Everglades, Quarry, Redwoods) also found that alpha-blended world geometry in context 1 generally kept depth writes enabled (ALPHA 0x44 and variants 0x54/0x68). The final-depth fog approximation cannot in general reproduce independent fogging of a translucent layer over a different depth, even when the visible surface writes depth. Current moving water/splash tests do not establish a specific matching console discrepancy. A broad transparency exemption or new fog pipeline would be speculative, so keep the current implementation until a matched draw demonstrates the need.

## Actual recorded replay

RootBrz's notes explicitly leave recorded replay unverified. A normal exhibition race in Los Angeles (eight actual riders, game mode MotoxExhibitionRace, demo mode Off) was started through the existing test harness, and the player actually drove after releasing/reapplying throttle once the gate opened. The retail pause menu omits Instant Replay when the DBG_MM symbol is absent. An isolated copy of the user's archive changed just five bytes in MotoxMenusMain.qb, replacing that debug condition's name operand with integer 1 (same length), to expose the already-existing native menu item. The original archive remained untouched and its scratch symlink was restored and hash verified afterward. No archive or test-only code will be distributed.

Selected the original Instant Replay entry through the real pause menu after recording the race. Its native script selects ReplayMode, stops recording, and restarts in playback; during the sequence screenshots show the recorded start/holeshot from external replay camera views and then the original **End Replay** menu (Restart/Retry Level). Nine final-present captures, 1920x1080 hardware DXVK, 85-second controlled run with normal scheduled native ExitProcess 1 and no exceptions. Last 10-second frame interval 60.0 FPS, zero extra refreshes and zero hitches. The diagnostic logged 36,322 eligible plain-alpha particle calls, every one applied and cleared. This validates actual native playback/rendering, not just a synthetic race HUD screen; it does not certify the normal post-finish menu path, saved replay loading, or Windows.

The first retail-menu attempt confirmed DBG_MM was missing and selected Select Level rather than replay. That attempt is excluded. No restoration source changes are necessary based on these results.

## Status

Preserve the latest five commits and the associated private IDB update. The new PS2 preset has actual independent playback and moving particle coverage; the remaining discrepancies (exact translucent layer fog and shading details) and validation gaps (native Windows, other hardware, exact high-airborne receiver geometry) are explicitly identified above. No additional code change is justified without a matching discrepancy. Treat the current PS2 restoration as evidence-limited rather than claiming exact parity.

## 2027-01-01: integration smoke with native high-FPS work

The PS2 restoration source was compared with the subsequent local combined
build. The separate timing fixes belong to #5; the combined installer
also has to regenerate the menu definitions and validate both sets of
archive hashes. They are intentionally not bundled into this independent
PS2 pull request.

Actual Compound smoke tests on RX 7800 XT, CachyOS Proton/DXVK, with
Original PS2 selected: 2198 texture palettes recognized; fog start
3657.1 with packed color 0x23505050 and clip 2 to 120000. A 1500 FPS
target measured 1063.7 FPS in the first ten-second interval, then saved a
world photo and exited normally (22.02 s). A later 700 target measured
577.9 FPS in the first ten-second interval including loading, then
saved another world photo and exited normally (23.02 s). The timing
audit also completed mouse navigation at 697.6 FPS.

This is compatibility evidence for the combined build, not a new
PS2 reference comparison or proof of rendering parity at all frame rates.
The independent PS2 branch retains the same restoration logic and
prior validation; the subsequent native Windows follow-up is below.
The documented renderer limitations remain open.

## 2027-01-02: native Windows validation

Independent PS2 runtime at `2a82ffe`, Windows 11 Enterprise build
26300.10253; Ryzen 5 7500F, Radeon RX 7800 XT, native AMD Direct3D9
(driver 32.0.32031.5009). VS2022/MSVC 19.44, SDK 26100 local native
build passed using an ignored `runtimeobject` link override for the
older SDK instead of the documented VS2026. No tracked production source
changes were needed. Native palette, import, controller backup fixture,
installer install/repeat/uninstall, and generated menu tests passed.
Original executable/menu/loader restored byte-for-byte. D3D9 accepted
the committed fog and sprite shaders. The native FXC fog bytecode was
identical; 35 alpha draws matched the alternate valid FXC sprite shader
with zero 8-bit channel difference.

Actual native gameplay, 1920x1080 output, independent PS2 branch:

- Rock Quarry (Original PS2): steady 59.7-60.0 FPS; game clock 10.00 s
  in 10.00 s; fog start 3200, packed color 0x5078918C, clip 2 to 120000.
  2198 known palette textures loaded. Live supersampling 1x -> 2x -> 1x
  -> 3x -> 1x completed with valid 1920x1080, 3840x2160 and 5760x3240
  captures; no freeze. Riding capture included airborne rider and dust.
- Compound: Classic PC, Better and Original PS2 all reached 60.0 FPS.
  Matched stationary scene captures exhibited the expected distinct
  presets and PS2 fog start 3657.1, packed color 0x23505050, clip 2 to
  120000 only with Original PS2. Live PS2 -> Classic -> Better -> PS2
  switching restored that fog without restarting.
- Normal Pause > Options > Better MTX > Display > Advanced > Lighting
  navigation selected and saved Classic PC and, in a separate run,
  Original PS2, whose fog returned during the live preview. All runs
  completed their planned shutdown without freezes.

This completes native Windows compatibility checks for this PR, not
another quantitative PC/PS2 parity comparison. Exact translucent-layer
fog, pixel-for-pixel PS2 parity, other GPU families and exhaustive native
Windows replay/multiplayer coverage remain unverified. Timing changes
are still a separate PR (#5); the PS2-only tests used normal 60 FPS.
