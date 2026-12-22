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
    int lagMs = 0;        // lag=MS: each frame MS longer from 40 s to 70 s (ride_blur.cpp, the 60 fps guard)        // rev=N: N s after the gas, the gas let go and LT held (riding backwards)
    float holdRt = 0;     // right trigger held by the virtual controller (0..1; gas), set by tests
    DWORD startUntil = 0; // GetTickCount: Start held until then (a tap), set by tests
    DWORD t0 = 0;         // GetTickCount at TestStart
    int speedBlur = -1;   // blur=N: Speed Blur level 0..3 instead of the ini's (ride_blur.cpp)
    bool blurAB = false;  // blurab: with ride=R, Speed Blur on from R+23 s to R+48 s, off before and after (A/B timing)
    int blurShotAt = 0;   // bshot=N: photos of the blurred game picture N and N+2 s in
    int softShadows = -1;      // shadows=N: Soft Shadows 0..2 instead of the ini's (shadows.cpp)
    bool shadowAB = false;     // shadowab: Soft Shadows Softer / off by second (blur photos 1 s apart: one of each)
    int vignette = -1;         // vig=N: Vignette 0-3 instead of the ini's (vignette.cpp)
    int smoothEdges = -1;      // aa=N: Smooth Edges 0 / 1 instead of the ini's (photo_fx.cpp)
    bool blurLite = false;
    bool flatCut = false;
    int drawProbeAt = 0;
    bool noMask = false;
    bool sx = false;
    bool race = false;
    bool psp = false;
    int cam = -1;
    int toggleAt = 0;          // toggle=N: Speed Blur, Soft Shadows and Smooth Edges off N s after the ride starts, on 2 s later              // cam=N: the ride camera (0 head, 1 chase, 2 far chase) once riding          // psp: a race on the first MTX Racing Track (the PSP import)         // race: an exhibition race at Los Angeles           // sx: the test ride at Los Angeles (Supercross) instead of Travis Compound       // nomask: Speed Blur without the riders' stencil (timing test)       // drawprobe=N: log one riding frame's world draws N s in (rider_mask.cpp)
    int blurDebug = 0;            // blurdebug: the picture shows how much the streaks cover it (white = all)      // flatcut: the blur mask's ground cut level (no slope)     // blurlite: Speed Blur at its light level from the start
    bool keyPrompts = false;   // keys: keyboard key names instead of controller icons (ButtonPrompts=keyboard, not saved)
};
extern TestMode g_test;

void TestRead();                                  // first thing at load (before the log opens)
void TestStart();                                 // after the patches: quit timer, sound mute
bool TestPad(int player, PadState& s);            // test mode: the virtual controller's state
void TestTracePad(unsigned char* pad);            // player 1's pad packet, every frame (game thread)
void TestBikeTick(uintptr_t bp);                  // player 1's bike physics object, every physics tick (game thread)
void TestPlaceWindow(HWND w, UINT cw, UINT ch);   // off-screen, no activation
HWND WINAPI TestCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                HWND parent, HMENU menu, HINSTANCE inst, LPVOID param);
extern decltype(&CreateWindowExA) g_realCreateWindowExA;
