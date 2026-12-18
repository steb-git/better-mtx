<h1 align=center>Better MTX for MTX Mototrax PC</h1>

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/d20e91b8-8e8c-4fd1-a694-444d7cd85144" />



> Made as a *thank-you-offering* to one of the childhood games that defined my early teen years, this is a passion project that I spent my time with for people who wishes to relive that same nostalgia on newer hardware.
> 

Better MTX is a fan-made mod that brings **MTX Mototrax** (the 2004 Retail PC release by Aspyr) up to speed on today's PCs. Plug in just about any controller and you're good to go. You'll see the right buttons on screen, feel the bike through your hands, play in a proper window, and the menus won't get stretched on a wide screen. There's even a settings menu built right into the game.

You'll need your own copy of the game, since nothing from it is included here. The setup program works on the copy you already have, backs up everything it changes, and can put it all back whenever you like.

## How to install

All you need is MTX Mototrax for PC, already installed, and a couple of minutes.

1. **Close the game** if it's open.
2. **Download the zip** from the [latest release](https://github.com/steb-git/better-mtx/releases/latest).
3. **Extract everything** into your MTX Mototrax folder (the one with `MTX.exe` in it). If Windows asks whether to replace files, say yes. If you already use the widescreen fix or another ASI mod, keep your existing `winmm.dll`. It's the same loader.
4. **Run `BetterMTX-Setup.exe`.** It patches your copy of the game and backs up everything it changes, then tells you where your settings are saved. If the game lives in Program Files, Windows will ask for permission, so click **Yes**.
5. **Play!** Start `MTX.exe` the way you always do. It opens in a window, and if you'd rather go borderless or fullscreen, head to **Options > Better MTX > Display**.


> [!TIP]
> - Using third-party controller drivers/interpreters such as **DS4Windows** or **Steam Input** can interfere with crucial features from the mod (eg: controller speaker and lightbar support for DualShock 4, HD Rumble and adaptive triggers for DualSense, Impulse triggers for XBOX X|S) and they may refuse to work at all when they're running in the background.
> - **Xbox trigger vibration** kicks in once you've pressed any button, and it only works while the game window is in front, due to technical constraints.>
> - A dedicated **Help** section in the pause menu has been re-added to get yourself familiarized with some of the platform-specific controls. (Initially was unused code from the console version, I was able to bring it back.)


### Updating

Just go through the same steps again. Your backups and settings stay exactly as they were.

Updating from MTX Enhanced (this mod's old name) works the same way. Setup removes the old `MTXEnhanced.asi`, since the two shouldn't run together, and carries your settings over. You can then delete the old `MTXEnhanced-Setup.exe` and `Uninstall MTX Enhanced.bat`.

### Uninstalling

Double-click `Uninstall Better MTX.bat` in the game folder. It puts the game back the way it was, controller settings included, and removes the mod. It leaves `winmm.dll` behind in case another mod needs it.

### Reporting a problem

Grab `BetterMTX.log` (you'll find it next to `BetterMTX.ini`) and attach it when you report the problem. It makes things a lot easier to track down. The `README.txt` in the zip has more details too.

## What's in it

<table>
<tr><th>What</th><th>What it does for you</th></tr>

<tr><td><b>Display</b></td><td>
<ul>
<li>Play in a window, borderless, or good old fullscreen. Up to you!</li>
<li>On a wide screen, the menus, HUD and text keep their original 4:3 shape instead of being stretched out</li>
<li>Two brightness sliders: one for the world, one for the menus and HUD</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/menu-before.jpg" width="320" alt="Original main menu, stretched to the wide screen"><br><sub>Before: stretched to fit</sub></td>
<td align=center><img src="docs/images/menu-after.jpg" width="320" alt="Better MTX main menu, kept 4:3"><br><sub>After: just like it was meant to look</sub></td></tr>
</table>
<img src="docs/images/race.jpg" width="480" alt="Racing in Minneapolis Supercross: lap counter, position, timer and speedometer in the screen corners"><br>
<sub>Mid-race on a wide screen, with the HUD tucked into the corners</sub><br><br>
<img src="docs/images/display-options.jpg" width="480" alt="Display page: window mode, button icons, stretch UI, brightness, Discord status"><br>
<sub>The Display page, where all of this lives</sub>
</td></tr>

<tr><td><b>Settings in the game</b></td><td>
<ul>
<li>You'll find everything under <b>Options &gt; Better MTX</b>, and changes save as soon as you leave a page</li>
<li>There's a page each for Display, Controls, Vibration, Xbox controller, DualShock 4 and DualSense</li>
<li>No digging through config files needed (they're still there if that's your thing)</li>
</ul>
<img src="docs/images/settings-menu.jpg" width="480" alt="The Options > Better MTX menu">
</td></tr>

<tr><td><b>Controllers</b></td><td>
<ul>
<li>Xbox, DualShock 4, DualSense, Switch Pro and most other controllers just work, no extra tools needed</li>
<li>RT is gas and LT is brake out of the box, or you can switch to the original Xbox or PS2 layouts</li>
<li>Use the d-pad or the sticks to get around the menus</li>
<li>If your controller disconnects mid-race, the game pauses until you reconnect it, or you can carry on with the keyboard</li>
<li>The pause menu has a Help page showing the controls for your controller</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/pause-help.jpg" width="320" alt="Pause menu help page with the Xbox controller layout"><br><sub>Help with an Xbox controller</sub></td>
<td align=center><img src="docs/images/pause-help-ps.jpg" width="320" alt="Pause menu help page with the PlayStation controller layout"><br><sub>Help with a PlayStation controller</sub></td></tr>
</table>
</td></tr>

<tr><td><b>Button icons</b></td><td>
<ul>
<li>No more keyboard keys on screen. The game shows the buttons on your controller</li>
<li>Plug in a PlayStation controller and you get PlayStation icons; anything else gets Xbox icons</li>
<li>Pick up a different controller and the icons switch right away</li>
<li>Even the trick combos in the Trick Book show the right buttons</li>
</ul>
<table>
<tr><td><sub>Original</sub></td><td><img src="docs/images/icons-before.jpg" width="400" alt="Original prompt: ENT accept"></td></tr>
<tr><td><sub>Xbox</sub></td><td><img src="docs/images/icons-after.jpg" width="540" alt="Better MTX with an Xbox controller (Trick Book): trick combo left, Y, X; B back, A play, right stick rotate"></td></tr>
<tr><td><sub>PlayStation</sub></td><td><img src="docs/images/icons-ps.jpg" width="540" alt="Better MTX with a PlayStation controller (Trick Book): trick combo left, Triangle, Square; Circle back, Cross play, L2/R2 rotate"></td></tr>
</table>
<img src="docs/images/trickbook-ps.jpg" width="480" alt="Trick Book on a PlayStation controller: Can Can Lander is left, Triangle, Square"><br>
<sub>The Trick Book with a PlayStation controller. Can Can Lander is ←, △, □</sub>
</td></tr>

<tr><td><b>Vibration</b></td><td>
<ul>
<li>Tuned for each type of controller, so it feels right whatever you're holding</li>
<li>On Xbox One and Series controllers, you feel the engine in RT, the brakes in LT, and every bump and landing right in the triggers</li>
<li>Controllers without trigger motors get the same feedback through the main rumble</li>
<li>The DualShock 4 adds a light engine buzz</li>
<li>The DualSense's adaptive triggers push back and vibrate as you ride</li>
</ul>
<img src="docs/images/vibration.jpg" width="480" alt="Vibration page: game rumble, engine buzz, idle buzz, ground rumble, brake feel">
</td></tr>

<tr><td><b>DualShock 4</b></td><td>
<ul>
<li>The lightbar glows yellow, or matches the colour of your bike's brand</li>
<li>Over Bluetooth, the announcer, menu sounds and your engine play through the controller's speaker</li>
</ul>
<img src="docs/images/dualshock4.jpg" width="480" alt="DualShock 4 page: lightbar, colour, bike colour, speaker settings">
</td></tr>

<tr><td><b>Feel the track</b></td><td>
<ul>
<li>The mod keeps an eye on your bike the whole time: how fast you're going, how long you're in the air, and what's under each wheel</li>
<li>So bumps, slides and hard landings all come through your controller</li>
</ul>
<img src="docs/images/terrain.jpg" width="480" alt="A wheelie on a dirt track">
</td></tr>

<tr><td><b>Discord</b></td><td>
<ul>
<li>Your friends can see what you're up to on Discord: the mode, the track, even your place and lap</li>
<li>You can turn it off on the Display page</li>
</ul>
<img src="docs/images/discord.png" width="400" alt="Discord activity: MTX Mototrax, Minneapolis Supercross, exhibition race, 5th of 8, lap 1/3, paused">
</td></tr>

<tr><td><b>Under the hood</b></td><td>
<ul>
<li>A 4 GB memory patch, so the game is less likely to run out of memory and crash</li>
<li>Brighter menu colours that are easier to read</li>
<li>Every change is double-checked before it's made, and the uninstaller can undo all of it</li>
</ul>
</td></tr>
</table>

## For developers

<P><i>Highly-technical terms ahead.</i></P>

This section covers how the mod works and how to build it yourself.

Under the hood, Better MTX is two things: an ASI plugin (`BetterMTX.asi`, which Ultimate ASI Loader loads through `winmm.dll`) and a setup program that patches the player's own game files. MTX Mototrax itself runs on Neversoft's THUG engine, ported to PC by Aspyr and Beenox.

<p align=center><img src="docs/images/how-it-works.png" width="900" alt="How it works: 1. Setup patches MTX.exe and qb.pre once, keeping backups. 2. When the game executes, MTX.exe loads winmm.dll, which loads BetterMTX.asi. 3. Inside the plugin: controls go from your controller through SDL3 and a virtual pad into the game; the screen is handled through Direct3D hooks; vibration comes from the bike physics and engine; menus are added through new script functions."></p>

You'll spot a few internal names that still say `MTXE` or `mtxe` (script functions, menu scripts, `*.mtxe-backup` files, the virtual controller IDs). That's on purpose: existing installs and their backups rely on those names, so they're staying put.

### What's where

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
docs/              design notes and the screenshots on this page
release/           README.txt, LICENSES.txt and the uninstall .bat that go in the zip
```

### Building it

You'll need Visual Studio 2026 with C++, CMake 3.20 or newer, and SDL3 3.4.22 for Visual C++ (`SDL3-devel-3.4.22-VC.zip` from the [SDL releases](https://github.com/libsdl-org/SDL/releases)). Unzip SDL3 into `deps/` so you end up with `deps/SDL3-3.4.22/include` and `deps/SDL3-3.4.22/lib/x86`, then run:

```
cmake -S plugin -B plugin/build -G "Visual Studio 18 2026" -A Win32
cmake --build plugin/build --config Release
```

Everything ends up in `plugin/build/Release`. Besides `BetterMTX` (the plugin) and `setup` (BetterMTX-Setup.exe), there are a few test tools: `harness`, `speaker_test`, `led_test`, `xbox_test`, `padlist`, `sbctest` and `sbcbisect`.

To experiment without touching the main build, put your extra targets in `plugin/local.cmake`. It's picked up automatically when it exists, and git ignores it.

If you change the menus the mod adds, regenerate the setup headers with Python 3 (`python tools/menu_sliders.py --header plugin/setup/menu_block.h` and `python tools/menu_settings.py --header plugin/setup/settings_block.h`), then update the expected qb.pre hashes in `setup.cpp`. Don't worry about working them out by hand: Setup prints the hash it got when they don't match.

### Testing it

- **`harness.exe <full path of the asi> <seconds>`** loads the plugin the same way the game does and runs the controller side of things. It writes `BetterMTX.log` next to the ASI, so it's a quick way to check settings and controllers without starting the game.
- **`xbox_test.exe live`** lets you feel the triggers vibrate as you pull them, while the sticks drive the grip motors. Keep its window in front.
- **`speaker_test.exe`, `led_test.exe` and `padlist.exe`** test the DualShock 4 speaker and lightbar, and list the controllers Windows can see.
- **Setup:** run `BetterMTX-Setup.exe install|uninstall <folder> /quiet /noreg` on a scratch copy of the game (`MTX.exe`, `data/pre/qb.pre` and `winmm.dll`), then compare file hashes before and after.
- **In the game,** `BetterMTX.log` tells you which hooks went in (`n/n`), what each controller can do, engine revs and terrain samples, plus the average trigger output every 10 seconds.

### How the patches stay safe

Before changing anything, every patch checks that the original bytes are what it expects. If they aren't, it leaves that spot alone and notes it in the log, so other versions of the game still start fine. Call sites are redirected with `E8 rel32`, and new script functions get added by wrapping the game's CFunction registration call (0x4FE93D). Setup checks game files by SHA-256 and keeps the originals as `*.mtxe-backup`.

### Making a release

1. Bump the version in `plugin/CMakeLists.txt` (`project(... VERSION x.y.z)`) and `kVersion` in `setup.cpp`, then build.
2. Put `BetterMTX.asi`, `BetterMTX-Setup.exe`, `SDL3.dll`, `winmm.dll` (Ultimate ASI Loader), `README.txt`, `LICENSES.txt` and `Uninstall Better MTX.bat` in a `BetterMTX-x.y.z/` folder and zip it up.
3. Give the zip a real test on a scratch copy of the game: install it, play for a bit, then uninstall.

## Licences and Legal

Better MTX is vetted by the **MIT License**, for its full print, see `LICENSE`. 
Ultimate ASI Loader: MIT (ThirteenAG). SDL3: zlib.
libsbc: Apache-2.0 (modified). See `release/LICENSES.txt`.

MTX Mototrax's copyright is reserved to Activision and its concerned entities, this project is a fan-made initiative that respects its terms and limitations, and is in no way affiliated to any of the aforementioned entities.
