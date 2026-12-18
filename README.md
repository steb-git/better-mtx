<h1 align=center>Better MTX for MTX Mototrax PC</h1>

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/d20e91b8-8e8c-4fd1-a694-444d7cd85144" />

> Made as a *thank-you-offering* to one of the childhood games that defined my early teen years, this is a passion project that I spent my time with for people who wishes to relive that same nostalgia on newer hardware.
> 
A quality-of-life mod for **MTX Mototrax** (PC, 2004; Aspyr/Beenox port of the Neversoft THUG engine).
It ships as an ASI plugin (`BetterMTX.asi`, loaded by Ultimate ASI Loader as `winmm.dll`), and a
setup program that patches the player's own game files with byte-verified, reversible changes.
No game files are included in this repository or in the release zip.

Better MTX was called **MTX Enhanced** up to 1.2.0. Setup replaces an MTX Enhanced install and takes its
settings over (`MTXEnhanced.ini` → `BetterMTX.ini`). Internal names keep the old `MTXE`/`mtxe` prefix
(script functions, menu scripts, `*.mtxe-backup` files, the virtual pad GUIDs) so existing installs and
backups keep working.

Players: see [`release/README.txt`](release/README.txt), the instructions shipped in the zip.

## Features

| Area | What it does |
|---|---|
| Controllers | SDL3 input for Xbox, DualShock 4, DualSense, Switch Pro and generic pads; RT gas / LT brake layout (or original Xbox / PS2 layouts); d-pad and sticks in menus; pause with a warning when the controller disconnects |
| Button icons | Console glyphs instead of key names: PlayStation when a Sony pad is present, Xbox for everything else; correct accept/back and gas prompts |
| Vibration | Per controller: Xbox One/Series impulse triggers (RT engine buzz, LT brake grind, ground and landing feedback); no-trigger pads get it on the big motor; DualShock 4 light engine buzz; DualSense adaptive triggers |
| Terrain | Hook on the bike physics probe gives speed, air, per-wheel surface, suspension bumps, slides and landing impacts for the haptics |
| DualShock 4 | Lightbar (default yellow, bike maker colour), Bluetooth speaker for announcer / menu sounds / engine |
| Display | Windowed / borderless / fullscreen; menus, HUD and text kept 4:3 on wide screens; Game and UI brightness sliders |
| In-game settings | Options > Better MTX pages for every setting, saved straight away; pause menu Help |
| Discord | Rich presence: mode, track and what you are doing |
| Game files | 4 GB (Large Address Aware) MTX.exe; brighter menu palette; menu additions in qb.pre |

## Layout

```
plugin/            CMake project (Visual Studio 18 2026, Win32)
  src/             the ASI plugin
    main.cpp         entry, settings folder, init order
    names.h          the project's name and file names (and the old ones, for upgrades)
    config.*         BetterMTX.ini (version 8), shared with setup
    pads.*           SDL3 thread: controllers, virtual pads, haptic inputs
    haptics.*        vibration model per controller kind
    dinput_wrap.*    DirectInput8 wrapper presenting virtual pads to the game
    patches.*        game patches: pad packet, button prompts, CFunction registration
    terrain.*        bike physics probe hook (0x4C3676)
    brightness.*     brightness sliders, UI vertex colour, world pass, 4:3 UI on wide screens
    display.*        window mode: D3D9 CreateDevice/Reset wrap, ShowWindow/cursor fixes
    settings_menu.*  Options > Better MTX pages
    discord.*        Discord rich presence
    audio_hook.*     DirectSound hooks, engine telemetry (revs)
    ds4_speaker.*    DualShock 4 Bluetooth audio (SBC via libsbc) and lightbar
    unplug.*         controller disconnect warning
    watchdog.*       hang detection (writes a minidump next to the log)
  setup/setup.cpp  BetterMTX-Setup.exe: LAA patch, qb.pre patch, settings, uninstall
  test/            harness (loads the ASI outside the game), speaker/LED/Xbox trigger tests
tools/             Python RE tools: mtxre.py (dis/xref/find/str), qbdis.py, thpre.py (.pre archives),
                   menu_settings.py / menu_sliders.py (generate the setup's qb blocks), ...
third_party/       libsbc (Apache-2.0, with a local change: see VENDORED.txt)
docs/              design notes
release/           README.txt, LICENSES.txt and the uninstall .bat shipped in the zip
```

## Building

Needs Visual Studio 2026 (C++), CMake 3.20+ and the SDL3 3.4.22 Visual C++ development package
(`SDL3-devel-3.4.22-VC.zip` from the [SDL releases](https://github.com/libsdl-org/SDL/releases)),
unpacked so that `deps/SDL3-3.4.22/include` and `deps/SDL3-3.4.22/lib/x86` exist.

```
cmake -S plugin -B plugin/build -G "Visual Studio 18 2026" -A Win32
cmake --build plugin/build --config Release
```

Targets: `BetterMTX` (ASI), `setup` (BetterMTX-Setup.exe), `harness`, `speaker_test`, `led_test`,
`xbox_test`, `padlist`, `sbctest`, `sbcbisect`. Outputs go to `plugin/build/Release`.
An optional, untracked `plugin/local.cmake` is included if present (for local experiments).

After changing the menu additions, regenerate the setup headers (Python 3):
`python tools/menu_sliders.py --header plugin/setup/menu_block.h` and
`python tools/menu_settings.py --header plugin/setup/settings_block.h`, then update the expected
qb.pre hashes in `setup.cpp` (Setup reports the result's hash if it does not match).

## Testing

- `harness.exe <full path of the asi> <seconds>`: loads the plugin like the game does and runs the
  controller thread; writes `BetterMTX.log` next to the ASI. Good for settings and controller checks.
- `xbox_test.exe live`: triggers vibrate with the pull, sticks drive the grip motors (window must be in front).
- `speaker_test.exe`, `led_test.exe`, `padlist.exe`: DualShock 4 speaker and lightbar, connected pads.
- Setup: run `BetterMTX-Setup.exe install|uninstall <folder> /quiet /noreg` on a scratch copy of the game
  (MTX.exe + data/pre/qb.pre + winmm.dll) and compare hashes before and after.
- In game: `BetterMTX.log` reports every hook (`n/n`), controller capabilities, engine revs, terrain
  samples and the average trigger output every 10 s.

## How patches are made

Every patch checks the original bytes first and skips (with a log line) if they differ, so other
versions still start. Call sites are redirected with `E8 rel32`; script functions are added by wrapping
the CFunction registration call (0x4FE93D). Setup verifies game files by SHA-256 and keeps the originals
as `*.mtxe-backup`.

## Release

1. Bump `project(... VERSION x.y.z)` in `plugin/CMakeLists.txt` and `kVersion` in `setup.cpp`; build.
2. Copy `BetterMTX.asi`, `BetterMTX-Setup.exe`, `SDL3.dll`, `winmm.dll` (Ultimate ASI Loader),
   `README.txt`, `LICENSES.txt` and `Uninstall Better MTX.bat` into `BetterMTX-x.y.z/` and zip it.
3. Test from the extracted zip on a scratch game copy (install, start, uninstall).

## Licences and Legal

Better MTX is vetted by thee **MIT License**, for its full print, see `LICENSE`. 
Ultimate ASI Loader: MIT (ThirteenAG). SDL3: zlib.
libsbc: Apache-2.0 (modified). See `release/LICENSES.txt`.

MTX Mototrax's copyright is reserved to Activision and its concerned entities, this project is a fan-made initiative that respects its terms and limitations, and is in no way affiliated to any of the aforementioned entities.
