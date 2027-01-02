#pragma once
#include <windows.h>

#include "pads.h"

// Background test mode (test.cpp), for measuring the game without taking over the screen. Only through the
// environment of the process (BMTX_TEST=quit=60,start=25), never the ini: a player's own launch is never a test.
//  * the window: windowed, off-screen, not in the taskbar or alt-tab, never takes the focus; the game keeps running
//  * no controller (SDL isn't started), DS4 speaker, HD haptics or Discord; every sound buffer at minimum volume
//    (not a mute in Windows' volume mixer: Windows remembers that for MTX.exe, and the player's game was silent)
//  * a virtual controller taps Start for the first `start` seconds (past the intro videos to the menu demo)
//  * closes itself after `quit` seconds; the log goes to BetterMTX-test.log, not the player's log
struct TestMode {
    bool on = false;
    int quitAfter = 60;   // seconds
    int startFor = 25;    // seconds of Start taps
    int traceAt = 0;      // trace=N: from N s in, log the game code reading the pad packet's gas / brake bytes
    bool skipIntro = false;  // skipintro: as [Display] SkipIntro=1 (intro.cpp)
    float gasScale = 0;   // gas=F: force this throttle factor on player 1's bike (throttle.cpp; menu demo bike check)
    uint32_t extraButtons = 0;   // VBTN_ bits the virtual controller holds now (set by tests, e.g. photo mode's)
    int photoAt = 0;      // photo=N: N s in, photo mode on the menu demo (not paused): move, filters, a photo into the game
                          // folder (BetterMTX-test-photos), back out (photo_mode.cpp)
    int rideAt = 0;       // ride=N: N s in (on the main menu), a Free Ride at Travis Compound (mtxe_test_free_ride);
                          // with photo=M the photo test then rides, pauses and runs on the real pause (photo_mode.cpp)
    float holdLt = 0;     // left trigger (brake; held from a standstill: reverse), set by tests
    int revAt = 0;
                          // rev=N: N s after the gas, the gas let go and LT held (riding backwards)
    int lagMs = 0;        // lag=MS: each frame MS longer from 40 s to 70 s (ride_blur.cpp, the 60 fps guard)
    float holdLx = 0;     // the left stick across, -1..1 (do=tF)
    int ruts = -1;        // ruts=0/1 instead of the ini's (ruts.cpp)
    float rutSink = -1;   // rutsink=F: the wheels F inches down everywhere, whatever is dug
    bool grounds = false; // grounds: every texture one can stand on in this level, as pictures and a list in the test photos (ruts.cpp)
    int rutCap = 0;       // rutcap=N: room for only N points of grooves (what doesn't fit?)
    bool feel = false;    // feel: what the vibration works from, every 4 ms, into BetterMTX-feel.csv (for haptics_test)
    bool noLaid = false;  // nolaid: painted shadows write their depth over the ruts, as before
    float laps = 1;       // laps=N: that many times as many clods stay on the ground
    float rain = -1;      // rain=F: how hard it rains onto the camera (1: as in the Bayou), wherever it is
    bool jobsRound = false; // jobsround: the helper threads round as Windows starts them, not as the game does
    bool rutStall = false; // rutstall: every pause ends with the menu taking its time (400 ms without a picture between the first steps)
    float rutDeep = 1;     // rutdeep=F: ruts dug F times as fast
    int fps = 0;           // fps=24/30/60: [Display] FrameRate; do=...hN
    bool rutLog = false;  // rutlog: the player's wheels and ruts twice a second
    float holdRt = 0;     // right trigger held by the virtual controller (0..1; gas), set by tests
    DWORD startUntil = 0; // GetTickCount: Start held until then (a tap), set by tests
    DWORD t0 = 0;         // GetTickCount at TestStart
    int speedBlur = -1;   // blur=N: Speed Blur 0..10 instead of the ini's (ride_blur.cpp)
    bool blurAB = false;  // blurab: with ride=R, Speed Blur on from R+23 s to R+48 s, off before and after (A/B timing)
    int blurShotAt = 0;   // bshot=N: photos of the blurred game picture N and N+2 s in
    int blurShots = 2;    // bshots=N: that many, 2 s apart
    float blurGap = 2;    // bgap=F: ... F s apart (0: pictures in a row)
    int softShadows = -1;      // shadows=N: Soft Shadows 0..2 instead of the ini's (shadows.cpp)
    bool shadowAB = false;     // shadowab: Soft Shadows Softer / off by second (blur photos 1 s apart: one of each)
    int contrast = -1;         // contrast=N: Contrast 0-10 instead of the ini's (brightness.cpp)
    int vignette = -1;         // vig=N: Vignette 0-3 instead of the ini's (vignette.cpp)
    int lighting = -1;         // light=N: Realistic Lighting 0 / 1 instead of the ini's (lighting.cpp)
    bool lightAB = false;      // lightab: Realistic Lighting on / off every 2 s (GPU times of both in the log)
    int dirt = -1;             // dirt=N: Extra Dirt 0 / 1 instead of the ini's (dirt.cpp)
    int smoothEdges = -1;      // aa=N: Smooth Edges 0 / 1 instead of the ini's (photo_fx.cpp)
    bool blurLite = false;
    bool flatCut = false;
    int drawProbeAt = 0;
    bool noMask = false;
    bool sx = false;
    bool race = false;
    bool psp = false;
    bool ghost = false;        // ghost: a ghost race at Los Angeles
    int guardStep = -1;        // gstep=N: the 60 fps guard held at that step
    bool fs = false;           // fs: the test ride is a freestyle run at Nixon, with photos and the HUD's pieces in the log
    int menuAt = 0;            // menu=N: N s in (main menu), the Better MTX pages and the mouse on them, with photos (mouse.cpp)
    const char* shot = nullptr;   // a photo of the next frame shown, menus included
    char script[640] = {};        // do=40S/42u/43a/44.5p/46!mtxe_test_place: from the start, seconds and a key each (S Start, u d l r, a accept, b back, y, x, G / g gas on / off, fF gas, jF brake, tF steering), p a photo with the UI's pieces in the log, !name a script, oA:D:H orbit camera, vX:Y:Z:YAW:PITCH fixed camera, cN ride camera, mF mud, sN Surface Detail, kN Contrast, LN preset, #N effects off, kOff*, @N parts done the old way, kOld* (mouse.cpp)
    int stuck = 0;                 // stuck=1: Alt counts as held when Photo Mode is left; 2: and nothing is done about it (as before 2026-12-28)
    float mud = -1;               // mud=0..1: that much mud on the bikes
    float fast = 1;               // fast=F: the speedometer shows F times the speed
    bool events = false;          // with race: the holeshot's sign and the end-of-race box, photos
    int matProbeAt = 0;           // matprobe=N: how the game draws its world, one frame N s in
    bool surfDump = false;        // surfdump: every texture's map as a picture in the test photos
    bool surfAB = false;          // surfab: Surface Detail on / off every 2 s (GPU times of both in the log)
    int surface = -1;             // surface=0/1: Surface Detail
    bool uiDump = false;          // the F9 dump of the next frame
    int cam = -1;
    int toggleAt = 0;          // toggle=N: Speed Blur, Soft Shadows and Smooth Edges off N s after the ride starts, on 2 s later              // cam=N: the ride camera (0 head, 1 chase, 2 far chase) once riding          // psp: a race on the first MTX Racing Track (the PSP import)         // race: an exhibition race at Los Angeles           // sx: the test ride at Los Angeles (Supercross) instead of Travis Compound       // nomask: Speed Blur without the riders' stencil (timing test)       // drawprobe=N: log one riding frame's world draws N s in (rider_mask.cpp)
    int blurDebug = 0;            // blurdebug: the picture shows how much the streaks cover it (white = all)      // flatcut: the blur mask's ground cut level (no slope)     // blurlite: Speed Blur at its light level from the start
    bool takeoff = false;      // takeoff: with ride=R, pictures just after take-offs and landings (photo_mode.cpp)
    bool sunAB = false;        // sunab: Sun Rays on / off every 2 s, the GPU times in two lines (lighting.cpp)
    bool hardVel = false;      // hardvel: the streaks' motion field as before 2026-12-27 (photo_fx.cpp)
    int fog = -1;              // fog=N: Ground Fog 0 / 1 instead of the ini's (fog.cpp)
    int sun = -1;              // sun=N: Sun Rays 0 / 1 instead of the ini's (sun.cpp)
    int cost = 0;              // cost=1: no 60 fps limit, bike parked, the effects off in turns, frame and GPU time of each in the log (lighting.cpp); cost=2: riding; +32: each effect only against "all on" just before and after it; +4: at 60 fps by the limiter, no vsync (the clocks a real ride has)
    int camMotion = -1;        // cammotion=N: the ride camera's own motion 0..10 instead of the ini's
    int eyes = 0;              // eyes=N: the first-person camera N inches in front of the bike's middle
    bool renderWindow = false; // drawwin: [Display] RenderSize as the player has it (tests: full)
    bool noLens = false;       // nolens: first person without the glass (lens.cpp)
    bool noLook = false;       // nolook: no place's own light and haze (looks.cpp)
    int modeAt = 0;            // mode=N: N s in borderless, fullscreen, a window, fullscreen, a window, 4 s each (never really fullscreen, off the screen all the time)
    bool noSlot = false;       // noslot: pictures handed over as soon as they are done (perf.cpp PerfHandOver)
    int sweep = 0;             // sweep=S: the bike parked, the hand-over's place in the refresh moved on every S s, Windows' missed updates of each in the log
    float slot = 0, phase = -1;   // slot=F, phase=F: when in the frame / in the refresh the picture is handed over
    int gpuPriority = -1;      // gprio=N: this program's place in the graphics card's queue (0 idle, 1 below normal, 2 normal, 3 above)
    bool wheels = false;       // wheels: where a wheel's points are, to see how the game turns it
    bool mudOnce = false;      // mudonce: the ride begins muddy, and what follows is the game's
    bool bigAB = false;        // bigab: the sharper textures and the finer filter on / off every 2 s, timed as surfab does
    bool noBig = false;        // nobig: the game's own textures, not the sharper ones
    bool noGuard = false;      // noguard: everything on, however slow
    bool oldBias = false;      // oldbias: the game's own, too sharp reading of its textures
    bool flipBad = false;      // flipbad: flip refused when the device is made, to try the way back
    int resetFail = 0;         // resetfail=N: the first N device resets are refused
    int bars = 0;              // bars=N: the window N rows taller than the picture's shape (with noflip: black bars)
    bool fakeFs = false;       // fakefs: a change to fullscreen takes all its steps, but in the window
    bool oldReset = false;     // oldreset: ... and the game hears of it, as before 2026-12-27
    bool noFlip = false;       // noflip: windows shown the old way, with a copy (flip.cpp)
    bool oldSync = false;      // oldsync: a window waits for the refresh in Present, as before 2026-12-27
    int backBuffers = 0;       // bb=N: N back buffers instead of the usual
    unsigned off = 0;          // ... what is off now (kOff*)
    bool flatGround = false;   // flatground: Realistic Lighting without the relief
    char level[24] = {};       // level=NAME: with ride=R, the free ride at that track (mtxe_test_ride_NAME in menu_settings.py)
    bool place = false;        // place: with level=RockQuarry, the bike put beside the pond before the gas
    float view[8][5] = {};     // view=x:y:z:yaw:pitch (up to 8): with look, photos from there instead
    int views = 0;
    bool viewOff = false;      // viewoff: each view= six times, with nothing / relief / tracks / looks / light / smooth edges off
    bool speaker = false;      // spk: the controller speaker's sound mixed without a controller, its levels in the log
    int prof = 0;              // prof=N: the graphics card's time for every pass, in the log every N s (gpu_prof.cpp)
    int costTurn = 0;          // turn=MS: cost= stays that long with each effect and logs every change (for a measurement from outside)
    int costFrom = 18, costFor = 0;      // costfrom=N, costfor=N: cost= counts from N s after the ride began, for N s (0: until 3 s before the end)
    float cutNear = 0, cutLow = -1000;   // cutnear=F, cutlow=F: first person, inches in front of / below the eyes from which the rider is drawn
    bool look = false;         // look: with ride=R,photo=N, photos zoomed out from above, towards the light and to its other sides (photo_mode.cpp)
    int loadShot = 0;          // load=1: photos of the loading screens, UI included; load=2: with 1.5.0's text placement
    bool edge = false;         // edge: the window keeps one pixel column on the screen (full refresh rate, for frame statistics)
    int mouseAt = 0;           // mouse=N: the mouse on the open menu, N s in (mouse.cpp)
    bool mapper = false;       // mapper: with mouse=N, the controller mapper warning, both its buttons by mouse
    int typing = 0;            // typing: with mouse=N, 40 keys typed on the cheat code screen, 8 at a time; typing=2: as it was, keys lost before Present
    int typed = 0;             // ...characters in the game's list, counted at each of the three times a frame it takes its messages
    bool cheats = false;       // cheats: with mouse=N, the mouse on the cheat code screen
    bool riders = false;       // riders: with mouse=N, the mouse on Select Rider, Select Bike and Select Level instead
    int skip = 0;              // skip=0xN: hook groups left out, bits in InstallPatches' order (which one causes a crash?)
    int bright = 0;            // bright=N: Game Brightness N % instead of the ini's
    bool rutPhoto = false;     // do=...z1: the ruts drawn as in Photo Mode (z0: as in a ride)
    unsigned old = 0;          // old=N: these parts of the processor's work done as before 2026-12-29 (kOld*)
    bool over = false;         // over: how many pixels of the picture each kind of world draw shades (world_draw.cpp)
    unsigned offAB = 0;        // offab=N: as cpuab, but these effects (kOff*) off ("old" in the log) and on in turns
    unsigned cpuAB = 0;        // cpuab=N: they are, and are not, in turns of 3 s while riding; the log says what each costs (perf.cpp)
    bool net = false;          // net: one of two test copies in a LAN game with each other (plugin\test\nettest.ps1): both may run, and their traffic stays inside this PC
    bool netHost = false;      // nethost: with net, a session the player's own game on this PC finds in its LAN list; whatever comes from elsewhere is dropped
    bool follow = false;       // follow: rides along with the nearest other player of the session, round them when they stand (net_riders.cpp)
    bool netLog = false;       // netlog: every rider of the session, twice a second (net_riders.cpp)
    bool keyPrompts = false;   // keys: keyboard key names instead of controller icons (ButtonPrompts=keyboard, not saved)
};
extern TestMode g_test;
enum : unsigned { kOffWater = 1, kOffLight = 2, kOffTracks = 4, kOffRays = 8, kOffDirt = 16, kOffEdges = 32, kOffBlur = 64, kOffGloss = 128, kOffLooks = 256, kOffRelief = 512, kOffAo = 1024, kOffSurface = 2048, kOffPockets = 4096, kOffFog = 8192, kOffArena = 16384, kOffVig = 32768, kOffShadow = 65536, kOffClods = 131072, kOffFilter = 262144, kOffShade = 524288, kOffLeaves = 1048576, kOffRider = 2097152, kOffTrees = 4194304, kOffDeep = 8388608, kOffRuts = 16777216, kOffClodsLaid = 1u << 25, kOffDrops = 1u << 26, kOffPunch = 1u << 27 };
inline bool TestOff(unsigned what) { return g_test.on && (g_test.off & what); }
enum : unsigned { kOldRiders = 1, kOldMaterial = 2, kOldFetch = 4, kOldRuts = 8, kOldShadows = 16, kOldHalf = 64, kOldMarks = 128, kCheckShadows = 256, kOldFarRuts = 512, kOldRutZoom = 1024, kOldRutPause = 2048, kOldBurn = 4096, kOldJobs = 8192, kOldWave = 16384, kCheckJobs = 32768 };   // kOldBurn: 2 ms of the processor wasted a frame (is it what holds the game back?)   // kCheckShadows: none left out, but told if one that would have been is seen
inline bool TestOld(unsigned what) { return g_test.on && (g_test.old & what); }

void TestPhotoFolder();                           // the tests' photos go to BetterMTX-test-photos in the game folder
void TestRead();                                  // first thing at load (before the log opens)
void TestCrashLog();                              // the first crashes' addresses and stack go into the log (photo_mode.cpp)
void TestNet();                                   // option net: sockets only on 127.0.0.1
void TestStart();                                 // after the patches: quit timer, sound mute
bool TestPad(int player, PadState& s);            // test mode: the virtual controller's state
void TestTracePad(unsigned char* pad);            // player 1's pad packet, every frame (game thread)
void TestBikeTick(uintptr_t bp);                  // player 1's bike physics object, every physics tick (game thread)
void TestPlaceWindow(HWND w, UINT cw, UINT ch);   // off-screen, no activation
HWND WINAPI TestCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                HWND parent, HMENU menu, HINSTANCE inst, LPVOID param);
extern decltype(&CreateWindowExA) g_realCreateWindowExA;
int WINAPI TestMessageBoxA(HWND, LPCSTR text, LPCSTR title, UINT type);
