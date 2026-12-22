#pragma once
#include <cstdint>

// Virtual device layout presented to the game (DIJOYSTATE2):
//   lX/lY = left stick, lRx/lRy = right stick, lZ/lRz = LT/RT (also buttons 6/7), POV = d-pad.
enum VirtualButton {
    VBTN_A, VBTN_B, VBTN_X, VBTN_Y, VBTN_LB, VBTN_RB, VBTN_LT, VBTN_RT,
    VBTN_BACK, VBTN_START, VBTN_L3, VBTN_R3, VBTN_GUIDE, VBTN_TOUCHPAD,
    VBTN_DUP, VBTN_DDOWN, VBTN_DLEFT, VBTN_DRIGHT,
    VBTN_COUNT
};
const char* VirtualButtonName(int b);

enum class PadKind { None, Xbox, DualShock4, DualSense, Switch, Other, DualShock3 };

struct PadState {
    bool connected = false;
    PadKind kind = PadKind::None;
    float lx = 0, ly = 0, rx = 0, ry = 0;   // -1..1, +y = down (DirectInput convention)
    float lt = 0, rt = 0;                   // 0..1
    uint32_t buttons = 0;                   // bit per VirtualButton
    // Motion sensors ([Controls] GyroSteering on and the controller has them): how far the controller is
    // turned like a steering wheel, in degrees from level; + = right side down (steer right).
    bool tiltValid = false;
    float tilt = 0;
};

constexpr int kMaxPlayers = 2;

void PadsStart();           // spawns the SDL thread (idempotent)
void PadsStop();
PadState PadsGet(int player);
// Game force feedback per player: heavy = low-frequency motor, light = high-frequency motor (0..1).
void PadsSetGameRumble(int player, float heavy, float light);
int PadsVirtualCount();     // number of virtual devices to expose to the game
// [Xbox] ImpulseTriggers switched on while running: restarts the controller thread if SDL needs other backends.
void PadsApplyTriggerSetting();
// Settings menu colour preview: the lightbar of that pad kind shows rgb (over the bike colour and the Off switch)
// while a Lightbar Color option is being changed. rgb = 0xFFFFFFFF ends the preview.
void PadsSetLedPreview(PadKind kind, unsigned rgb);

// Controller disconnect popup (unplug.cpp): a controller a player was using went away and none takes its place.
struct PadsLost {
    unsigned seq = 0;          // +1 per such disconnect
    unsigned long active = 0;  // GetTickCount of that controller's last input
};
PadsLost PadsLastLost();
int PadsConnectedCount();

// Gyro steering: left stick value (-1..1) for a controller tilt in degrees ([Controls] GyroSensitivity / GyroDeadzone).
float GyroSteerValue(float tiltDegrees);
