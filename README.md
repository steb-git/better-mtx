<h1 align=center>Better MTX for MTX Mototrax PC</h1>

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/d20e91b8-8e8c-4fd1-a694-444d7cd85144" />



> Made as a *thank-you-offering* to one of the childhood games that defined my early teen years, this is a passion project that I spent my time with for people who wishes to relive that same nostalgia on newer hardware.
> 

So what is it? Better MTX is a fan-made mod that brings **MTX Mototrax** (the 2004 PC release) up to speed on today's PCs. Plug in just about any controller and you're good to go. You'll see the right buttons on screen, feel the bike through your hands, play in a proper window, and the menus won't get stretched on a wide screen. There's even a settings menu built right into the game.

You'll need your own copy of the game, since nothing from it is included here. The setup program works on the copy you already have, backs up everything it changes, and can put it all back whenever you like.

Played with **MTX Enhanced** before? That was this mod's old name. Install Better MTX on top of it and your settings come along for the ride.

## How to install

**What you need:** MTX Mototrax for PC, installed, and about two minutes.

1. **Close the game** if it's running.
2. **Grab the zip** from the [latest release](https://github.com/steb-git/better-mtx/releases/latest)
   (`BetterMTX-x.y.z.zip`).
3. **Extract everything** into your MTX Mototrax folder, the one with `MTX.exe` in it.
   If Windows asks about replacing files, go ahead and replace them.
   Already using the widescreen fix or another ASI mod? You'll already have a `winmm.dll`. Keeping yours is
   totally fine, since it's the same loader.
4. **Double-click `BetterMTX-Setup.exe`.** It patches your copy of the game (4 GB memory patch, brighter menus,
   brightness sliders, the Better MTX settings page) and keeps backups of everything it touches. It also tells you
   where your settings file lives. If the game is in Program Files, Windows will ask for permission: click **Yes**.
5. **Play!** Start `MTX.exe` like you always do. It opens in a window by default. You can switch to borderless or
   fullscreen in **Options > Better MTX > Display**.

**A couple of tips**

- If you use **DS4Windows, DSX or Steam Input**, turn them off for this game. They hide your real controller, so
  you'd lose the PlayStation icons, the lightbar, the speaker and the trigger vibration.
- **Xbox impulse triggers** wake up after you press any button once, and they only run while the game window is
  in front. That's a Windows thing.
- Want the **controls at a glance**? Pause the game and pick **Help**.

**Updating** (including from MTX Enhanced): just do the same steps again. Setup keeps your original backups and
all of your settings. Coming from MTX Enhanced, it also removes the old `MTXEnhanced.asi` so the two never load
together. You can delete the old `MTXEnhanced-Setup.exe` and `Uninstall MTX Enhanced.bat` afterwards.

**Uninstalling:** double-click `Uninstall Better MTX.bat` in the game folder. It puts `MTX.exe`, the game's scripts
and your old controller settings back, and removes the mod. It leaves `winmm.dll` alone in case another mod needs it.

**Something not right?** Open `BetterMTX.log` (it sits next to `BetterMTX.ini`) and attach it when you report the
problem. There's more detail in the `README.txt` that comes in the zip.

## What you get

<table>
<tr><th>Area</th><th>What it does</th></tr>

<tr><td><b>Display</b></td><td>
<ul>
<li>Play in a window, borderless, or the original fullscreen: your call</li>
<li>On a wide screen, menus, HUD and text keep their proper 4:3 shape instead of getting stretched</li>
<li>Separate brightness sliders for the game world and for the menus and HUD</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/menu-before.jpg" width="320" alt="Original main menu, stretched to the wide screen"><br><sub>Before: everything stretched</sub></td>
<td align=center><img src="docs/images/menu-after.jpg" width="320" alt="Better MTX main menu, kept 4:3"><br><sub>After: back to its real shape</sub></td></tr>
</table>
<img src="docs/images/race.jpg" width="480" alt="Racing in Minneapolis Supercross: lap counter, position, timer and speedometer in the screen corners"><br>
<sub>Mid-race on a wide screen: the HUD keeps its shape and sits in the corners</sub><br><br>
<img src="docs/images/display-options.jpg" width="480" alt="Display page: window mode, button icons, stretch UI, brightness, Discord status"><br>
<sub>The Display page</sub>
</td></tr>

<tr><td><b>Settings in the game</b></td><td>
<ul>
<li>Everything lives under <b>Options &gt; Better MTX</b>, and it saves the moment you leave a page</li>
<li>Pages for Display, Controls, Vibration, Xbox controller, DualShock 4 and DualSense</li>
<li>No need to dig through config files (though they're there if you want them)</li>
</ul>
<img src="docs/images/settings-menu.jpg" width="480" alt="The Options > Better MTX menu">
</td></tr>

<tr><td><b>Controllers</b></td><td>
<ul>
<li>Xbox, DualShock 4, DualSense, Switch Pro and most other controllers work straight away</li>
<li>Gas on RT and brake on LT by default, or go back to the original Xbox or PS2 layouts</li>
<li>The d-pad and sticks work in menus too</li>
<li>Controller died mid-race? The game pauses and waits until you reconnect (or carry on with the keyboard)</li>
<li>Forgot the controls? The pause menu has a Help page for your controller</li>
</ul>
<table>
<tr><td align=center><img src="docs/images/pause-help.jpg" width="320" alt="Pause menu help page with the Xbox controller layout"><br><sub>Help with an Xbox controller</sub></td>
<td align=center><img src="docs/images/pause-help-ps.jpg" width="320" alt="Pause menu help page with the PlayStation controller layout"><br><sub>Help with a PlayStation controller</sub></td></tr>
</table>
</td></tr>

<tr><td><b>Button icons</b></td><td>
<ul>
<li>The game shows your controller's buttons instead of keyboard keys</li>
<li>PlayStation icons when a Sony controller is plugged in, Xbox icons for everything else</li>
<li>Switches as soon as you pick up the other controller</li>
<li>Trick combos in the Trick Book use the right buttons too</li>
</ul>
<table>
<tr><td><sub>Original</sub></td><td><img src="docs/images/icons-before.jpg" width="400" alt="Original prompt: ENT accept"></td></tr>
<tr><td><sub>Xbox</sub></td><td><img src="docs/images/icons-after.jpg" width="540" alt="Better MTX with an Xbox controller (Trick Book): trick combo left, Y, X; B back, A play, right stick rotate"></td></tr>
<tr><td><sub>PlayStation</sub></td><td><img src="docs/images/icons-ps.jpg" width="540" alt="Better MTX with a PlayStation controller (Trick Book): trick combo left, Triangle, Square; Circle back, Cross play, L2/R2 rotate"></td></tr>
</table>
<img src="docs/images/trickbook-ps.jpg" width="480" alt="Trick Book on a PlayStation controller: Can Can Lander is left, Triangle, Square"><br>
<sub>The Trick Book on a PlayStation controller: Can Can Lander is ←, △, □</sub>
</td></tr>

<tr><td><b>Vibration</b></td><td>
<ul>
<li>Tuned for each kind of controller, so it feels right whatever you're holding</li>
<li>Xbox One / Series: the engine buzzes in RT, the brakes grind in LT, and you feel the ground and landings in the triggers</li>
<li>Controllers without trigger motors get the same feel through the main motor</li>
<li>DualShock 4: a light engine buzz</li>
<li>DualSense: adaptive triggers with resistance and vibration</li>
</ul>
<img src="docs/images/vibration.jpg" width="480" alt="Vibration page: game rumble, engine buzz, idle buzz, ground rumble, brake feel">
</td></tr>

<tr><td><b>DualShock 4</b></td><td>
<ul>
<li>The lightbar glows yellow, or switches to your bike maker's colour</li>
<li>Over Bluetooth, the controller's speaker plays the announcer, menu sounds and your engine</li>
</ul>
<img src="docs/images/dualshock4.jpg" width="480" alt="DualShock 4 page: lightbar, colour, bike colour, speaker settings">
</td></tr>

<tr><td><b>Feeling the track</b></td><td>
<ul>
<li>The mod reads the bike every frame: speed, air time, and what's under each wheel</li>
<li>Bumps, slides and hard landings all come through as vibration</li>
</ul>
<img src="docs/images/terrain.jpg" width="480" alt="A wheelie on a dirt track">
</td></tr>

<tr><td><b>Discord</b></td><td>
<ul>
<li>Your Discord profile shows what you're up to: the mode, the track, your place and lap</li>
<li>Don't want that? Switch it off on the Display page</li>
</ul>
<img src="docs/images/discord.png" width="400" alt="Discord activity: MTX Mototrax, Minneapolis Supercross, exhibition race, 5th of 8, lap 1/3, paused">
</td></tr>

<tr><td><b>Under the hood</b></td><td>
<ul>
<li>A 4 GB memory patch, so the game runs out of memory less often</li>
<li>Brighter menu colours</li>
<li>Every change is checked byte for byte before it's made, and the uninstaller can undo all of it</li>
</ul>
</td></tr>
</table>

## For developers

Curious how it works, or want to build it yourself? Here's the lay of the land.

Better MTX is an ASI plugin (`BetterMTX.asi`, loaded by Ultimate ASI Loader as `winmm.dll`) plus a setup program
that patches the player's own game files. MTX Mototrax runs on Neversoft's THUG engine (Aspyr/Beenox port).

One thing you'll notice: some internal names still say `MTXE`/`mtxe` (script functions, menu scripts,
`*.mtxe-backup` files, the virtual pad IDs). That's on purpose. Existing installs and their backups use those
names, so they stay put.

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

You'll need Visual Studio 2026 (C++), CMake 3.20 or newer, and the SDL3 3.4.22 Visual C++ package
(`SDL3-devel-3.4.22-VC.zip` from the [SDL releases](https://github.com/libsdl-org/SDL/releases)). Unpack SDL3 so
that `deps/SDL3-3.4.22/include` and `deps/SDL3-3.4.22/lib/x86` exist, then:

```
cmake -S plugin -B plugin/build -G "Visual Studio 18 2026" -A Win32
cmake --build plugin/build --config Release
```

Everything lands in `plugin/build/Release`. The targets are `BetterMTX` (the plugin), `setup`
(BetterMTX-Setup.exe), `harness`, `speaker_test`, `led_test`, `xbox_test`, `padlist`, `sbctest` and `sbcbisect`.
If you want to try things out locally, drop them in `plugin/local.cmake`: it's picked up when it exists and
git ignores it.

Changed the menu additions? Regenerate the setup headers with Python 3:
`python tools/menu_sliders.py --header plugin/setup/menu_block.h` and
`python tools/menu_settings.py --header plugin/setup/settings_block.h`. Then update the expected qb.pre hashes in
`setup.cpp`. If they don't match, Setup prints the hash it got, which makes this easy.

### Testing it

- `harness.exe <full path of the asi> <seconds>` loads the plugin the way the game does and runs the controller
  thread. It writes `BetterMTX.log` next to the ASI, which is handy for checking settings and controllers.
- `xbox_test.exe live` makes the triggers vibrate as you pull them, and the sticks drive the grip motors. Keep the
  window in front.
- `speaker_test.exe`, `led_test.exe` and `padlist.exe` check the DualShock 4 speaker, the lightbar and which
  controllers are connected.
- For Setup, run `BetterMTX-Setup.exe install|uninstall <folder> /quiet /noreg` on a scratch copy of the game
  (`MTX.exe`, `data/pre/qb.pre` and `winmm.dll`) and compare file hashes before and after.
- In the game, `BetterMTX.log` reports every hook (`n/n`), what each controller can do, engine revs, terrain
  samples, and the average trigger output every 10 seconds.

### How the patches stay safe

Every patch looks at the original bytes first. If they're not what it expects, it skips that patch and writes a
line to the log, so other versions of the game still start. Call sites are redirected with `E8 rel32`, and new
script functions are added by wrapping the game's CFunction registration call (0x4FE93D). Setup checks game files
by SHA-256 and keeps the originals as `*.mtxe-backup`.

### Making a release

1. Bump `project(... VERSION x.y.z)` in `plugin/CMakeLists.txt` and `kVersion` in `setup.cpp`, then build.
2. Copy `BetterMTX.asi`, `BetterMTX-Setup.exe`, `SDL3.dll`, `winmm.dll` (Ultimate ASI Loader), `README.txt`,
   `LICENSES.txt` and `Uninstall Better MTX.bat` into `BetterMTX-x.y.z/` and zip it.
3. Test the extracted zip on a scratch copy of the game: install, play a bit, uninstall.

## Licences and Legal

Better MTX is vetted by the **MIT License**, for its full print, see `LICENSE`. 
Ultimate ASI Loader: MIT (ThirteenAG). SDL3: zlib.
libsbc: Apache-2.0 (modified). See `release/LICENSES.txt`.

MTX Mototrax's copyright is reserved to Activision and its concerned entities, this project is a fan-made initiative that respects its terms and limitations, and is in no way affiliated to any of the aforementioned entities.
