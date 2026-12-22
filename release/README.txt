Better MTX 1.5.0
==================
Quality-of-life patch for MTX Mototrax (PC, 2004): modern controllers with console button icons,
vibration that follows the engine, brakes and ground, a windowed mode, brightness sliders, and more.


What it does
------------
* Modern controllers through SDL3: Xbox (360 / One / Series), DualShock 4, DualSense, DualShock 3,
  Switch Pro and most others, with no extra tools needed (DualShock 3: see Controller notes).
  Default layout: RT = gas, LT = brake / reverse, A/Cross = compress, B/Circle = trick 1,
  Y/Triangle = trick 2, X/Square = clutch, LB/RB = rotate. Sticks and d-pad work in menus and riding.
* Console button icons in menus and guides instead of keyboard keys: PlayStation icons for Sony
  controllers, Xbox icons for everything else. They switch as soon as you pick up the other controller,
  and to keyboard key names as soon as you press a key.
* Starts in a window (or borderless, or the original fullscreen - your choice). The window can be
  resized by its edges, minimized and maximized, and its size picked in the game (Window Size).
* On wide screens the menus, HUD, text and videos keep their 4:3 shape in the middle instead of being
  stretched; the 3D world and full-screen backgrounds still fill the screen.
* Only one copy of the game runs at a time: starting it again brings the running game to the front.
* Includes AlphaYellow's widescreen fix: the game renders at your screen's resolution with a wider view.
* Settings in the game: Options > Better MTX, with pages for Display, Controls, Camera, Vibration, Xbox,
  DualShock 4 and DualSense. Changes apply and are saved when you leave a page (Done or Back).
* Brightness sliders in the game: Options > Game Options > Display Options > "Game Brightness"
  (the 3D world) and "UI Brightness" (menus, HUD and text); also on the Better MTX Options page.
* Vibration made for each controller (see "Vibration by controller" below).
* DualShock 4 lightbar: yellow by default, changes to your bike maker's colour.
* DualShock 4 and DualSense speaker (Bluetooth only): menu sounds and your engine play through the
  controller's speaker (menu sounds take priority), and the race announcer. Rider and mission voice lines
  stay on your speakers.
* DualSense HD haptics (Bluetooth): the engine, the ground and impacts are played on the grip
  actuators as real vibration waveforms instead of plain rumble.
* Discord status: shows what you're doing (career race, free ride, menus...), the track and the time
  on your Discord profile while Discord is running. Off switch: Options > Better MTX Options > Display.
* Photo Mode: pause the race and pick Photo Mode to circle or fly around your frozen rider, strike a
  trick pose, zoom, add motion blur, focus, filters, a logo watermark and a white frame, and save
  full-resolution photos to
  Pictures\MTX Mototrax Captures
  (see Photo Mode below).
* Field of View: widen or narrow the riding camera, and more camera distances when you press Select to
  change view (Options > Better MTX Options > Camera).
* Speed Blur: while you ride, the world streaks past with your speed and your rider stays sharp, the
  way modern racing games do it: everything blurs along its own path on screen (the ground beside you
  most, the distance hardly, and turns too), for the same exposure time at any frame rate. It follows the
  camera's real motion at any speed, so each frame's smear leads into the next and 60 fps looks fluid.
  Going straight, your speed is played up a little, as racing games do; turning is true to life. Riders
  and bikes stay sharp down to the tyres and boots, while the ground right beside them blurs. It is made
  to hold 60 fps on low-end laptop graphics, and looks the same on every PC. 60 fps comes first: where the
  game itself misses 60 fps for a while (a heavy part of a level), the blur takes fewer samples (hardly
  visible), then Smooth Edges and then the blur itself step aside, and each comes back after 30 s at 60.
  The streaks stay, frozen, behind
  the pause menu, and the main menu's moving scenes blur too.
  (Options > Better MTX Options > Display > Advanced Display > Speed Blur: On / Off, on by default.)
* Soft Shadows: the rider's shadow gets a soft edge instead of the original blocky, stepped one
  (Advanced Display > Soft Shadows: On / Off, on by default).
* Smooth Edges: anti-aliasing for the 3D world, so the edges of riders, bikes and the track blend instead
  of showing jagged steps; menus and text stay crisp (Advanced Display > Smooth Edges: On / Off, on by default).
* Vignette: darker edges while you ride, for a focused look. Sides darkens towards the corners, Top shades
  the sky from the top of the screen down (the GTA VI look), Both does both. Once you ride it stays on, through the
  pause menu and the game's cutscenes, and fades out for loading and the main menus; the HUD isn't touched (Advanced Display > Vignette: Off / Sides /
  Top / Both, off by default).
* The speedometer stays in its widescreen corner while your rider falls after a crash.
* Skip Intro: start straight at the menus, without the logo and intro movies (Options > Better MTX Options >
  Display > Skip Intro; off by default). The intro can still be watched from the game's movie list.
* Optional console extras from your own PS2, Xbox or PSP disc image: the console soundtrack (5 more songs,
  and better-sounding copies of the other 31), and from the PSP disc its 32 extra race tracks (see
  "Console extras" below).
* 4 GB memory patch for MTX.exe (fewer out-of-memory crashes).
* Brighter menus.
* Every feature can be switched off in one settings file, sorted by controller (see Settings).


Photo Mode
----------
Pause during a race or free ride and pick Photo Mode. The game stays frozen - the rider, the bike,
the dirt and the spray hang in the air. The settings are a small list in the top left made from the
game's own menus (tabs, option boxes, sliders), and the camera starts where your camera was. Taking a
photo plays the starting gate dropping, the game's "off to the race" sound and the PDA's email sound.

Two cameras (Camera tab):
  Orbit  goes round your bike: the left stick circles it, the right stick looks around, LT / RT move
         farther / closer. This is the default.
  Free   flies anywhere up to about 18 m (60 ft) from your rider: the left stick moves, the right stick
         looks, LT / RT go down / up.

  Controller                          Keyboard and mouse (key names show in yellow, like the game's)
  LB / RB      tabs (shown as the     Tab / Shift+Tab
  (L1 / R1)    Xbox White / Black buttons)
  D-pad        pick and change a setting   arrow keys
  A / Cross    take a photo           Space or Enter
  Y / Triangle hide everything        H  (B / Esc also bring it back)
  X / Square   reset the camera       R  (asks first: A / Space to reset, B / Esc to keep)
  L3           move speed             C
  B / Circle   back                   Esc or Backspace
  Orbit: W A S D around the bike, Q / E farther / closer.  Free: W A S D move, Q / E down / up, Shift
  faster, Ctrl slower.  Both: right mouse button + mouse to turn, mouse wheel or Z / X to zoom.

Settings, in four tabs:
  Camera   Camera (Orbit / Free), Zoom, Tilt (roll the camera), Move Speed, Rider Pose, Rider (Show / Hide)
  Lens     Focus Blur (everything but the rider, or the middle of the picture, goes soft), Focus On,
           Focus Area, Motion Blur, Background Blur, Speed Lines
  Effects  Filter (Black & White, Sepia, Vintage, Vivid, Cold, Warm, Noir, Faded, Sunset), Exposure,
           Contrast, Saturation, Vignette, Top Shade, Film Grain
  Watermark  Watermark (None / Full Color / Monochrome), Logo (MTX Mototrax or Better MTX), Corner,
           White Frame (None / Thin / Thick), Letterbox. The logo is small and stays inside the frame and
           letterbox.

Rider Pose puts your frozen rider into one of the game's held tricks: Superman, Can Can, Nac Nac,
Heelclicker, Cliffhanger, Hart Attack, Lazy Boy, Kiss Of Death, Indian Air and more (33 in all). The
bike stays where it was. None, or leaving Photo Mode, puts the rider back exactly as they were riding.
Rider: Hide takes your rider off the bike for the picture; the bike stays where it is.
Smooth Edges works in Photo Mode too.
Your ride's effects come with you: with Speed Blur on, Motion Blur starts at the same shutter (Low 3,
Medium 4, High 5), and with the Vignette on, Vignette and Top Shade start at the ride's strength (5),
so the picture looks as it did. Turn any of them down or off in the panel; what you change is kept for
your next photo.

Motion Blur works like a racing game's photo mode: the camera follows your bike during the exposure, so
the rider stays sharp and the world behind smears with the speed you had when you paused (nearer things
more). Standing still, there is nothing to smear. Higher = a longer exposure, in small steps at the low end
(1 is a hint, 10 a long smear). Background Blur is a panning shot
without the speed: the rider stays sharp and everything else smears the same amount along the way the
bike goes on screen, even standing still. Low values are a light touch (it adds to Motion Blur). With anti-aliasing on
(the game's own setting) the blur can't tell near from far and smears everything the same.

Photos are saved as PNG at the game's full resolution in your Pictures folder, under
"MTX Mototrax Captures". The menus and the HUD are never in the photo.
Not in online games or split screen.


Camera
------
Options > Better MTX Options > Camera:
* Field of View: -10 to +30 degrees added to the riding cameras (Original = the game's view). The
  camera keeps its distance from the bike, so a wider view shows more around you. Works together with
  the widescreen fix's FOVFactor.
* More Cameras: Select (the change-view button) cycles through five more chase views after the game's
  three: Close, Far, Very Far, High and Low. Off = the game's three views only.


Install
-------
1. Close the game.
2. Copy everything in this zip into your MTX Mototrax folder (the one with MTX.exe).
   If Windows asks to replace files, choose Replace (but see the winmm.dll note below).
3. Double-click BetterMTX-Setup.exe. It applies the 4 GB patch, the brighter menus, the
   brightness sliders and the Better MTX settings page to YOUR copy of the game and keeps
   backups (*.mtxe-backup).
   It also creates the settings file BetterMTX.ini and shows where it is, and adds a
   "Better MTX Mototrax" shortcut to your desktop and Start menu.
   If the game is in Program Files, Windows will ask for permission - click Yes.
4. Optional: pick windowed or fullscreen in the game (Options > Better MTX Options > Display > Advanced Display), then restart.
5. Start the game with the "Better MTX Mototrax" shortcut (or MTX.exe as usual). It opens in a window
   unless you chose fullscreen.

Updating from an earlier version: do the same steps. Setup keeps your original backups and
updates your settings file with the new options, keeping all your choices (the old file is kept as
BetterMTX.ini.v1-backup to .v8-backup).

Better MTX was called "MTX Enhanced" up to 1.2.0. Updating from MTX Enhanced works the same way:
Setup removes the old MTXEnhanced.asi (both must never be loaded together), and your settings
(MTXEnhanced.ini) and backups are taken over under the new name, with all your choices kept.
You can delete the old "Uninstall MTX Enhanced.bat" and MTXEnhanced-Setup.exe afterwards.

Widescreen: the zip includes AlphaYellow's MTX Mototrax Widescreen Fix (MTXMototraxWidescreenFix.asi),
which makes the game render at your screen's resolution with a wider field of view. Setup creates its
settings file, MTXMototraxWidescreenFix.ini, if you don't have one (Width/Height 0 = your screen's
resolution; FOVFactor widens or narrows the view). An existing one is kept.

Already using another ASI mod? It uses the same winmm.dll (Ultimate ASI Loader).
Keep the one you have if asked to overwrite; they are the same loader. Setup never replaces it.


Console extras (optional)
-------------------------
MTX Mototrax on the PS2, Xbox and PSP has 5 songs the PC version doesn't, and its copies of the other 31
sound better (the PC's songs lose everything above 12 kHz). If you have your own disc image (.iso) of one of
them, setup can add them to your PC game:

  PS2   all 36 songs, the best-sounding copies (clear highs up to 20 kHz)
  PSP   all 36 songs (highs up to 15.5 kHz), and the 32 extra race tracks ("MTX Racing Track")
  Xbox  all 36 songs (highs up to 20 kHz, but a little more hiss than the PS2 and PSP copies)

The race tracks were made for the PSP version and are only on its disc. A PS2 or Xbox image alone works
too: you get the songs, just not the tracks. You can give setup more than one image: with PS2 + PSP you get
the PS2 songs and the PSP race tracks.

The 5 console-only songs: God Forbid - Better Days (Instrumental), Misfits - 20 Eyes, Pennywise - Now I
Know, The Stooges - Funhouse, Thrice - Artist in the Ambulance.

* At the end of setup, answer y to "Add them now?" and pick the .iso file(s) (Ctrl+click to pick more
  than one). It takes about half a minute to a minute.
* Did it later, or got another disc since? Just run BetterMTX-Setup.exe again. It asks while there is
  something to add (the songs, better-sounding songs from a PS2 disc, or the PSP race tracks), and keeps
  what you already have: songs are only replaced by better-sounding ones.
* Or from a command prompt: BetterMTX-Setup.exe "/disc:D:\path\to\your.iso" (repeat /disc: for more).

What you get: the console soundtrack plays in the game in place of the PC's (the songs are converted to
Better MTX song files in data\bettermtx-psp, which only the game plays), and with the PSP disc,
Exhibition > MTX Racing Track lists the 32 tracks. Nothing is downloaded and none of it comes with
Better MTX: it is all read from your disc images. Uninstalling Better MTX removes the extras too.


Window or fullscreen
--------------------
Open BetterMTX.ini with Notepad (see Settings for where it is). Near the top, in the [Display]
section, is this line:
  WindowMode=windowed
Change it to one of:
  windowed     a normal window with a title bar, as large as fits your screen (default)
  borderless   a borderless window covering the whole screen (quick alt-tab, no flicker)
  fullscreen   the game's original exclusive fullscreen
For example, for the original fullscreen:  WindowMode=fullscreen
Save the file and restart the game.
Or change it in the game: Options > Better MTX Options > Display > Advanced Display > Window Mode (applies when you leave the page).

Window size: Options > Better MTX Options > Display > Advanced Display > Window Size: Fit Screen (as large as fits), 720p, 900p,
1080p, 1440p, 2160p, or Custom (the size you last dragged the window to). It changes at once.
You can also drag the window's edges (the picture keeps its shape) or use the maximize button
(black bars fill the rest of the screen if its shape is different). In BetterMTX.ini: [Display] WindowSize,
for example WindowSize=1600x900.
The game still renders at the widescreen fix's resolution (Width/Height in MTXMototraxWidescreenFix.ini);
the window scales the picture.


Brightness
----------
In the game: Options > Game Options > Display Options. Highlight "Game Brightness" or "UI Brightness"
and press left / right (d-pad or stick). 100 is normal, 50 is darker, 150 is brighter.
A new install starts at Game 135 / UI 110, which looks better on modern screens; 100 / 100 is the original look.
The values are saved straight away and also appear in BetterMTX.ini under [Display].


Gas and brake triggers
----------------------
On every controller, how far you pull the gas and brake triggers sets how much: a light pull gives
gentle throttle (and a lower top speed) or light braking, the full effect comes near the end of the
travel. To go back to the original on/off triggers (any pull = full gas / full brake), turn off
"Analog Triggers" in the Better MTX settings, or set [Controls] AnalogTriggers=0 in BetterMTX.ini.


Gyro steering
-------------
Controllers with motion sensors (DualShock 4, DualSense, Switch Pro) can steer by turning the
controller like a steering wheel. Switch it on in the game: Options > Better MTX Options > Controls >
Steering: Gyro (or [Controls] Steering=gyro in BetterMTX.ini). Hold the controller level to ride
straight. "Gyro Sensitivity" (1-10, default 6) sets how far you turn it for full lock: higher
means less turning (10 = 15 degrees, 6 = 35, 1 = 60). The left stick still works and adds to the
tilt. Tilt steers while you ride, in the air too, so you can turn to set up your landing; menus
use the stick as usual. Steering: Stick switches it off again.


Vibration by controller
-----------------------
Xbox One / Series (impulse triggers, USB or Bluetooth)
  * RT (gas) buzzes with the engine the moment you press it: harder the further you press and the
    higher the revs, with a beat that speeds up with the engine.
  * LT (brake) grinds: a rough, uneven texture with the odd hard bite, stronger the harder you brake
    and the faster you go.
  * Both triggers also carry the ground (rear wheel in RT, front wheel in LT: bumps, gravel, sliding)
    and kick on landings. Quiet in the air.
  * The grip motors shake like a DualShock's: the engine's beat in the right grip, the ground, bumps,
    braking and landings in the left, plus the game's own rumble (crashes). Softer than the triggers;
    Engine Buzz, Ground Rumble and Brake Feel switch the parts on and off.

Generic controllers, Switch Pro, Xbox 360 (no trigger motors)
  * The big motor carries everything instead: engine buzz while on the gas, brake grinding, bumps and
    landings. The small motor carries the game's own rumble.

DualShock 4 and DualSense (body motors)
  * Gas: an engine buzz that follows the revs - distinct thumps low down, a tighter buzz near the top,
    never quite the same beat twice - with a surge when the engine pulls and a kick when the revs drop
    suddenly (gear change, bogging down on a landing).
  * Brake: a soft drag on the heavy motor, firmer the harder you brake and the faster you go.
  * Ground texture, bumps and landings, plus the game's rumble.
  * The revs come from your own bike's engine sound, not the crowd or the ambience.

DualSense, in addition
  * Adaptive triggers: the gas trigger has a light step before full throttle and buzzes with the engine
    while you hold it; the buzz drops out when you pull the clutch or change gear and comes back as the
    revs climb. The brake trigger firms up near the end. Paused, in menus and between races both
    triggers are free.
  * HD haptics over Bluetooth: instead of the body motors, the grip actuators play the engine (its beat
    follows the revs), the rear wheel's ground in the right grip and the front wheel and brake in the left,
    a handlebar shake that grows with speed, and landings and crashes, plus the same body shake a
    DualShock 4 gives (engine pulls, gear changes, brakes, bumps). Turn off: [DualSense] HDHaptics=0.

DualShock 3
  * Like the generic controllers above (big motor).

Nothing vibrates at idle unless you turn IdleBuzz on (saves battery).


Settings
--------
Easiest: in the game, Options > Better MTX. Left / right changes a value; leaving the page (Done
or Back) applies the changes and saves them to BetterMTX.ini. Nothing needs a restart.

BetterMTX.ini is created by Setup (or the first time you start the game), next to MTX.exe.
If the game is in Program Files, it goes to %LOCALAPPDATA%\BetterMTX instead (paste that into the
Explorer address bar). Setup prints the exact location.
Open it with Notepad. 1 = on, 0 = off. Every option is explained inside the file.
Changes take effect the next time you start the game. Delete the file to go back to the defaults.

The file is sorted like this:
  [Display]      WindowMode, WindowSize, GameBrightness, UIBrightness, SmoothEdges (1 = on), ButtonPrompts (auto / playstation / xbox / keyboard),
                 UI4x3 (1 = UI keeps its 4:3 shape on wide screens, 0 = stretched like the original),
                 SkipIntro (1 = no logo / intro movies at startup)
  [Camera]       FieldOfView (-10 to +30 degrees added to the riding camera), ExtraCameras (1 = more views),
                 SpeedBlur (0 off, 1 low, 2 medium = On in the menu, 3 high), SoftShadows (0 off, 1 soft, 2 softer)
  [Controls]     every controller: Layout (triggers / xbox / ps2), deadzones, analog triggers,
                 Steering (stick / gyro), GyroSensitivity (1-10), GyroDeadzone (degrees)
  [Vibration]    every controller: Rumble (game rumble) on/off + strength, EngineBuzz on/off + strength,
                 IdleBuzz (default 0 = off), GroundRumble (ground, bumps and landings), BrakeGrind
                 (brake feel: Xbox trigger grind, DualShock heavy-motor drag)
  [Xbox]         ImpulseTriggers on/off, TriggerStrength, EngineOnTriggers, TerrainOnTriggers, LandingKicks
  [DualShock4]   Lightbar, LightbarColor (RRGGBB), BikeColor, Speaker, SpeakerVolume (0-79),
                 Announcer / MenuSounds / EngineSound levels (0 = not on the speaker)
  [DualSense]    AdaptiveTriggers, Lightbar, LightbarColor, BikeColor, HDHaptics, HapticStrength (0.0-2.0)
                 (the DualSense speaker uses the [DualShock4] Speaker settings)
  [Discord]      Enable, ApplicationID, ShowTrack (the track name in your status)
  [PS2Layout]    which of your buttons stands in for each PS2 button when Layout=ps2

Examples:
  Turn off all controller vibration ............ [Vibration] Rumble=0, EngineBuzz=0, GroundRumble=0,
                                                 BrakeGrind=0 and [Xbox] ImpulseTriggers=0
  Xbox: no engine in the gas trigger ........... [Xbox] EngineOnTriggers=0
  Xbox: no brake grinding ...................... [Vibration] BrakeGrind=0
  Stronger Xbox triggers ....................... [Xbox] TriggerStrength=0.9
  Xbox: use the grip motors instead of triggers  [Xbox] ImpulseTriggers=0
  Lightbar always blue ......................... [DualShock4] LightbarColor=0040FF, BikeColor=0
  No sound from the controller speaker ......... [DualShock4] Speaker=0 (DualShock 4 and DualSense)


Important: DS4Windows, DSX and Steam Input
------------------------------------------
Turn these off while playing (in DS4Windows press Stop; in Steam disable Steam Input for the game).
They take over the controller, so the game sees a fake Xbox pad: no PlayStation icons, no lightbar
colours, no speaker, no impulse triggers, and controls may act strangely.


Controller notes
----------------
* Xbox impulse triggers: press any button once after the game starts so the triggers are linked to the
  controller. They only run while the game window is in front (a Windows limit).
* DualShock 3: Windows has no driver of its own. Install DsHidMini (set it to SDL mode) or Sony's
  official driver; in DsHidMini's XInput or DS4Windows modes it works as an Xbox 360 / DualShock 4 pad.
* Xbox 360: fully supported (USB or wireless receiver); it has no trigger motors, so the big motor
  carries the engine, brakes and ground.
* Controller speaker (DualShock 4 and DualSense): only works over Bluetooth (the controller does not
  show up as a Windows sound device; that is normal). Over a USB cable the speaker is not supported yet.
* DualSense HD haptics: Bluetooth only. Over a USB cable the DualSense uses ordinary rumble.


Uninstall
---------
Double-click "Uninstall Better MTX.bat" in the game folder.
This restores MTX.exe, qb.pre and your old controller settings, and removes the plugin files,
settings, the console extras and the "Better MTX Mototrax" shortcuts. winmm.dll and the widescreen fix are left in place because they
work without Better MTX; delete winmm.dll and the MTXMototraxWidescreenFix files if you don't want them.


Problems?
---------
* The game does not start in a window: check [Display] WindowMode in BetterMTX.ini.
* No brightness sliders in Display Options: run BetterMTX-Setup.exe again (it reports what it did).
* Xbox triggers don't vibrate: press a button once, keep the game window in front, and close
  DS4Windows / DSX / Steam Input.
* Console extras: setup says what it didn't like about the .iso (it must be MTX Mototrax for PS2, Xbox or
  PSP). Music still the PC's? BetterMTX.log has a "console music:" line saying what it found.
* Look at BetterMTX.log (same folder as BetterMTX.ini) and include it when reporting a problem.

Tested with the 2004 retail data, the v0.1 community data and MTX Mototrax PRO 1.0. On modded versions Setup
finds the menu scripts by their content (it says "a modded version"); anything the plugin
does not recognise is skipped rather than patched, so the game still starts.

Credits
-------
* MTX Mototrax Widescreen Fix by AlphaYellow (MIT) - https://github.com/alphayellow1/AlphaYellowWidescreenFixes
* Ultimate ASI Loader by ThirteenAG (MIT) - https://github.com/ThirteenAG/Ultimate-ASI-Loader
* SDL 3 (zlib) - https://libsdl.org
* libsbc by Google (Apache-2.0) - DualShock 4 speaker audio
* Opus by Xiph.Org and others (BSD) - DualSense speaker audio, console songs
* FFmpeg's ATRAC3plus decoder (LGPL-2.1), via PPSSPP's at3_standalone - reads the songs on your PSP disc image
* SAxense by egormanga - how the DualSense HD haptics report is laid out
* dualsense-tester by Xuezhou Dai - how the DualSense speaker report is laid out and paced
* DS4AudioStreamer by Alberto Simon - https://github.com/asimonf/DS4AudioStreamer
  and "Playing sound on DualShock4 from a computer" by a1ien_n3t - https://habr.com/ru/articles/302356/
  - how the DualShock 4 speaker report is laid out
* MTX PRO mod by Shaalek - tested alongside Better MTX
Full licence texts: LICENSES.txt.
