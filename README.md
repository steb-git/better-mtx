

<h1 align=center>Better MTX for MTX Mototrax PC</h1>


<p align=center><img width="560" alt="Better MTX logo" src="docs/images/logo.png" /></p>

> Made as a *thank-you-offering* to one of the childhood games that defined my early teen years, this is a passion project that I spent my time with for people who wishes to relive that same nostalgia on newer hardware.
>
 
<p align=left>Join the discussion! <a href="https://discord.gg/FN9ebHNBvf">MTX Modding Discord</a></p>

> [!IMPORTANT]
> Recent releases has been false-flagged by a small handful of antivirus vendors, this is a harmless **false-positive** due to the installer's EXE patching mechanism for the 4GB patch (which harmful threat actors tend to abuse).
> I assure you that this file is **safe** as the code is open for you to inspect.
> 
> As of now, I am submitting the releases for a false positive report, which should clear out the false detections.

Better MTX is a fan-made mod that brings **MTX Mototrax** (the 2004 Retail PC release by Beenox, Aspyr) up to speed on today's PCs with several quality-of-life features that further enhances your gameplay experience. All it takes is a simple installation, plug in just about any controller and you're good to go. You'll begin to see the right buttons on screen, feel the bike through your hands with advanced haptics and speakers, play in a proper window, and the menus won't get stretched on a wide screen. There's even a settings menu built right into the game.

It lets you experience the game as if it were on Console, with better controller support (we mean, **COMPLETE support** for DualShock 4, DualSense specific features, and XBOX mappings), and the same fast-paced motocross action that you're after.

Better MTX not just further optimizes the game for modern hardware by adding UI fixes and careful code refactoring, it also brings back certain features which were once **exclusive** to console! 

Optionally, you can provide your own dump of the game for the PSP and the setup will add **5 bonus tracks** (plus all the existing music tracks in better quality), and **32 new racetracks** for you to try out! Along with the **Help** page that were unused in the PC version that auto-adapts depending on your current controller.

A copy of the game is required, as none of its files are included here. The setup program works on the existing installation, backs up every file it changes, and can restore them at any time.

> [!TIP]
> Best paired with the [MTX PRO mod](https://www.moddb.com/mods/mtx-pro-mod-v01/downloads/mtx-pro-v0-1) by Shaalek for the best experience! The [MTX Mototrax Widescreen Fix](https://github.com/alphayellow1/AlphaYellowWidescreenFixes/releases/tag/mtxmototrax) by AlphaYellow now comes included.

## How to install

Installing requires MTX Mototrax for PC, already installed, and takes a couple of minutes.
> [!IMPORTANT]
> To avoid scaling issues, the [MTX Mototrax Widescreen FOV Fix](https://github.com/alphayellow1/AlphaYellowWidescreenFixes/releases/tag/mtxmototrax) is required. It now comes included in the zip, and setup configures it for your screen.

1. **Close the game** if it is running.
2. **Download the zip** from the [latest release](https://github.com/steb-git/better-mtx/releases/latest).
3. **Extract everything** into the MTX Mototrax folder (the one containing `MTX.exe`), and replace files when Windows asks. An existing `winmm.dll` from another ASI mod can stay, as it is the same loader.
4. **Run `BetterMTX-Setup.exe`.** It patches the game, backs up every file it changes, adds a **Better MTX Mototrax** shortcut to the desktop and Start menu, and shows where the settings are saved. When the game is installed in Program Files, Windows asks for permission first; click **Yes**.
5. **Play.** Use the new shortcut, or start `MTX.exe` as usual. The game opens in a window, and borderless and fullscreen modes are under **Options > Better MTX > Display**.

At the end, setup asks whether to add the **PSP extras** (see below). Answering **n** skips them, and setup offers them again whenever it runs.


> [!TIP]
> - Using third-party controller drivers/interpreters such as **DS4Windows** or **Steam Input** can interfere with crucial features from the mod (eg: controller speaker and lightbar support for DualShock 4, HD Rumble and adaptive triggers for DualSense, Impulse triggers for XBOX X|S) and they may refuse to work at all when they're running in the background.
> - Make sure that they're fully unbound and disconnected before playing.


### PSP extras (optional)

MTX Mototrax on the PSP had stuff that the PC port never had, including 5 bonus tracks, better-sounding copies of the other 31, and 32 extra race tracks ("MTX Racing Track"). 

With your own disc image (.iso) of the PSP version (US, ULUS-10138), setup can bring them over:

- Answer **y** at the end of setup and pick the .iso. It takes about a minute.
- Got the disc image later? Run BetterMTX-Setup.exe again, and it asks again. From a command prompt, `BetterMTX-Setup.exe "/psp:D:\path\to\your.iso"` works as well.

<img src="docs/images/setup-psp.png" width="600" alt="Setup after installing: every step done, then the PSP extras question, Add them now? [y/N]"><br>
<sub>The end of setup, asking about the PSP extras</sub>

The 5 songs only the PSP version has:

| Band | Song |
|---|---|
| God Forbid | Better Days (Instrumental) |
| Misfits | 20 Eyes |
| Pennywise | Now I Know |
| The Stooges | Funhouse |
| Thrice | Artist in the Ambulance |


The PSP soundtrack then plays in place of the PC's, and the tracks show up under **Exhibition > MTX Racing Track**. None of it ships with Better MTX, and nothing is downloaded: it all comes from your disc image. The songs are converted into Better MTX's own song files, which only the game plays, so it's not a music rip either. Uninstalling removes the extras along with everything else.

### Updating

Updating follows the same steps. Existing backups and settings are kept as they are.

Installs of MTX Enhanced (this mod's former name) update the same way. Setup removes the old `MTXEnhanced.asi`, since the two can't run together, and carries the settings over. The old `MTXEnhanced-Setup.exe` and `Uninstall MTX Enhanced.bat` can be deleted afterwards.

### Uninstalling

`Uninstall Better MTX.bat` in the game folder removes the mod and its shortcuts, and restores the original game files, controller settings included. It leaves `winmm.dll` in place, since other mods may use it.

### Reporting a problem

Reports with `BetterMTX.log` attached are much easier to track down. The log is saved next to `BetterMTX.ini`. The `README.txt` in the zip has more details.

## What's in it

<table>
<tr><th>What</th><th>What it does</th></tr>

<tr><td><b>Display</b></td><td>
<ul>
<li>Renders at the screen's resolution with a wider field of view, through AlphaYellow's widescreen fix (included)</li>
<li>Windowed, borderless and fullscreen modes, switchable while playing</li>
<li>The window can be resized, minimized and maximized, with size presets from 720p to 2160p</li>
<li>On wide screens, the menus, HUD, text and videos keep their original 4:3 proportions instead of stretching</li>
<li>Separate brightness sliders for the 3D world and for the menus and HUD</li>
<li>Smooth, tear-free frame pacing at a steady 60 fps in every window mode</li>
<li>An option to skip the logo and intro movies and go straight to the menus</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/menu-before.jpg" width="320" alt="Original main menu, stretched to the wide screen"><br><sub>Before: stretched to fit</sub></td>
<td align=center><img src="docs/images/menu-after.jpg" width="320" alt="Better MTX main menu, kept 4:3"><br><sub>After: the original 4:3 proportions</sub></td></tr>
</table>
<img src="docs/images/race.jpg" width="480" alt="Racing in Minneapolis Supercross: lap counter, position, timer and speedometer in the screen corners"><br>
<sub>Mid-race on a wide screen, with the HUD in the corners</sub><br><br>
<img src="docs/images/display-options.jpg" width="480" alt="Display page: window mode, button icons, stretch UI, brightness, Discord status"><br>
<sub>The Display page, which holds these settings</sub>
</td></tr>

<tr><td><b>Settings in the game</b></td><td>
<ul>
<li>All settings are under <b>Options &gt; Better MTX</b> and save when leaving a page</li>
<li>Separate pages for Display, Controls, Vibration, Xbox controller, DualShock 4 and DualSense</li>
<li>No config file editing required, though <code>BetterMTX.ini</code> is still there for manual changes</li>
</ul>
<img src="docs/images/settings-menu.jpg" width="480" alt="The Options > Better MTX menu">
</td></tr>

<tr><td><b>Controllers</b></td><td>
<ul>
<li>Xbox, DualShock 4, DualSense, Switch Pro and most other controllers work without extra tools</li>
<li>RT accelerates and LT brakes by default, with the original Xbox and PS2 layouts available as alternatives</li>
<li>The triggers are fully analog: a light pull gives gentle throttle or light braking, and the full effect comes as you squeeze them all the way</li>
<li>Menus can be navigated with the d-pad or the sticks</li>
<li>A controller disconnecting mid-race pauses the game until it reconnects, or the keyboard can take over</li>
<li>The pause menu's Help page shows the controls for the connected controller</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/pause-help.jpg" width="320" alt="Pause menu help page with the Xbox controller layout"><br><sub>Help with an Xbox controller</sub></td>
<td align=center><img src="docs/images/pause-help-ps.jpg" width="320" alt="Pause menu help page with the PlayStation controller layout"><br><sub>Help with a PlayStation controller</sub></td></tr>
</table>
</td></tr>

<tr><td><b>Button icons</b></td><td>
<ul>
<li>On-screen prompts show controller buttons instead of keyboard keys</li>
<li>PlayStation controllers get PlayStation icons; all other controllers get Xbox icons</li>
<li>The icons switch immediately when a different controller is used, and switch to keyboard keys as soon as a key is pressed</li>
<li>Trick combos in the Trick Book show the matching buttons too</li>
</ul>
<table>
<tr><td><sub>Original</sub></td><td><img src="docs/images/icons-before.jpg" width="400" alt="Original prompt: ENT accept"></td></tr>
<tr><td><sub>Xbox</sub></td><td><img src="docs/images/icons-after.jpg" width="540" alt="Better MTX with an Xbox controller (Trick Book): trick combo left, Y, X; B back, A play, right stick rotate"></td></tr>
<tr><td><sub>PlayStation</sub></td><td><img src="docs/images/icons-ps.jpg" width="540" alt="Better MTX with a PlayStation controller (Trick Book): trick combo left, Triangle, Square; Circle back, Cross play, L2/R2 rotate"></td></tr>
<tr><td><sub>Keyboard</sub></td><td><img src="docs/images/icons-keyboard.jpg" width="540" alt="Better MTX on the keyboard (Trick Book): trick combo left, S, E; ESC back, ENT play, - and = rotate"></td></tr>
</table>
</td></tr>

<tr><td><b>Vibration</b></td><td>
<ul>
<li>Tuned separately for each type of controller</li>
<li>Xbox One and Series controllers carry the engine through RT, the brakes through LT, and bumps and landings through both triggers</li>
<li>Controllers without trigger motors get the same feedback through the main rumble motors</li>
<li>The DualShock 4 adds a light engine buzz</li>
<li>The DualSense's adaptive triggers add resistance and vibration while riding (and go slack when paused or in menus), and over Bluetooth its HD haptics play the engine, the ground and every landing</li>
</ul>
<img src="docs/images/vibration.jpg" width="480" alt="Vibration page: game rumble, engine buzz, idle buzz, ground rumble, brake feel">
</td></tr>

<tr><td><b>DualShock 4</b></td><td>
<ul>
<li>The lightbar glows yellow or matches the colour of the bike's brand</li>
<li>Over Bluetooth, the announcer, menu sounds and engine play through the controller's speaker</li>
</ul>
<img src="docs/images/dualshock4.jpg" width="480" alt="DualShock 4 page: lightbar, colour, bike colour, speaker settings">
</td></tr>

<tr><td><b>DualSense</b></td><td>
<ul>
<li>Over Bluetooth, HD haptics replace plain rumble: the engine's beat follows the revs, each grip feels its own wheel, and landings and crashes hit hard</li>
<li>The announcer, menu sounds and engine play through the controller's speaker, like on the DualShock 4</li>
<li>The gas trigger has a light step before full throttle and buzzes with the engine</li>
</ul>
</td></tr>

<tr><td><b>Feel the track</b></td><td>
<ul>
<li>The mod follows the bike's speed, airtime and the surface under each wheel</li>
<li>Bumps, slides and hard landings come through the controller as vibration</li>
</ul>
<img src="docs/images/terrain.jpg" width="480" alt="A wheelie on a dirt track">
</td></tr>

<tr><td><b>Discord</b></td><td>
<ul>
<li>Discord shows the current mode, track, race position and lap</li>
<li>The status can be turned off on the Display page</li>
</ul>
<img src="docs/images/discord.png" width="400" alt="Discord activity: MTX Mototrax, Minneapolis Supercross, exhibition race, 5th of 8, lap 1/3, paused">
</td></tr>

<tr><td><b>PSP extras</b></td><td>
<ul>
<li>Optional, from your own PSP disc image: the PSP soundtrack (5 extra songs, plus clearer copies of the other 31)</li>
<li>32 extra race tracks under Exhibition &gt; MTX Racing Track</li>
<li>Can be added during setup or any time later</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/psp-tracks.jpg" width="320" alt="The MTX Racing Track menu listing the PSP's tracks: Attica, Bakersfield, Belleville, Bellmead and more"><br><sub>The PSP's 32 tracks, under Exhibition</sub></td>
<td align=center><img src="docs/images/psp-playlist.jpg" width="320" alt="The Playlist with the PSP soundtrack, from Fear to The Stooges"><br><sub>The PSP soundtrack in the Playlist</sub></td></tr>
</table>
</td></tr>

<tr><td><b>Under the hood</b></td><td>
<ul>
<li>A 4 GB memory patch makes out-of-memory crashes less likely</li>
<li>A bigger buffer for the game's script text fixes random crashes and freezes</li>
<li>Quit always closes the game completely, and only one copy of the game runs at a time</li>
<li>Brighter, more readable menu colours</li>
<li>Every patch is verified before it is applied, and the uninstaller reverts all of them</li>
</ul>
</td></tr>
</table>

## For developers

<P><i>Highly-technical terms ahead, you have been warned.</i></P>

<details>
<summary><b>How it works, building and testing</b> (click to expand)</summary>

This section covers how the mod works and how to build it.

Under the hood, Better MTX is two things: an ASI plugin (`BetterMTX.asi`, which Ultimate ASI Loader loads through `winmm.dll`) and a setup program that patches the player's own game files. MTX Mototrax itself runs on Neversoft's THUG engine, ported to PC by Aspyr and Beenox.

<p align=center><img src="docs/images/how-it-works.png" width="900" alt="How it works: 1. Setup patches MTX.exe and qb.pre once, keeping backups. 2. When the game executes, MTX.exe loads winmm.dll, which loads BetterMTX.asi. 3. Inside the plugin: controls go from your controller through SDL3 and a virtual pad into the game; the screen is handled through Direct3D hooks; vibration comes from the bike physics and engine; menus are added through new script functions."></p>

Some internal names still use `MTXE` or `mtxe` (script functions, menu scripts, `*.mtxe-backup` files, the virtual controller IDs). They are kept on purpose, since existing installs and their backups depend on them.

### What's where

```
plugin/            CMake project (Visual Studio 18 2026, Win32)
  src/             the ASI plugin
    main.cpp         entry, settings folder, init order
    names.h          the project's name and file names (and the old ones, for upgrades)
    config.*         BetterMTX.ini (version 9), shared with setup
    pads.*           SDL3 thread: controllers, virtual pads, haptic inputs
    haptics.*        vibration model per controller kind
    dinput_wrap.*    DirectInput8 wrapper presenting virtual pads to the game
    patches.*        game patches: pad packet, button prompts, CFunction registration
    terrain.*        bike physics probe hook (0x4C3676)
    throttle.*       analog gas and brake: scales the bike's drive and brake torque (0x4C363E)
    perf.*           precise frame limiter and frame pacing stats
    keys.*           keyboard state from the game window's messages (no per-frame polling)
    intro.*          Skip Intro: the startup movies (0x4F137B)
    psp_music.*      PSP extras: plays the imported songs in place of the game's Bink music
    test.*           background test mode (hidden window, no sound; plugin/test/bgtest.ps1)
    brightness.*     brightness sliders, UI vertex colour, world pass, 4:3 UI on wide screens
    display.*        window mode: D3D9 CreateDevice/Reset wrap, ShowWindow/cursor fixes
    settings_menu.*  Options > Better MTX pages
    discord.*        Discord rich presence
    audio_hook.*     DirectSound hooks, engine telemetry (revs)
    ds4_speaker.*    DualShock 4 Bluetooth audio (SBC via libsbc) and lightbar
    ds5_haptics.*    DualSense Bluetooth HD haptics and speaker (Opus)
    unplug.*         controller disconnect warning
    watchdog.*       hang detection (writes a minidump next to the log)
  setup/setup.cpp  BetterMTX-Setup.exe: LAA patch, qb.pre patch, settings, shortcuts, uninstall
  setup/psp_import.h  PSP extras: reads the disc image, converts the songs (Opus), copies the tracks
  test/            harness (loads the ASI outside the game), speaker/LED/Xbox trigger tests
tools/             Python RE tools: mtxre.py (dis/xref/find/str), qbdis.py, thpre.py (.pre archives),
                   menu_settings.py / menu_sliders.py / psp_layer.py (generate the setup's qb blocks), ...
third_party/       libsbc (Apache-2.0, with a local change: see VENDORED.txt), Opus (BSD-3-Clause),
                   at3_standalone (FFmpeg's ATRAC3plus decoder via PPSSPP, LGPL-2.1: BetterMTX-at3.dll)
docs/              design notes and the screenshots on this page
release/           README.txt, LICENSES.txt and the uninstall .bat that go in the zip
```

### Building it

Building requires Visual Studio 2026 with C++, CMake 3.20 or newer, and SDL3 3.4.22 for Visual C++ (`SDL3-devel-3.4.22-VC.zip` from the [SDL releases](https://github.com/libsdl-org/SDL/releases)). SDL3 is unzipped into `deps/`, giving `deps/SDL3-3.4.22/include` and `deps/SDL3-3.4.22/lib/x86`. The build commands are:

```
cmake -S plugin -B plugin/build -G "Visual Studio 18 2026" -A Win32
cmake --build plugin/build --config Release
```

All outputs go to `plugin/build/Release`. Besides `BetterMTX` (the plugin), `setup` (BetterMTX-Setup.exe) and `at3dec` (BetterMTX-at3.dll, the decoder setup uses for the PSP songs), the build includes a few test tools: `harness`, `speaker_test`, `ds5_haptics_test`, `led_test`, `xbox_test`, `padlist`, `sbctest`, `sbcbisect` and `songcheck` (decodes a PSP extras song file to WAV).

Experimental targets can go in `plugin/local.cmake`, which is included automatically when present and ignored by git, so the main build stays untouched.

Changes to the menus the mod adds need the setup headers regenerated with Python 3 (`python tools/menu_sliders.py --header plugin/setup/menu_block.h`, `python tools/menu_settings.py --header plugin/setup/settings_block.h` and `python tools/psp_layer.py --header plugin/setup/psp_block.h`), and the expected qb.pre hashes in `setup.cpp` updated. Setup prints the hash it found when they don't match, so they never need working out by hand.

### Testing it

- **`harness.exe <full path of the asi> <seconds>`** loads the plugin the same way the game does and runs its controller side. It writes `BetterMTX.log` next to the ASI, which makes it a quick check of settings and controllers without starting the game.
- **`xbox_test.exe live`** vibrates the triggers as they are pulled, while the sticks drive the grip motors. Its window needs to stay in front.
- **`speaker_test.exe`, `led_test.exe` and `padlist.exe`** test the DualShock 4 speaker and lightbar, and list the controllers Windows can see. **`ds5_haptics_test.exe`** plays a test sound through a DualSense's speaker over Bluetooth.
- **Setup** is tested with `BetterMTX-Setup.exe install|uninstall <folder> /quiet /noreg` on a scratch copy of the game (`MTX.exe`, `data/pre/qb.pre` and `winmm.dll`), comparing file hashes before and after.
- **`plugin/test/bgtest.ps1`** runs the game in a hidden, silent window in the background (no focus, no sound, nothing on screen) for a set time and writes `BetterMTX-test.log`, with frame pacing stats every 10 seconds.
- **In the game,** `BetterMTX.log` lists which hooks went in (`n/n`), what each controller supports, engine revs and terrain samples, plus the average trigger output every 10 seconds.

### How the patches stay safe

Every patch checks the original bytes before changing anything. When they don't match, it leaves that spot alone and notes it in the log, so other versions of the game still start normally. Call sites are redirected with `E8 rel32`, and new script functions get added by wrapping the game's CFunction registration call (0x4FE93D). Setup checks game files by SHA-256 and keeps the originals as `*.mtxe-backup`.

### Making a release

1. Bump the version in `plugin/CMakeLists.txt` (`project(... VERSION x.y.z)`) and `kVersion` in `setup.cpp`, then build.
2. Put `BetterMTX.asi`, `BetterMTX-Setup.exe`, `BetterMTX-at3.dll`, `SDL3.dll`, `winmm.dll` (Ultimate ASI Loader), `MTXMototraxWidescreenFix.asi` (AlphaYellow's release `mtxmototrax`), `README.txt`, `LICENSES.txt` and `Uninstall Better MTX.bat` in a `BetterMTX-x.y.z/` folder and zip it up.
3. Test the zip on a scratch copy of the game: install it, play for a while, then uninstall.

</details>

## Credits

- **AlphaYellow** for the [MTX Mototrax Widescreen Fix](https://github.com/alphayellow1/AlphaYellowWidescreenFixes), included in the zip
- **ThirteenAG** for the [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
- **[SDL](https://libsdl.org)** for controller support _(thank god for whoever invented the SDL driver suite. i love you so much.)_
- **[libsbc](https://github.com/google/libsbc)** and **[Opus](https://opus-codec.org)** for the DualShock 4 and DualSense speaker audio
- **[SAxense](https://github.com/egormanga/SAxense)** by egormanga and **[dualsense-tester](https://github.com/daidr/dualsense-tester)** by Xuezhou Dai, whose notes on the DualSense haptics and speaker reports made those features possible
- **[DS4AudioStreamer](https://github.com/asimonf/DS4AudioStreamer)** by Alberto Simon and **[Playing sound on DualShock4 from a computer](https://habr.com/ru/articles/302356/)** by a1ien_n3t on Habr, which showed how the DualShock 4 takes sound over Bluetooth
- **[FFmpeg](https://ffmpeg.org)**'s ATRAC3plus decoder, as extracted by **[PPSSPP](https://github.com/hrydgard/ppsspp)** (at3_standalone), which reads the songs on the PSP disc image
- **Shaalek** for the [MTX PRO mod](https://www.moddb.com/mods/mtx-pro-mod-v01/downloads/mtx-pro-v0-1)

## Licenses and Legal

Better MTX is vetted by the **MIT License**, for its full print, see `LICENSE`. 

Ultimate ASI Loader: MIT (ThirteenAG). SDL3: zlib.

libsbc: Apache-2.0 (modified). Opus: BSD-3-Clause. ATRAC3plus decoder (`BetterMTX-at3.dll`): LGPL-2.1, source in `third_party/at3_standalone`. 

MTX Mototrax Widescreen Fix: MIT (AlphaYellow), with inipp, spdlog and Zydis (MIT) and safetyhook (BSL-1.0). See `release/LICENSES.txt`.

MTX Mototrax's copyright is reserved to Activision and its concerned entities, this project is a fan-made initiative that respects its terms and limitations, and is in no way affiliated to any of the aforementioned entities.
