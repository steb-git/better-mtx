# Original Xbox rendering audit

Scope: restore the verified original Xbox appearance at modern resolutions, not its native output resolution or television artifacts. This is a paused research handoff, not a feature submission. It is independent of the PS2 implementation ([PR #6](https://github.com/steb-git/better-mtx/pull/6)); the research used PS2 branch 2fb915d and validation 4bce233 as context. No Xbox preset or production rendering change has been made. If resumed, preserve Classic, Better and any merged PS2 changes.

## Source and assets

Original USA Xbox disc, executable default.xbe SHA-256 f4e90924c40a5019485a9b54c807f7c1ee50561e607c0d0c411083a0fccb0ac3 (matched exactly to the disc's XDVDFS entry). IDA addresses below are Xbox virtual addresses. PC reference is the supported retail PC executable (SHA-256 01fe3db57a64097185fb8991954ef8021971a8d74bd2e259e35869dd126abd21) and original level files; the local test installation and console references stay outside Git.

XDVDFS descriptor at 0x10000, root sector 0x108, size 0x64. The Xbox PRX scene archives are Neversoft PRE v3; PC Zpre archives are gzip-wrapped equivalents. Decompressed and compared corresponding names and contents, not packed sizes. **58 matched base and network scene packs, 224 identical entries, zero different and zero unmatched entries**. Xbox GhostTownscn.prx and GhostTownscn_NET.prx have no matching PC scene archives in this installation (known unrelated Classic test-load failure). This proves the matching level geometry, textures, and skies are already present in the PC port. Do not copy console assets or restore unrelated missing maps in a rendering preset.

Graphics QB scripts identical: engine Camera, Game Levels, Skater particles, MotoX particles, MotoXCamera, MotoXGameModes, and MotoXLightingTool. MotoXLevels differs by 23 bytes in total size; investigate the actual changed script path before claiming equivalent lighting commands. No need to import scene art or invent a general color grade.

Reproduce the read-only comparison with the included helper and locally owned original game files (do not commit the files or extracted content):

```sh
python tools/compare_xbox_scenes.py /path/to/xbox.iso /path/to/PC/data/pre --pc-qb /path/to/original/qb.pre
```

Use the original retail QB archive, not the installer-modified menu archive. The expected summary is 58 matched packs, 224 identical entries, zero different/unmatched entries and two missing PC packs.

## Confirmed gamma ramp difference

Xbox script registration: GetGammaValues at 0x155A10 and ApplyChangeGamma 0x155AC0 dispatch to 0x9E450/0x9E430, then 0xAFFA0/0xAFEC0. Unlike the PS2 platform stubs, these are functional. Xbox 0xB5610 initialization calls 0xAFEC0 with R/G/B 0.14/0.13/0.12. This clamps each input to 0..1, sets channel denominators to 2*x+0.5, rebuilds a 3×256-byte LUT at 0xAFE00 and queues it to the native presentation layer at 0x1F2E70.

For each channel, the recovered Xbox equation is `floor(256 * (i / 256) ** (1 / (2 * x + 0.5)))` for byte index i=0..255 and clamped gamma value x. The x87 gamma builder divides 1.0 by the channel denominator, uses i/256, exponentiates, multiplies by 256, and truncates to a byte. PC 0x5B1040 uses the **same input defaults** but multiplies the denominator by 1.3, then builds a 16-bit ramp at 0x5B0F80. The PC change substantially brightens the output.

| Input channel | Xbox default LUT R/G/B | PC default LUT approximated to 8 bits |
|---:|---|---|
| 32 | 17 / 16 / 15 | 32 / 31 / 29 |
| 64 | 43 / 41 / 39 | 65 / 62 / 60 |
| 128 | 105 / 102 / 100 | 129 / 126 / 124 |
| 192 | 177 / 175 / 173 | 192 / 191 / 189 |

### Actual console visual confirmation

xemu 0.8.141 OpenGL software renderer in a separate Xvfb instance, native internal 1× scale, 800×600 displayed window. User's owned Xbox disc; separate copied HDD and EEPROM and no changes to the regular emulator profile. Stationary Travis Compound Free Ride, stock camera and default gamma. Compare to the PC Classic pre-presentation capture center-cropped to 4:3 and resampled 640×480. Camera/texture sampling differences prevent pixel-exact parity.

| Ground ROI (x,y,x2,y2) | Actual Xbox | PC Classic raw | PC raw mapped with recovered Xbox LUT |
|---|---|---|---|
| 140,300,224,365 | 42.91 / 54.60 / 23.40 | 66.20 / 82.20 / 45.95 | 44.84 / 57.08 / 24.72 |
| 80,320,160,400 | 44.58 / 56.16 / 24.23 | 65.07 / 80.88 / 45.18 | 43.85 / 55.89 / 24.15 |
| 140,210,210,245 | 41.50 / 53.36 / 22.48 | 62.39 / 78.16 / 43.05 | 41.47 / 53.33 / 22.51 |

The recovered native curve predicts the displayed Xbox ground colors without an arbitrary grade. The foliage region was less closely aligned, so do not explain all visual differences with this alone. Scope the gamma to the finished rendered image, not just the world; ensure the PC hardware presentation LUT does not double-apply in fullscreen, and restore it outside Xbox. Reference screenshots and IDB remain local.

## Native fog

Xbox SetFogDistance 0x158810 -> 0x7A210 writes -script distance, then end = -distance -7200. SetFogColor 0x158860 -> 0x7A230 writes native fog RGB and shader constant 4 gain clamp A/128; the script exponent path 0x7A220 stores an input then reaches a stub. Xbox D3D state emitter 0x1F6C80 handles mode 3 as linear, emitting native coefficients based on start/end, and the enable is explicitly written. Xbox disables fog in several local rendering passes and restores it afterward (e.g. 0xB7D90). PC has corresponding script state but forces the native hardware fog enable off; the PS2 reciprocal-depth approximation is not an Xbox replacement. Need identify shader fog output/sky exemption and compare actual Xbox far terrain before choosing a correct PC implementation.

Do not claim Xbox visual parity yet. Native Windows and real Xbox hardware display remain untested; stationary reference is emulator output.

## Handoff: remaining work (not implemented)

1. Start with the gamma curve alone. Verify the original PC gamma ramp at fullscreen presentation, windowed mode and Proton/DXVK before choosing the integration point. Use a scoped native ramp or a final-image shader, not both. Test live preset changes and device reset, and preserve the original behavior outside Xbox mode. Compare matched scene regions and UI at several resolutions, including supersampling.
2. Trace the Xbox fog vertex/shader output and local pass state changes; capture matched distant terrain and sky on more tracks. The current native start/end evidence is not sufficient to specify how fog should be applied to every PC material.
3. Check differences in MotoXLevels.qb, lighting, foliage, transparency, shadows, particles, replay/camera views, HUD and menus with actual matching console/PC scenes. Do not copy console assets or apply guessed filters.
4. If the maintainers decide to implement an Xbox preset, integrate it in BetterMTX.asi and BetterMTX.ini, retain the native hardware performance and other presets, and follow CONTRIBUTING.md's byte checks, signed commits and native Windows/actual-game testing. No Windows, physical Xbox, GPU performance or implementation validation has been performed for this research.

The local Xbox IDA database contains annotations for the gamma and fog functions listed above; addresses and formulas are recorded here so the work is reproducible with a legitimately obtained matching executable. No game binaries, IDBs, images, archives, or music are included.
