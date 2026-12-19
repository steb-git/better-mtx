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
