// Photo mode (user 2026-12-20; laid out after Forza Horizon's, in the game's own menu style): Pause menu > Photo Mode.
//  * The game stays paused and time is frozen (particles hang in the air: photo_engine.cpp).
//  * The settings are a game menu page on the left (QB from tools\menu_settings.py: tabs Camera / Lens / Effects,
//    the game's option rows, sliders from its bike shop stat bars, its title and help bars, its slide-in). The game
//    gets only the d-pad / arrow keys and Back while it is up (PhotoMenuPad); everything else is read here.
//  * Camera: Orbit (default; around the bike) or Free (flies anywhere).
//  * Motion blur as in Forza: the camera pans with the bike during the exposure, so the rider stays sharp and the
//    world smears along the bike's travel (by its speed before the pause and the depth buffer: photo_fx.cpp).
//  * Photo: the filtered 3D picture at the game's full render resolution, PNG in Pictures\MTX Mototrax Captures.
//  * Watermark (its own tab), with a white frame round the picture: the MTX Mototrax or Better MTX logo, small, in a corner, in colour or grey
//    (photo_logo.cpp, drawn by photo_fx.cpp after the filters, so it is in the photo).
//  * A photo plays the starting gate, the game's "go to the race" sound and the PDA's email sound (mtxe_photo_shutter).
//  * Rider Pose (Camera tab): the frozen rider in a held trick's loop animation; put back as it was on the way out
//    (see "rider pose" below).
// Controller: LB / RB tabs, d-pad settings, A photo, Y hide, X reset camera, L3 move speed, B back.
//   Orbit: left stick around the bike, right stick look, LT / RT farther / closer.
//   Free: left stick move, right stick look, LT / RT down / up.
// Keyboard: Tab / Shift+Tab tabs, arrows settings, Space / Enter photo, H hide, R reset, C speed, Esc back, Z / X or
//   the wheel zoom, right mouse button + mouse turn, M: the mouse turns the camera without a button / works the page. Orbit: WASD around the bike, Q / E farther / closer.
//   Free: WASD move, Q / E down / up, Shift faster, Ctrl slower.
#include "photo_mode.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "brightness.h"
#include "../fps/fps.h"
#include "camera.h"
#include "config.h"
#include "keys.h"
#include "dirt.h"
#include "lighting.h"
#include "log.h"
#include "mouse.h"
#include "net_riders.h"
#include "terrain.h"
#include "pads.h"
#include "patches.h"
#include "photo_engine.h"
#include "photo_fx.h"
#include "photo_save.h"
#include "photo_ui.h"
#include "ride_blur.h"
#include "test.h"
#include "vignette.h"

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kMaxOrbit = 12000.0f;   // how far round the rider: 1000 ft (game units are inches). The free camera goes anywhere (user 2026-12-30)

// ---- script parameter access (as settings_menu.cpp) ---------------------------------------------------------
using GetChecksum_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, uint32_t* out, int required);
using GetInteger_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, int* out, int required);
using AddInteger_t = void(__fastcall*)(void* cstruct, void* edx, uint32_t name, int value);
using AddFloat_t = void(__fastcall*)(void* cstruct, void* edx, uint32_t name, float value);
using AddChecksum_t = void(__fastcall*)(void* cstruct, void* edx, uint32_t name, uint32_t value);
const GetChecksum_t GetChecksum = (GetChecksum_t)0x411100;
const GetInteger_t GetInteger = (GetInteger_t)0x410D80;
const AddInteger_t AddInteger = (AddInteger_t)0x4121B0;
const AddFloat_t AddFloat = (AddFloat_t)0x4122A0;
const AddChecksum_t AddChecksum = (AddChecksum_t)0x412390;

uint32_t Crc(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)tolower((unsigned char)*s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c;
}
void* ScriptParams(void* script) { return script ? *(void**)((uint8_t*)script + 0x14) : nullptr; }

// ---- settings (list indexes; names and list lengths as PHOTO_PAGES in tools\menu_settings.py) --------------------
enum Opt { O_Mode, O_Zoom, O_Tilt, O_Speed, O_Focus, O_FocusOn, O_FocusSize, O_Motion, O_Lines, O_Filter, O_Exposure,
           O_Contrast, O_Saturation, O_Vignette, O_TopShade, O_Grain, O_Letterbox, O_BgBlur, O_WmStyle, O_WmLogo, O_WmCorner, O_Frame, O_Pose, O_Rider, O_COUNT };
struct Def { const char* name; int count, def; };
const Def kDefs[O_COUNT] = {
    {"pm_mode", 2, 0},          // Orbit / Free
    {"pm_zoom", 23, 14},        // field of view 10..120 degrees, 5 a step (default replaced by the game's at entry)
    {"pm_tilt", 19, 9},         // roll -45..45 degrees, 5 a step
    {"pm_speed", 3, 1},         // Slow / Normal / Fast
    {"pm_focus", 11, 0},
    {"pm_focus_on", 2, 0},      // Rider / Centre
    {"pm_focus_size", 10, 3},   // 1..10
    {"pm_motion", 11, 0},       // shutter n/120 s
    {"pm_lines", 11, 0},
    {"pm_filter", 10, 0},
    {"pm_exposure", 21, 10},    // -2..2 EV
    {"pm_contrast", 21, 10},    // 50..150 %
    {"pm_saturation", 21, 10},  // 0..200 %
    {"pm_vignette", 11, 0},     // the race vignette's sides: 5 = the ride's (strength n x 0.11)
    {"pm_top_shade", 11, 0},    // the race vignette's top shade: 5 = the ride's (n x 0.134)
    {"pm_grain", 11, 0},
    {"pm_letterbox", 2, 0},
    {"pm_bg_blur", 11, 0},     // background blur: the panning smear without the bike's speed
    {"pm_wm_style", 3, 0},     // watermark: None / Full Color / Monochrome
    {"pm_wm_logo", 2, 0},      // MTX Mototrax / Better MTX
    {"pm_wm_corner", 4, 3},    // Top Left / Top Right / Bottom Left / Bottom Right
    {"pm_frame", 3, 0},        // white frame: None / Thin / Thick (user 2026-12-21)
    {"pm_pose", 34, 0},        // rider pose: None, then kPoseAnims (user 2026-12-21)
    {"pm_rider", 2, 0},        // Show / Hide: the player's rider left out of the picture, the bike stays (RiderBody)
};
// Rider poses: held tricks' loop animations (scripts\MotoX\Motox_Trick_Defs.qb aLoop), in the order of PHOTO_POSES
// in tools\menu_settings.py (its names).
const char* const kPoseAnims[] = {
    nullptr, "motox_SuperMan_Loop", "motox_SuperManDoubleGrab_Loop", "motox_SuperManSeatGrabOneHanded_Loop",
    "motox_SuperManSeatGrabOneHandedSwitch_Loop", "motox_CanCan_Loop", "motox_SuperCanCan_Loop",
    "motox_SuicideCanCan_Loop", "motox_NoFootedCanCan_Loop", "motox_DiscoCan_Loop", "motox_NacNac_Loop",
    "motox_9oclockNacNac_Loop", "motox_ShowStopper_Loop", "motox_HeelClicker_Loop", "motox_DoubleHeelClicker_Loop",
    "motox_CliffHanger_Loop", "motox_HeartAttack_Loop", "motox_DoubleGrabHeartAttack_Loop", "motox_LazyBoy_Loop",
    "motox_Coffin_Loop", "motox_DeadBody_Loop", "motox_KissOfDeath_Loop", "motox_Tsunami_Loop", "motox_IndianAir_Loop",
    "motox_FlatLiner_Loop", "motox_Scorpion_Loop", "motox_Excutioner_Loop", "motox_FenderGrab_Loop",
    "motox_Stripper_Loop", "motox_Cordova_Loop", "motox_Helicopter_Loop", "motox_BarHop_Loop", "motox_Shaolin_Loop",
    "motox_SidewaySeatGrab_Loop",
};
constexpr int kPoseCount = sizeof kPoseAnims / sizeof *kPoseAnims;
static_assert(kPoseCount == 34, "pm_pose's count");
const char* kPages[] = {"camera", "lens", "effects", "watermark"};
constexpr int kPageCount = 4;
uint32_t g_key[O_COUNT];
int g_val[O_COUNT];
bool g_valInit = false;
// The ride's effects preset on the way in (user 2026-12-21: "if i go to photo mode, the effects are gone. Can you make
// them appear but pre-tweaked so the user can turn off the effects in the panel as they wish"): Speed Blur as Motion
// Blur (Low 1/120 s, Medium 1/80, High 1/50: 3, 4, 5 = 1/133, 1/75, 1/48 s), the race vignette as Vignette / Top Shade.
// A value the player changed from the preset is theirs and kept next time; one left as it was follows the settings.
int g_preset[O_COUNT];
void ApplyRidePresets() {
    const int blur = RideBlurChosen(), vig = VignetteChosen();
    const int want[3][2] = {{O_Motion, blur > 0 ? std::max(1, (int)std::lround(4 * std::sqrt(blur / 10.0f))) : 0},   // 10 -> 4; its exposure goes with the square
{O_Vignette, (vig & 1) ? 5 : 0},
                            {O_TopShade, (vig & 2) ? 5 : 0}};
    for (const auto& w : want) {
        if (g_val[w[0]] == g_preset[w[0]]) g_val[w[0]] = w[1];
        g_preset[w[0]] = w[1];
    }
    Log("photo mode: the ride's effects: Motion Blur %d, Vignette %d, Top Shade %d (Speed Blur %d, race vignette %d)",
        g_val[O_Motion], g_val[O_Vignette], g_val[O_TopShade], blur, vig);
}

// Colour filter matrices (rgb rows + offset).
void FilterMatrix(int f, float m[3][4]) {
    const float id[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    std::memcpy(m, id, sizeof id);
    auto luma = [&](float k, float o) { for (auto* r : {m[0], m[1], m[2]}) { r[0] = 0.299f * k; r[1] = 0.587f * k; r[2] = 0.114f * k; r[3] = o; } };
    auto sat = [&](float s) {
        const float L[3] = {0.299f, 0.587f, 0.114f};
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) m[i][j] = (1 - s) * L[j] + (i == j ? s : 0);
    };
    switch (f) {
    case 1: luma(1, 0); break;                                                  // black & white
    case 2: { const float s[3][4] = {{0.393f, 0.769f, 0.189f, 0}, {0.349f, 0.686f, 0.168f, 0}, {0.272f, 0.534f, 0.131f, 0}};
              std::memcpy(m, s, sizeof s); break; }                             // sepia
    case 3: { const float s[3][4] = {{0.85f, 0.12f, 0.03f, 0.05f}, {0.06f, 0.82f, 0.08f, 0.03f}, {0.08f, 0.14f, 0.62f, 0.06f}};
              std::memcpy(m, s, sizeof s); break; }                             // vintage (faded, warm)
    case 4: sat(1.45f); break;                                                  // vivid
    case 5: m[0][0] = 0.88f; m[1][1] = 0.98f; m[2][2] = 1.12f; m[2][3] = 0.02f; break;   // cold
    case 6: m[0][0] = 1.10f; m[1][1] = 1.00f; m[2][2] = 0.84f; m[0][3] = 0.02f; break;   // warm
    case 7: luma(1.25f, -0.12f); break;                                         // noir (hard black & white)
    case 8: for (int i = 0; i < 3; ++i) { m[i][i] = 0.78f; m[i][3] = 0.10f; } break;    // faded
    case 9: { const float s[3][4] = {{1.12f, 0.06f, 0, 0.03f}, {0.04f, 0.92f, 0, 0}, {0, 0.05f, 0.72f, 0.04f}};
              std::memcpy(m, s, sizeof s); break; }                             // sunset
    }
}

// ---- state ----------------------------------------------------------------------------------------------
bool g_active = false;
bool g_hidden = false;
bool g_enterPending = false, g_exitPending = false;
bool g_capture = false;        // photo next frame
bool g_captureFrame = false;   // this frame's picture becomes the photo: the game's 2D drawing is left out
bool g_captureUi = false;      // background test: this photo keeps the game's 2D (the settings page)
bool g_testRun = false;        // background test (photo=N): started on the menu demo, not from the pause menu
bool g_debugDepth = false;     // background test: the depth buffer as stripes
uint32_t g_testPad = 0;        // background test: PhotoMenuPad bits held
bool g_backLatch = false;      // the Back press that showed the page again isn't passed on (it would leave)
// Reset asks first (user 2026-12-21: "add a confirmation before pressing reset"): X / R puts "reset the camera?" up
// with the help bar as yes / no; A / Space / Enter / R (or X again) resets, B / Esc / Backspace cancels (and isn't
// passed on to the menu, which would leave). The menu gets no d-pad meanwhile; after 6 s it cancels by itself.
bool g_resetAsk = false;
float g_resetAskT = 0;
// A network game can't be paused: photo mode there goes on with the ride (user 2026-12-29: "a photo mode but while the game is moving"). The orbit camera
// goes with the rider, the free one stands where it is put; no poses (the riding animation goes on).
bool g_live = false;
float g_liveGone = 0;           // how long the page has been gone (the host began a race: every menu closes)
bool g_releasing = false;
unsigned g_lastHeld = 0;
DWORD g_releasedAt = 0;
void HoldInput() { g_releasing = true; g_lastHeld = FpsTickCount(); g_releasedAt = GetTickCount(); if (g_test.on && g_test.stuck) KeysTestDown(VK_MENU); }
CamPose g_pose, g_start;
float g_target[3];             // the orbit's centre (the rider's middle) and the free camera's tether
bool g_nearRider = false;
float g_fov = 80, g_startFov = 80;
float g_orbYaw = 0, g_orbPitch = 0, g_orbDist = 200, g_lookYaw = 0, g_lookPitch = 0;
bool g_haveVel = false;
float g_vel[3] = {};           // the bike's velocity before the pause (inches / s)
int g_page = -1;               // the settings page shown (MTXE_PhotoPage), -1 none
bool g_cameraRowsStale = false;
bool g_captureFailed = false;
float g_refreshWait = 0;
float g_flash = 0;
unsigned g_saveSeq = 0;
int g_rideIndex = -1;          // the ride camera when photo mode started
bool g_shutter = false;         // a photo was taken: its sounds play on the game thread (PhotoTick)
int g_pageStyle = -1;          // prompt style the page was made with (PromptStyle), -1 none
float g_styleWait = 0;         // how long the prompts have differed from the page's
LARGE_INTEGER g_freq{}, g_last{};

// the mouse (user 2026-12-30: "a key to switch between mouse control or mouse as button control")
bool g_mouseCam = false;       // it moves the camera; else its pointer works the page
enum { kClickPhoto = 1, kClickHide = 2, kClickReset = 4, kClickYes = 8, kClickNo = 16, kClickBack = 32 };
unsigned g_clicked = 0;        // on the help bar, until Input
bool Clicked(unsigned b) { const bool is = g_clicked & b; g_clicked &= ~b; return is; }

// input edges
uint32_t g_prevButtons = 0;
bool g_prevKeys[256];
bool PadHeld(const PadState& s, int b) { return s.connected && (s.buttons >> b & 1); }
bool PadPressed(const PadState& s, int b) { return PadHeld(s, b) && !(g_prevButtons >> b & 1); }
bool KeyPressed(int vk) { return KeyHeld(vk) && !g_prevKeys[vk]; }
float Dead(float v, float d = 0.15f) { return std::fabs(v) < d ? 0.0f : (v - std::copysign(d, v)) / (1 - d); }
PadState Pad() {
    PadState s = PadsGet(0);
    return s.connected ? s : PadsGet(1);
}

int ZoomIndex(float fov) { return std::clamp((int)std::lround((fov - 10.0f) / 5.0f), 0, kDefs[O_Zoom].count - 1); }
float SpeedK() { const float k[3] = {0.45f, 1.0f, 2.2f}; return k[std::clamp(g_val[O_Speed], 0, 2)]; }

// ---- orbit camera -------------------------------------------------------------------------------------------
void Forward(float yaw, float pitch, float f[3]) {   // as camera.cpp's PoseToCamera
    f[0] = -std::sin(yaw) * std::cos(pitch);
    f[1] = std::sin(pitch);
    f[2] = std::cos(yaw) * std::cos(pitch);
}

// Orbit values that put the camera where the pose is, looking where it looks.
void OrbitFromPose() {
    const float d[3] = {g_pose.pos[0] - g_target[0], g_pose.pos[1] - g_target[1], g_pose.pos[2] - g_target[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1.0f) { g_orbYaw = g_pose.yaw; g_orbPitch = -0.2f; g_orbDist = 200; }
    else {
        g_orbPitch = std::asin(std::clamp(-d[1] / len, -1.0f, 1.0f));
        g_orbYaw = std::atan2(d[0] / len, -d[2] / len);
        g_orbDist = std::clamp(len, 40.0f, kMaxOrbit);
    }
    auto wrap = [](float a) { while (a > kPi) a -= 2 * kPi; while (a < -kPi) a += 2 * kPi; return a; };
    g_lookYaw = std::clamp(wrap(g_pose.yaw - g_orbYaw), -0.7f, 0.7f);
    g_lookPitch = std::clamp(g_pose.pitch - g_orbPitch, -0.5f, 0.5f);
}

void OrbitApply() {
    // not below the bike's middle by more than 30 in (the ground), never straight down
    const float maxPitch = std::asin(std::min(1.0f, 30.0f / g_orbDist));
    g_orbPitch = std::clamp(g_orbPitch, -1.45f, maxPitch);
    if (g_orbYaw > kPi) g_orbYaw -= 2 * kPi;
    if (g_orbYaw < -kPi) g_orbYaw += 2 * kPi;
    float f[3];
    Forward(g_orbYaw, g_orbPitch, f);
    for (int i = 0; i < 3; ++i) g_pose.pos[i] = g_target[i] - f[i] * g_orbDist;
    g_pose.yaw = g_orbYaw + g_lookYaw;
    g_pose.pitch = std::clamp(g_orbPitch + g_lookPitch, -1.53f, 1.53f);
}

void ResetCamera() {
    g_pose = g_start;
    g_fov = g_startFov;
    g_val[O_Zoom] = ZoomIndex(g_fov);
    g_val[O_Tilt] = kDefs[O_Tilt].def;
    OrbitFromPose();
    g_cameraRowsStale = true;
}

// ---- rider pose (user 2026-12-21: poses as in Mario Kart World's photo mode) ------------------------------------
// The paused rider plays a held trick's loop: mtxe_photo_pose runs skater:PlayAnim (cycle, no blend), then the
// rider's animation component is updated by hand (the game updates no objects while paused) so the pose shows.
// Leaving (or None) puts back what the rider was playing: the riding code drives its lean animation's time and
// never plays it again (it only checks it's one of its riding animations, 0x4AD1A0). So the animation is started
// again on the way out the way the riding code started it (its last call to the play function, remembered by
// photo_engine.cpp; the channel's controllers depend on those arguments: a script PlayAnim made 2 of the riding
// channel's 3), without a blend, and the channel's fields (time, range, loop, speed) and the component's blend state
// saved before the first pose are copied into the new channel, then one update. (A play without a blend frees the
// component's channels and makes a new one: test 2026-12-21, rider mid-blend at speed.)
// Rider object: [[0x6D2C28]+0x4D8]. GetComponent 0x41C8E0 thiscall(type crc). Animation component: Update = vtable +4;
// channel list head +0x20, first channel +0x2C (its vtable at +0, anim crc +0x30, start / time / end +0x14..+0x1C,
// its controllers +0x38..+0x40 and their count +0x48 belong to the new channel: not copied).
uint32_t g_poseAnim = 0;     // for MTXE_PhotoPoseAnim
int g_poseShown = 0;         // the pose on the rider (0 none)
struct AnimSave {
    bool saved = false;
    uint8_t *obj, *comp;
    void* chVt;
    uint32_t anim;
    RiderPlay play;          // how it was started (play.comp null: not known, started again by PlayAnim)
    uint8_t chHead[0x38 - 0x14], chTail[0x60 - 0x4C];
    uint8_t compBytes[0x50 - 0x34];
} g_animSave;

uint8_t* RiderAnimComp(uint8_t** objOut = nullptr) {
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    uint8_t* obj = skate ? PlayerRider() : nullptr;
    if (objOut) *objOut = obj;
    if (!obj) return nullptr;
    static const uint32_t kAnimation = Crc("animation");
    return ((uint8_t*(__thiscall*)(void*, uint32_t))0x41C8E0)(obj, kAnimation);
}
uint8_t* AnimChannel(uint8_t* comp) {
    uint8_t* ch = comp ? *(uint8_t**)(comp + 0x2C) : nullptr;
    return ch && *(int32_t*)(ch + 4) != -1 ? ch : nullptr;
}
uint32_t RiderAnim() {
    uint8_t* ch = AnimChannel(RiderAnimComp());
    return ch ? *(uint32_t*)(ch + 0x30) : 0;
}
int RiderAnimLayers() {   // background test: the channel's controller count
    uint8_t* ch = AnimChannel(RiderAnimComp());
    return ch ? *(int*)(ch + 0x48) : -1;
}
void AnimUpdate(uint8_t* comp) { (*(void(__thiscall**)(void*))(*(uint8_t**)comp + 4))(comp); }

void PoseRestore() {
    AnimSave& s = g_animSave;
    if (!s.saved) return;
    s.saved = false;
    uint8_t* obj;
    uint8_t* comp = RiderAnimComp(&obj);
    if (obj != s.obj || comp != s.comp) { Log("photo mode: the rider changed under the pose, not put back"); return; }
    if (s.play.comp) EngineReplayRiderAnim(s.play);
    else { g_poseAnim = s.anim; EngineRunScript("mtxe_photo_pose"); }
    uint8_t* ch = AnimChannel(comp);
    if (!ch || *(uint32_t*)(ch + 0x30) != s.anim || *(void**)ch != s.chVt) {
        Log("photo mode: the rider's animation %08X didn't play again (%08X)", s.anim, ch ? *(uint32_t*)(ch + 0x30) : 0);
        return;
    }
    std::memcpy(ch + 0x14, s.chHead, sizeof s.chHead);
    std::memcpy(ch + 0x4C, s.chTail, sizeof s.chTail);
    std::memcpy(comp + 0x34, s.compBytes, sizeof s.compBytes);
    AnimUpdate(comp);
    Log("photo mode: rider animation put back (%08X at %.2f s, %s, %d layers)", s.anim, *(float*)(ch + 0x18),
        s.play.comp ? "as the game started it" : "by PlayAnim", *(int*)(ch + 0x48));
}

// Rider: Hide (user 2026-12-21: "hide the rider but bike intact"). The rider and most of the bike are one skinned
// model, so the draws can't be told apart; the game's own parts switch is used instead: MotoXCamera.qb's
// HideRiderBody turns off (switchoffatomic) every part of master_editable_list (MotoxCAS_Parts.qb), bike parts
// included; mtxe_photo_rider_hide / _show (menu_settings.py) do the same but skip the parts marked is_bike_part.
bool g_riderHidden = false;
void RiderBody(bool hide) {
    if (hide == g_riderHidden) return;
    g_riderHidden = hide;
    EngineRunScript(hide ? "mtxe_photo_rider_hide" : "mtxe_photo_rider_show");
    // paused, the game updates no objects: the model component applies the switched parts in its update (as the
    // animation component for the poses), so one update by hand
    uint8_t* obj = nullptr;
    RiderAnimComp(&obj);
    static const uint32_t kModel = Crc("model");
    uint8_t* model = obj ? ((uint8_t*(__thiscall*)(void*, uint32_t))0x41C8E0)(obj, kModel) : nullptr;
    if (model) AnimUpdate(model);
    Log("photo mode: rider %s%s", hide ? "hidden (bike kept)" : "shown", model ? "" : " (no model component)");
}

void PoseShow(int i) {
    g_poseShown = i;
    if (i <= 0 || i >= kPoseCount) { PoseRestore(); return; }
    uint8_t* obj;
    uint8_t* comp = RiderAnimComp(&obj);
    uint8_t* ch = AnimChannel(comp);
    if (!g_nearRider || !comp || !ch) { Log("photo mode: no rider to pose"); return; }
    AnimSave& s = g_animSave;
    if (!s.saved) {
        s.obj = obj; s.comp = comp; s.chVt = *(void**)ch; s.anim = *(uint32_t*)(ch + 0x30);
        std::memcpy(s.chHead, ch + 0x14, sizeof s.chHead);
        std::memcpy(s.chTail, ch + 0x4C, sizeof s.chTail);
        if (!EngineLastRiderPlay(s.play) || s.play.comp != comp || s.play.args[0] != s.anim) s.play = RiderPlay{};
        if (g_test.on) {
            const uint32_t* a = s.play.args;
            Log("photo mode: rider anim %08X, %d layers; started %s (%08X net %u from %.2f to %.2f loop %u blend %.2f speed %.2f flags %08X)",
                s.anim, *(int*)(ch + 0x48), s.play.comp ? "by the game" : "unknown", a[0], a[1], *(float*)&a[2],
                *(float*)&a[3], a[4], *(float*)&a[5], *(float*)&a[6], a[7]);
        }
        std::memcpy(s.compBytes, comp + 0x34, sizeof s.compBytes);
        s.saved = true;
    }
    g_poseAnim = Crc(kPoseAnims[i]);
    EngineRunScript("mtxe_photo_pose");
    if (RiderAnim() != g_poseAnim) { Log("photo mode: pose %d (%s) didn't play", i, kPoseAnims[i]); return; }
    AnimUpdate(comp);
}

PromptStyle Style() {
    switch (PromptStyleNow()) {
    case 0: return PromptStyle::Keyboard;
    case 2: return PromptStyle::PlayStation;
    default: return PromptStyle::Xbox;
    }
}

void Enter() {
    if (!EngineGamePaused() && !g_testRun && !NetGame()) { Log("photo mode: the game isn't paused, not started"); return; }
    if (!CameraRead(g_start)) { Log("photo mode: no camera to start from"); return; }
    if (!g_valInit) {
        for (int s = 0; s < O_COUNT; ++s) { g_val[s] = kDefs[s].def; g_key[s] = Crc(kDefs[s].name); }
        g_valInit = true;
    }
    g_start.roll = 0;
    g_fov = std::clamp(g_start.hfov, 10.0f, 120.0f);
    g_start.hfov = g_startFov = g_fov;
    g_val[O_Zoom] = ZoomIndex(g_fov);
    g_val[O_Tilt] = kDefs[O_Tilt].def;
    g_val[O_Pose] = g_poseShown = 0;   // the rider as they were
    g_val[O_Rider] = 0;                 // and shown
    ApplyRidePresets();
    g_animSave.saved = false;
    g_pose = g_start;
    // the orbit goes round the rider's middle; if the rider isn't near (a menu scene), round a point ahead
    float rider[3], rd = 1e9f;
    if (CameraRiderPos(rider)) {
        const float d[3] = {rider[0] - g_start.pos[0], rider[1] - g_start.pos[1], rider[2] - g_start.pos[2]};
        rd = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    }
    g_nearRider = rd <= 3000.0f;
    if (g_nearRider) { g_target[0] = rider[0]; g_target[1] = rider[1] + 35.0f; g_target[2] = rider[2]; }
    else {
        float f[3];
        Forward(g_start.yaw, g_start.pitch, f);
        for (int i = 0; i < 3; ++i) g_target[i] = g_start.pos[i] + f[i] * 300.0f;
    }
    g_haveVel = g_nearRider && CameraRiderVelocity(g_vel);
    OrbitFromPose();
    g_hidden = g_backLatch = g_resetAsk = false;
    g_clicked = 0;
    g_capture = g_captureFrame = g_captureUi = false;
    g_flash = 0;
    g_shutter = false;
    g_saveSeq = PhotoLastSave().seq;
    g_exitPending = false;
    g_cameraRowsStale = false;
    // buttons / keys still down from choosing the menu item don't count as presses
    PadState s = Pad();
    g_prevButtons = s.connected ? s.buttons : 0;
    for (int vk = 0; vk < 256; ++vk) g_prevKeys[vk] = KeyHeld(vk);
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_last);
    g_live = NetGame() && !EngineGamePaused();
    g_liveGone = 0;
    if (!g_live) EngineFreezeTime(true);
    CameraSetOverride(&g_pose);
    // head camera: the game hides the rider's body for it; show it while the photo camera flies around
    g_rideIndex = CameraRideIndex();
    if (g_rideIndex == 0) CameraSetRideIndex(1);
    g_active = true;
    const float sp = std::sqrt(g_vel[0] * g_vel[0] + g_vel[1] * g_vel[1] + g_vel[2] * g_vel[2]);
    if (g_live) Log("photo mode: a network game, the ride goes on");
    Log("photo mode: on (camera at %.0f %.0f %.0f, field of view %.0f; rider %s; bike speed %s %.0f in/s)", g_pose.pos[0],
        g_pose.pos[1], g_pose.pos[2], g_pose.hfov, g_nearRider ? "near" : "not near, orbiting a point ahead",
        g_haveVel ? "" : "unknown", sp);
}

void Leave() {
    PoseShow(0);
    RiderBody(false);
    g_resetAsk = false;
    g_active = g_live = false;
    g_page = -1;
    CameraSetOverride(nullptr);
    EngineFreezeTime(false);
    if (g_rideIndex == 0) CameraSetRideIndex(0);
    PhotoFxRelease();
    PhotoUiRelease();
    g_testRun = false;
    g_debugDepth = false;
    Log("photo mode: off");
}

// The ride goes on. False: over (the page or the rider is gone).
bool LiveStep(float dt) {
    g_liveGone = NetMenuOpen() ? 0 : g_liveGone + dt;
    float r[3];
    if (!NetGame() || g_liveGone > 2 || !CameraRiderPos(r)) { Log("photo mode: the menu closed under it, ending"); return false; }
    return true;
}
// The camera's centre goes with the rider, once the game has moved him for this picture (before that he would tremble in it).
void LiveFollow() {
    static double was = 0;
    const float dt = std::clamp((float)(CameraGameClock() - was), 0.0f, 0.1f);
    was = CameraGameClock();
    float r[3];
    if (!g_nearRider || !CameraRiderPos(r)) return;
    const float to[3] = {r[0], r[1] + 35.0f, r[2]};
    float step[3];
    for (int i = 0; i < 3; ++i) step[i] = to[i] - g_target[i];
    const bool jump = std::fabs(step[0]) + std::fabs(step[1]) + std::fabs(step[2]) > 400;   // put back on the track
    for (int i = 0; i < 3; ++i) {
        g_target[i] = to[i];
        g_start.pos[i] += step[i];   // Reset goes back to the place beside the rider, not to where that was
        if (dt > 0) g_vel[i] = jump ? 0 : g_vel[i] + (step[i] / dt - g_vel[i]) * std::min(dt * 10, 1.0f);
    }
    g_haveVel = true;
    if (g_val[O_Mode] == 0) OrbitApply();
    CameraSetOverride(&g_pose);
}

void SwitchPage(int dir) {
    if (g_page < 0) return;
    g_page = (g_page + dir + kPageCount) % kPageCount;
    EngineRunScript((std::string("mtxe_photo_tab_") + kPages[g_page]).c_str());
}

// Background test (photo=N): N s in, photo mode on the menu demo with its settings page: photos of the page
// (Camera tab, then Lens), an orbit, the depth buffer, the panning motion blur (with a made-up speed when the
// rider's isn't known), then effects; then out. Photos go into the game folder's BetterMTX-test-photos.
// Background test with ride=R photo=P: a Free Ride at Travis Compound from the main menu at R s, gas from P-5 s, the
// real pause (Start) at P-1, Photo Mode at P on the paused game, seen from the side; poses (photos), back to None,
// out, the ride resumed for 2 s, paused, Photo Mode again: the rider rides normally again (photo, the anim logged).
LONG CALLBACK TestCrashVeh(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO)
        return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT* c = e->ContextRecord;
    const DWORD* sp = (const DWORD*)c->Esp;
    Log("test: exception %08X at %08X (address %08X) eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X",
        code, c->Eip, (DWORD)e->ExceptionRecord->ExceptionInformation[1], c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp);
    char buf[512] = "";
    int n = 0;
    auto where = [](DWORD a, char (&out)[80]) {   // module + offset
        HMODULE m = nullptr;
        char path[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)a, &m) && m)
            GetModuleFileNameA(m, path, MAX_PATH);
        else return false;
        const char* s = std::strrchr(path, '\\');
        sprintf_s(out, "%.60s+%X", s ? s + 1 : path, a - (DWORD)(uintptr_t)m);
        return true;
    };
    char mod[80] = "?";
    where(c->Eip, mod);
    Log("test:   in %s, thread %lu", mod, GetCurrentThreadId());
    for (int i = 0; i < 40 && n < 480; ++i) {
        const DWORD v = sp[i];
        if (v >= 0x401000 && v < 0x620000) n += sprintf_s(buf + n, sizeof buf - n, " %08X", v);
        else if (n < 400 && where(v, mod)) n += sprintf_s(buf + n, sizeof buf - n, " %s", mod);
    }
    Log("test: return addresses on the stack:%s", buf);
    LogFlush();
    return EXCEPTION_CONTINUE_SEARCH;
}
void TestStartRide() {
    if (g_test.level[0]) { EngineRunScript((std::string("mtxe_test_ride_") + g_test.level).c_str()); return; }
    EngineRunScript(g_test.fs ? "mtxe_test_freestyle" : g_test.psp ? "mtxe_test_psp_track" : g_test.ghost ? "mtxe_test_ghost" : g_test.race ? "mtxe_test_race_sx" : g_test.sx ? "mtxe_test_free_ride_sx" : "mtxe_test_free_ride");
}
void TestRideStep() {
    static PVOID veh = AddVectoredExceptionHandler(1, &TestCrashVeh);
    (void)veh;
    static DWORD t0 = GetTickCount();
    static int step = 0;
    static uint32_t animBefore = 0;
    const float t = (GetTickCount() - t0) / 1000.0f;
    const float p = (float)g_test.photoAt;
    auto shot = [](const char* what) {
        g_capture = true;
        g_captureUi = false;
        Log("photo test: photo (%s)", what);
    };
    auto pose = [](int i) { g_val[O_Pose] = i; Log("photo test: pose %d", i); };
    if (p <= 0) {   // ride=R alone (Speed Blur tests): the ride, then the gas held from R+16 s to the end
        if (step == 0 && t >= g_test.rideAt) {
            step = 1;
            wchar_t dir[MAX_PATH];
            GetModuleFileNameW(nullptr, dir, MAX_PATH);
            if (wchar_t* s = wcsrchr(dir, L'\\')) *s = 0;
            PhotoSaveSetFolder(std::wstring(dir) + L"\\BetterMTX-test-photos");
            TestStartRide();
            Log("ride test: free ride started");
        }
        if (static bool tapped = false; g_test.race && !tapped && t >= g_test.rideAt + 13) { tapped = true; g_test.startUntil = GetTickCount() + 150; Log("ride test: Start (past the race's intro)"); }
        static int tog = 0;
        if (g_test.toggleAt && tog == 0 && t >= g_test.rideAt + g_test.toggleAt) { tog = 1; g_cfg.speedBlur = 0; g_cfg.softShadows = 0; g_cfg.smoothEdges = false; Log("ride test: blur, shadows, edges off"); }
        if (tog == 1 && t >= g_test.rideAt + g_test.toggleAt + 2) { tog = 2; g_cfg.speedBlur = 10; g_cfg.softShadows = 1; g_cfg.smoothEdges = true; Log("ride test: blur, shadows, edges on"); }
        if (g_test.fs) {   // the freestyle HUD: photos and the pieces' places
            static int k = 0;
            // the score on (as in a freestyle event), then a trick's points flying up to it
            static const struct { float at; const char *shot, *run; } kSteps[] = {
                {17, nullptr, "mtxe_test_fs_score"}, {18, "freestyle score", nullptr}, {18.5f, nullptr, "mtxe_test_fs_trick"},
                {19.5f, "freestyle trick", nullptr}, {20, nullptr, "mtxe_test_fs_land"}, {20.3f, "points flying 1", nullptr},
                {20.65f, "points flying 2", nullptr}, {21, "points flying 3", nullptr}, {22, "freestyle score after", nullptr}};
            if (k < (int)std::size(kSteps) && t >= g_test.rideAt + kSteps[k].at) {
                if (kSteps[k].run) { EngineRunScript(kSteps[k].run); Log("ride test: %s", kSteps[k].run); }
                else { g_test.shot = kSteps[k].shot; g_test.uiDump = true; }
                ++k;
            }
        }
        if (g_test.events) {   // what a race puts over the picture, and the HUD's pieces round it
            static int k = 0;
            static const struct { float at; const char *shot, *run; } kSteps[] = {
                {6, "race: before the start", nullptr}, {20, "race: riding", nullptr}, {21, nullptr, "mtxe_test_holeshot"}, {21.7f, "race: holeshot", nullptr}, {22.6f, "race: holeshot, later", nullptr},
                {27, nullptr, "mtxe_test_race_over"}, {28.5f, "race: finished", nullptr}, {30, "race: finished, later", nullptr}};
            if (k < (int)std::size(kSteps) && t >= g_test.rideAt + kSteps[k].at) {
                if (kSteps[k].run) { EngineRunScript(kSteps[k].run); Log("ride test: %s", kSteps[k].run); }
                else { g_test.shot = kSteps[k].shot; g_test.uiDump = true; }
                ++k;
            }
        }
        if (static bool put = false; g_test.place && !put && t >= g_test.rideAt + 14.5f) { put = true; EngineRunScript("mtxe_test_place"); Log("ride test: beside the pond"); }
        if (step == 2 && g_test.views) {   // view=: here the seconds after the gas for pictures of the ride (x of each)
            static int k = 0;
            if (k < g_test.views && t >= g_test.rideAt + 16 + g_test.view[k][0]) {
                ++k; g_test.shot = "ride";
                CamView c;
                if (CameraView(c)) Log("ride test: seen from view=%.0f:%.0f:%.0f:%.3f:%.3f", c.pos[0], c.pos[1], c.pos[2], std::atan2(-c.fwd[0], c.fwd[2]), std::asin(std::clamp(c.fwd[1], -1.0f, 1.0f)));
            }
        }
        if (step == 1 && t >= g_test.rideAt + 16) {
            step = 2;
            g_test.holdRt = (g_test.cost & 1) || g_test.sweep ? 0.0f : 1.0f;
            if (g_test.cam >= 0) CameraSetRideIndex(g_test.cam);
            float rp[8][3];
            Log("ride test: gas held%s, %d riders", g_test.cam >= 0 ? ", camera set" : "", CameraRiderPositions(rp, 8));
        }
        if (step == 2 && g_test.takeoff) {   // 0.12, 0.3 and 0.6 s after each take-off, and pulling away
            static int of = 0, part = 0, shots = 0;
            static const char* const kNames[] = {"take-off 1", "take-off 2", "take-off 3"};
            static const DWORD kAt[] = {120, 300, 600};
            unsigned long at = 0;
            const int n = DirtTakeoffs(&at);
            if (n != of && shots < 12) { of = n; part = 0; }
            if (of && part < 3 && shots < 12 && GetTickCount() - at >= kAt[part]) { g_test.shot = kNames[part++]; ++shots; Log("ride test: picture %d, take-off %d", shots, of); }
            static int pull = 0;
            if (pull < (g_test.race ? 8 : 3) && t >= g_test.rideAt + (g_test.race ? 19.0f : 16.4f) + 0.7f * pull) { ++pull; g_test.shot = "pulling away"; }
        }
        if (step == 2 && g_test.revAt > 0 && t >= g_test.rideAt + 16 + g_test.revAt) {
            step = 3;
            g_test.holdRt = 0;
            g_test.holdLt = 1.0f;
            Log("ride test: gas let go, LT held (backwards)");
        }
        return;
    }
    if (step == 0 && t >= g_test.rideAt) {
        step = 1;
        wchar_t dir[MAX_PATH];
        GetModuleFileNameW(nullptr, dir, MAX_PATH);
        if (wchar_t* s = wcsrchr(dir, L'\\')) *s = 0;
        PhotoSaveSetFolder(std::wstring(dir) + L"\\BetterMTX-test-photos");
        TestStartRide();
        Log("photo test: free ride started");
    }
    if (step == 1 && t >= p - 5) { step = 2; g_test.holdRt = 1.0f; Log("photo test: gas"); }
    if (step == 2 && t >= p - 1) {
        step = 3;
        g_test.holdRt = 0;
        g_test.startUntil = GetTickCount() + 150;
        Log("photo test: Start (pause)");
    }
    if (step == 3 && t >= p) {
        step = 4;
        g_testRun = true;
        Log("photo test: game paused %d", (int)EngineGamePaused());
        EngineRunScript("mtxe_photo_mode");
    }
    if (g_test.viewOff && !g_test.views) { g_test.views = 1; g_test.view[0][0] = 1e9f; }   // viewoff alone: from where the game looks
    if (g_test.views && step == 4) {   // look with view=...: photos from those places
        static int k = 0;
        static const unsigned kOffs[] = {0, kOffAo, kOffRelief, kOffLooks, kOffLight, kOffEdges};   // viewoff: each view with one thing off in turns
        const int each = g_test.viewOff ? (int)std::size(kOffs) : 1;
        if (k < g_test.views * each * 2 && t >= p + 0.5f + 0.4f * k) {
            const float* w = g_test.view[k / 2 / each];
            if (g_test.viewOff) g_test.off = kOffs[k / 2 % each];
            if (k % 2 == 0) {
                g_val[O_Mode] = 1; g_val[O_Motion] = g_val[O_BgBlur] = 0;
                if (w[0] < 1e8f) {
                    for (int i = 0; i < 3; ++i) g_pose.pos[i] = w[i];
                    g_pose.yaw = w[3]; g_pose.pitch = w[4]; g_pose.hfov = g_fov = 80;
                }
            } else shot("view");
            ++k;
        }
        return;
    }
    if (g_test.look && step == 4) {   // look: from above and zoomed out (user 2026-12-26: "weird pixels when i zoom out"), then the sky
        static int k = 0;
        static CamPose from;
        LevelLight l{};
        LightingLevel(l);
        const float sunYaw = std::atan2(-l.toSun[0], l.toSun[2]), sunPitch = std::asin(std::clamp(l.toSun[1], -1.0f, 1.0f));
        if (k < 16 && t >= p + 0.5f + 0.4f * k) {
            if (k == 0) { from = g_pose; g_val[O_Motion] = g_val[O_BgBlur] = 0; }
            const int i = k / 2;
            if (k % 2 == 0) {
                if (i < 3) { g_orbDist = i == 1 ? 1500.0f : 700.0f; g_orbPitch = i == 2 ? -0.35f : -0.75f; g_orbYaw += 0.8f; OrbitApply(); }
                else { g_val[O_Mode] = 1; g_val[O_Motion] = g_val[O_BgBlur] = 0; g_pose = from; g_pose.pos[1] += g_test.sx || g_test.fs ? 350.0f : 1300.0f; g_pose.yaw = sunYaw + (i == 3 ? 0 : (i - 4) * 1.5708f); g_pose.pitch = i == 3 ? sunPitch * 0.7f : 0.3f; g_pose.hfov = g_fov = 110; }
            } else {
                static const char* n[8] = {"zoomed out", "far out", "low", "at the light", "sky 1 (light's side)", "sky 2", "sky 3", "sky 4"};
                const float w[3] = {g_pose.pos[0] + l.toSun[0] * 5000, g_pose.pos[1] + l.toSun[1] * 5000, g_pose.pos[2] + l.toSun[2] * 5000};
                float u = -1, v = -1;
                CameraProject(w, 16.0f / 9.0f, u, v);
                Log("look test: light %.2f %.2f %.2f at uv %.2f %.2f", l.toSun[0], l.toSun[1], l.toSun[2], u, v);
                shot(n[i]);
            }
            ++k;
        }
        return;
    }
    if (step == 4 && t >= p + 0.5f && t < p + 1.4f) { g_orbYaw += 1.6f / 60; OrbitApply(); }   // round to the side
    if (step == 4 && t >= p + 1.5f) {
        step = 5;
        if (!g_active) { Log("photo test: couldn't start"); step = 99; return; }
        animBefore = RiderAnim();
        Log("photo test: rider anim %08X, %d layers", animBefore, RiderAnimLayers());
        if (uint8_t* ch = AnimChannel(RiderAnimComp()))
            for (int k = 0; k < std::min(3, *(int*)(ch + 0x48)); ++k) {
                uint8_t* l = *(uint8_t**)(ch + 0x38 + 4 * k);
                Log("photo test: layer %d %p vtable %p: %08X %08X %08X %08X %08X %08X", k, l, l ? *(void**)l : nullptr,
                    l ? *(uint32_t*)(l + 4) : 0, l ? *(uint32_t*)(l + 8) : 0, l ? *(uint32_t*)(l + 12) : 0,
                    l ? *(uint32_t*)(l + 16) : 0, l ? *(uint32_t*)(l + 20) : 0, l ? *(uint32_t*)(l + 24) : 0);
            }
        shot("ride, paused, no pose");
    }
    if (step == 5 && t >= p + 2.0f) { step = 6; pose(1); }                        // Superman
    if (step == 6 && t >= p + 2.5f) { step = 7; shot("pose Superman"); }
    if (step == 7 && t >= p + 3.0f) { step = 8; pose(5); }                        // Can Can
    if (step == 8 && t >= p + 3.5f) { step = 9; shot("pose Can Can"); }
    if (step == 9 && t >= p + 4.0f) { step = 10; pose(kPoseCount - 1); }          // the last one
    if (step == 10 && t >= p + 4.5f) { step = 11; shot("the last pose"); }
    if (step == 11 && t >= p + 5.0f) { step = 12; pose(17); g_val[O_Motion] = 6; g_cameraRowsStale = true; }   // the longest name
    if (step == 12 && t >= p + 5.7f) {
        step = 13;
        g_capture = g_captureUi = true;
        Log("photo test: photo (Double Hart Attack, motion blur 6, with the page)");
    }
    if (step == 13 && t >= p + 5.9f) g_val[O_Motion] = 0;
    if (step == 13 && t >= p + 6.0f) { step = 14; g_val[O_Motion] = 0; pose(0); }
    if (step == 14 && t >= p + 6.1f && !g_resetAsk) { g_resetAsk = true; EngineRunScript("mtxe_photo_reset_ask"); }   // the question, in the next photo
    if (step == 14 && t >= p + 6.5f) {
        step = 15;
        shot("pose None again, with the reset question");
        g_captureUi = true;
        Log("photo test: rider anim %08X, before the poses %08X", RiderAnim(), animBefore);
    }
    if (step == 15 && t >= p + 6.8f && g_resetAsk) { g_resetAsk = false; EngineRunScript("mtxe_photo_reset_done"); }
    if (step == 15 && t >= p + 7.0f) { step = 16; pose(9); }                     // left with a pose on: Leave puts it back
    if (step == 16 && t >= p + 7.5f) { step = 17; EngineRunScript("mtxe_photo_back"); Log("photo test: leaving with a pose, as Back does"); }
    if (step == 17 && t >= p + 8.0f) { step = 18; Log("photo test: left, rider anim %08X (%d layers; before %08X)", RiderAnim(), RiderAnimLayers(), animBefore); }
    if (step == 18 && t >= p + 9.0f) { step = 19; g_test.startUntil = GetTickCount() + 150; g_test.holdRt = 1; Log("photo test: Start (resume), gas"); }
    if (step == 19 && t >= p + 11.0f) {
        step = 20;
        g_test.holdRt = 0;
        g_test.startUntil = GetTickCount() + 150;
        Log("photo test: 2 s riding, rider anim %08X (%d layers); Start (pause)", RiderAnim(), RiderAnimLayers());
    }
    if (step == 20 && t >= p + 12.0f) { step = 21; g_testRun = true; EngineRunScript("mtxe_photo_mode"); }
    if (step == 21 && t >= p + 13.0f) { step = 22; g_orbYaw += 1.2f; OrbitApply(); }
    if (step == 22 && t >= p + 13.5f) { step = 23; shot("riding again after the poses"); }
    if (step == 23 && t >= p + 14.0f) { step = 24; g_val[O_Rider] = 1; }   // Rider: Hide
    if (step == 24 && t >= p + 14.5f) { step = 25; shot("rider hidden"); }
    if (step == 25 && t >= p + 15.0f) { step = 26; g_val[O_Rider] = 0; EngineRunScript("mtxe_photo_back"); Log("photo test: leaving"); }
    // after Rider: Hide, riding again: the bike must be back (user 2026-12-21: it stayed gone)
    if (step == 26 && t >= p + 16.0f) { step = 27; g_test.startUntil = GetTickCount() + 150; g_test.holdRt = 1; Log("photo test: Start (resume), gas"); if (g_test.cam == 0) { CameraSetRideIndex(1); Log("photo test: head camera -> chase"); } }
    if (step == 27 && t >= p + 19.0f) { step = 28; g_test.holdRt = 0; g_test.startUntil = GetTickCount() + 150; Log("photo test: Start (pause)"); }
    if (step == 28 && t >= p + 20.0f) { step = 29; g_testRun = true; EngineRunScript("mtxe_photo_mode"); }
    if (step == 29 && t >= p + 21.5f) { step = 30; shot("riding after Rider: Hide, the bike back"); }
    if (step == 30 && t >= p + 22.0f) { step = 31; g_exitPending = true; Log("photo test: leaving"); }
}
void TestStep() {
    if (g_test.on && g_test.rideAt > 0) { TestRideStep(); return; }
    if (!g_test.on || g_test.photoAt <= 0) return;
    static DWORD t0 = GetTickCount();
    static int step = 0;
    const float t = (GetTickCount() - t0) / 1000.0f - g_test.photoAt;
    auto shot = [](const char* what, bool ui) {
        g_capture = true;
        g_captureUi = ui;
        Log("photo test: photo (%s), camera %.0f %.0f %.0f yaw %.2f pitch %.2f", what, g_pose.pos[0], g_pose.pos[1],
            g_pose.pos[2], g_pose.yaw, g_pose.pitch);
    };
    if (step == 0 && t >= 0) {
        step = 1;
        wchar_t dir[MAX_PATH];
        GetModuleFileNameW(nullptr, dir, MAX_PATH);
        if (wchar_t* s = wcsrchr(dir, L'\\')) *s = 0;
        PhotoSaveSetFolder(std::wstring(dir) + L"\\BetterMTX-test-photos");
        g_testRun = true;
        EngineRunScript("mtxe_photo_mode");   // as the pause menu item does
        Log("photo test: mtxe_photo_mode run, page %d", g_page);
    }
    if (step == 1 && t >= 0.3f) {
        step = 2;
        if (!g_active) { Log("photo test: couldn't start"); step = 99; return; }
        Log("photo test: started, ride camera %d, page %d", g_rideIndex, g_page);
    }
    if (!g_active) return;
    if (step == 2 && t >= 1.5f) { step = 3; shot("settings page, camera tab", true); }
    if (step == 3 && t >= 2.0f) { step = 4; g_val[O_Focus] = 4; SwitchPage(1); }
    // d-pad right on Focus Blur: 4 -> 5 (after the tab's slide-in, which holds the menu's input)
    if (step == 4 && t >= 3.2f) g_testPad = t < 3.45f ? 2 : 0;
    if (step == 4 && t >= 3.7f) { step = 5; g_testPad = 0; shot("settings page, lens tab (focus blur 5)", true); }
    if (step == 5 && t >= 3.9f && t < 4.7f) { g_orbYaw += 1.2f / 60; g_orbPitch -= 0.2f / 60; }   // orbit round
    if (step == 5 && t >= 4.9f) { step = 6; Log("photo test: focus blur %d", g_val[O_Focus]); g_val[O_Focus] = 0; shot("orbited, no settings", false); }
    if (step == 6 && t >= 5.2f) { step = 7; g_debugDepth = true; }
    if (step == 7 && t >= 5.7f) { step = 8; shot("depth buffer view", false); }
    if (step == 8 && t >= 5.9f) {
        step = 9;
        g_debugDepth = false;
        if (!g_haveVel) {   // a made-up speed: 700 in/s (40 mph) across the view
            float f[3];
            Forward(g_orbYaw + kPi / 2, 0, f);
            for (int i = 0; i < 3; ++i) g_vel[i] = f[i] * 700.0f;
            g_haveVel = true;
            Log("photo test: no bike speed, using 700 in/s");
        }
        g_val[O_Motion] = 8;
    }
    if (step == 9 && t >= 6.7f) { step = 10; shot("panning motion blur", false); }
    if (step == 10 && t >= 7.0f) {
        step = 11;
        g_val[O_Motion] = 0;
        g_val[O_Filter] = 2; g_val[O_Vignette] = 5; g_val[O_Focus] = 5; g_val[O_Grain] = 3; g_val[O_Letterbox] = 1;
        g_val[O_Exposure] = 12;
    }
    if (step == 11) { g_val[O_WmStyle] = 1; g_val[O_WmLogo] = 0; g_val[O_WmCorner] = 3; }
    if (step == 11 && t >= 7.7f) { step = 12; shot("sepia, vignette, focus on the rider, grain, letterbox, MTX Mototrax logo", false); }
    if (step == 12 && t >= 7.9f) {   // background blur standing still, the Better MTX logo in grey, the Watermark tab
        step = 13;
        g_val[O_Filter] = 0; g_val[O_Vignette] = 0; g_val[O_Focus] = 0; g_val[O_Grain] = 0; g_val[O_Letterbox] = 0;
        g_val[O_Exposure] = 10;
        g_haveVel = false;
        g_val[O_BgBlur] = 7;
        g_val[O_WmStyle] = 2; g_val[O_WmLogo] = 1; g_val[O_WmCorner] = 0; g_val[O_Frame] = 1;
        SwitchPage(2);
    }
    if (step == 13 && t >= 8.9f) { step = 14; shot("settings page, watermark tab", true); }
    if (step == 14 && t >= 9.2f) { step = 15; shot("background blur 7, Better MTX logo in grey, top left, thin white frame", false); }
    if (step == 15 && t >= 9.4f) { step = 16; g_val[O_BgBlur] = 2; }
    if (step == 16 && t >= 9.8f) { step = 17; shot("background blur 2", false); }
    // the Effects tab: Vignette / Top Shade as preset from the ride's (photo test run with vig=3)
    if (step == 17 && t >= 10.0f) { step = 50; g_val[O_BgBlur] = 0; g_val[O_Frame] = 0; SwitchPage(-1); }
    if (step == 50 && t >= 11.0f) { step = 51; shot("settings page, effects tab", true); }
    if (step == 51 && t >= 11.4f) {
        step = 18;
        PhotoSaveResult r = PhotoLastSave();
        Log("photo test: last save seq %u %s %s, %d pending; leaving", r.seq, r.ok ? "ok" : "FAILED", r.path.c_str(), PhotoSavesPending());
        g_exitPending = true;
    }
}

void FreeMove(const PadState& s, float dt, int mdx, int mdy) {
    const float zoomK = std::clamp(g_fov / 80.0f, 0.15f, 1.5f);   // finer when zoomed in
    float lookX = Dead(s.rx), lookY = Dead(s.ry);
    if (KeyHeld('J')) lookX -= 1; if (KeyHeld('L')) lookX += 1;
    if (KeyHeld('I')) lookY -= 1; if (KeyHeld('K')) lookY += 1;
    g_pose.yaw += lookX * 2.0f * zoomK * dt + mdx * 0.0035f * zoomK;
    g_pose.pitch -= lookY * 1.6f * zoomK * dt + mdy * 0.0035f * zoomK;
    g_pose.pitch = std::clamp(g_pose.pitch, -1.53f, 1.53f);
    if (g_pose.yaw > kPi) g_pose.yaw -= 2 * kPi;
    if (g_pose.yaw < -kPi) g_pose.yaw += 2 * kPi;
    // move: horizontal along where the camera looks, up / down on the triggers
    float fwd = -Dead(s.ly), side = Dead(s.lx), up = s.connected ? s.rt - s.lt : 0.0f;
    if (KeyHeld('W')) fwd += 1; if (KeyHeld('S')) fwd -= 1;
    if (KeyHeld('D')) side += 1; if (KeyHeld('A')) side -= 1;
    if (KeyHeld('E')) up += 1; if (KeyHeld('Q')) up -= 1;
    float sp = 200.0f * SpeedK();
    if (KeyHeld(VK_SHIFT)) sp *= 2.5f;
    if (KeyHeld(VK_CONTROL)) sp *= 0.35f;
    float fv[3], rv[3];
    CameraBasis(g_pose, fv, rv);
    float p[3] = {g_pose.pos[0] + (fv[0] * fwd + rv[0] * side) * sp * dt, g_pose.pos[1] + up * sp * dt,
                  g_pose.pos[2] + (fv[2] * fwd + rv[2] * side) * sp * dt};
    std::copy(p, p + 3, g_pose.pos);
}

void OrbitMove(const PadState& s, float dt, int mdx, int mdy) {
    const float k = SpeedK();
    float ox = Dead(s.lx), oy = Dead(s.ly);
    if (KeyHeld('D')) ox += 1; if (KeyHeld('A')) ox -= 1;
    if (KeyHeld('S')) oy += 1; if (KeyHeld('W')) oy -= 1;
    g_orbYaw -= ox * 1.5f * k * dt + mdx * 0.005f;
    g_orbPitch += oy * 1.1f * k * dt + mdy * 0.005f;
    float lx = Dead(s.rx), ly = Dead(s.ry);
    if (KeyHeld('J')) lx -= 1; if (KeyHeld('L')) lx += 1;
    if (KeyHeld('I')) ly -= 1; if (KeyHeld('K')) ly += 1;
    g_lookYaw = std::clamp(g_lookYaw + lx * 0.9f * dt, -0.7f, 0.7f);
    g_lookPitch = std::clamp(g_lookPitch - ly * 0.7f * dt, -0.5f, 0.5f);
    float in = s.connected ? s.rt - s.lt : 0.0f;
    if (KeyHeld('E')) in += 1; if (KeyHeld('Q')) in -= 1;
    g_orbDist = std::clamp(g_orbDist * std::exp(-in * 1.1f * k * dt), 40.0f, kMaxOrbit);
    OrbitApply();
}

void Input(float dt) {
    PadState s = Pad();
    if (g_hidden) {   // B / Esc bring the page back (the game's menu gets nothing while it's hidden)
        if (PadPressed(s, VBTN_B) || KeyPressed(VK_ESCAPE) || KeyPressed(VK_BACK)) { g_hidden = false; g_backLatch = true; }
        if (!g_mouseCam && KeyPressed(VK_LBUTTON)) g_hidden = false;
    }
    if (g_resetAsk) {
        g_resetAskT += dt;
        const bool yes = PadPressed(s, VBTN_A) || PadPressed(s, VBTN_X) || KeyPressed(VK_SPACE) || KeyPressed(VK_RETURN) || KeyPressed('R') || Clicked(kClickYes);
        const bool no = PadPressed(s, VBTN_B) || KeyPressed(VK_ESCAPE) || KeyPressed(VK_BACK) || Clicked(kClickNo);
        int x, y, w;
        KeysTakeMouse(x, y, w);   // not saved up for afterwards
        if (yes || no || g_resetAskT > 6.0f) {
            if (yes) ResetCamera();
            if (no) g_backLatch = true;
            g_resetAsk = false;
            EngineRunScript("mtxe_photo_reset_done");
            Log("photo mode: reset %s", yes ? "confirmed" : no ? "cancelled" : "not answered, cancelled");
        }
        g_prevButtons = s.connected ? s.buttons : 0;
        for (int vk = 0; vk < 256; ++vk) g_prevKeys[vk] = KeyHeld(vk);
        return;   // nothing else while it asks (the camera holds still)
    }
    if (PadPressed(s, VBTN_Y) || KeyPressed('H') || Clicked(kClickHide)) g_hidden = !g_hidden;
    if (KeyPressed('M')) PhotoSwitchMouse();
    if (PadPressed(s, VBTN_A) || KeyPressed(VK_SPACE) || KeyPressed(VK_RETURN) || Clicked(kClickPhoto)) g_capture = true;
    if ((PadPressed(s, VBTN_X) || KeyPressed('R') || Clicked(kClickReset)) && g_page >= 0) {
        g_hidden = false;
        g_resetAsk = true;
        g_resetAskT = 0;
        EngineRunScript("mtxe_photo_reset_ask");
    }
    if (PadPressed(s, VBTN_L3) || KeyPressed('C')) { g_val[O_Speed] = (g_val[O_Speed] + 1) % 3; g_cameraRowsStale = true; }
    if (!g_hidden) {
        if (PadPressed(s, VBTN_RB) || (KeyPressed(VK_TAB) && !KeyHeld(VK_SHIFT))) SwitchPage(1);
        else if (PadPressed(s, VBTN_LB) || (KeyPressed(VK_TAB) && KeyHeld(VK_SHIFT))) SwitchPage(-1);
    }
    int mdx = 0, mdy = 0, wheel = 0;
    KeysTakeMouse(mdx, mdy, wheel);
    if ((g_mouseCam && (KeysFront() || g_test.on)) || KeyHeld(VK_RBUTTON)) {   // the pointer stays in the middle
        HWND w = KeysFront() ? GetForegroundWindow() : nullptr;
        RECT r;
        if (w && GetClientRect(w, &r)) {
            POINT c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
            ClientToScreen(w, &c);
            KeysMouseRecenter(c.x, c.y);
        }
    } else mdx = mdy = 0;
    // zoom: wheel notches, Z / X held (the Zoom row sets it too)
    if (wheel && PhotoPointer() && MouseTurnRow(wheel / WHEEL_DELTA)) wheel = 0;   // over a row: its value
    float zoom = 0;
    if (KeyHeld('Z')) zoom += 1;
    if (KeyHeld('X')) zoom -= 1;
    if (zoom != 0 || wheel != 0) {
        const float zoomK = std::clamp(g_fov / 80.0f, 0.15f, 1.5f);
        g_fov = std::clamp(g_fov + zoom * 40.0f * dt * zoomK - wheel / 120.0f * 4.0f, 10.0f, 120.0f);
        if (ZoomIndex(g_fov) != g_val[O_Zoom]) { g_val[O_Zoom] = ZoomIndex(g_fov); g_cameraRowsStale = true; }
    }
    if (g_val[O_Mode] == 0) OrbitMove(s, dt, mdx, mdy);
    else FreeMove(s, dt, mdx, mdy);
    g_pose.roll = (g_val[O_Tilt] - 9) * 5.0f * kPi / 180.0f;
    g_pose.hfov = g_fov;
    g_prevButtons = s.connected ? s.buttons : 0;
    for (int vk = 0; vk < 256; ++vk) g_prevKeys[vk] = KeyHeld(vk);
}

// world direction / point -> view space (x right, y up, z ahead)
void ToView(const CamView& v, const float w[3], bool point, float out[3]) {
    float d[3] = {w[0], w[1], w[2]};
    if (point) for (int i = 0; i < 3; ++i) d[i] -= v.pos[i];
    out[0] = d[0] * v.right[0] + d[1] * v.right[1] + d[2] * v.right[2];
    out[1] = d[0] * v.up[0] + d[1] * v.up[1] + d[2] * v.up[2];
    out[2] = d[0] * v.fwd[0] + d[1] * v.fwd[1] + d[2] * v.fwd[2];
}

PhotoFxParams Params(float aspect) {
    PhotoFxParams p;
    p.exposure = std::pow(2.0f, (g_val[O_Exposure] - 10) * 0.2f);
    p.contrast = 1.0f + (g_val[O_Contrast] - 10) * 0.05f;
    p.saturation = g_val[O_Saturation] * 0.1f;
    p.vignette = g_val[O_Vignette] * 0.11f;
    p.topShade = std::min(g_val[O_TopShade] * 0.134f, 1.0f);
    p.grain = g_val[O_Grain] * 0.1f;
    FilterMatrix(g_val[O_Filter], p.matrix);
    if (g_val[O_Letterbox] && aspect < 2.39f) p.letterbox = 0.5f * (1.0f - aspect / 2.39f);   // 2.39:1
    p.debugDepth = g_debugDepth;
    p.frame = g_val[O_Frame] == 1 ? 0.02f : g_val[O_Frame] == 2 ? 0.045f : 0.0f;
    CameraClip(p.nearZ, p.farZ);
    CamView cv;
    const bool view = CameraView(cv);
    float centreV[3] = {0, 0, 300};
    if (view) ToView(cv, g_target, true, centreV);
    // focus: on the rider (by depth when the depth buffer is there, else around them on the picture) or the centre
    const int size = g_val[O_FocusSize] + 1;
    float u = 0.5f, v = 0.5f;
    const bool onRider = g_val[O_FocusOn] == 0;
    if (onRider && !CameraProject(g_target, aspect, u, v)) { u = 0.5f; v = 0.5f; }
    p.focusU = u;
    p.focusV = v;
    p.focusMode = g_val[O_Focus] ? (onRider && view && centreV[2] > 10 ? 2 : 1) : 0;
    p.focusDist = centreV[2];
    p.focusRange = 12.0f + size * 14.0f;
    p.focusAmount = std::min(1.0f, g_val[O_Focus] * 0.14f);
    p.blurRadius = 0.6f + g_val[O_Focus] * 0.25f;
    p.focusRadius = 0.04f + size * 0.045f;
    p.speedBlur = g_val[O_Lines] * 0.1f;
    // panning motion blur: shutter n/120 s; the world moves by the bike's travel against the camera.
    // Background Blur (user 2026-12-21): everything but the rider smeared by the same amount on the picture (a
    // camera panning with the bike), along the way the bike goes / points as seen on screen, so it works standing
    // still and isn't the depth-based Motion Blur again (first version moved the world like Motion Blur: it looked
    // the same and was too strong at 1). Length 0.25 % of the picture height x n^1.7: 1 a hint, 10 about 12.5 %.
    // Both add up.
    const float speed = std::sqrt(g_vel[0] * g_vel[0] + g_vel[1] * g_vel[1] + g_vel[2] * g_vel[2]);
    const bool moving = g_haveVel && speed > 50.0f;
    float travel[3] = {};
    if (g_val[O_Motion] > 0 && moving) {
        // exposure 1/12 s x (n / 10)^2 (user 2026-12-21: "increment a very tiny bit when on low values so they wont
        // immediately jump to a larger smear area"): 1 = 1/1200 s, 2 = 1/300, 3 = 1/133, 5 = 1/48, 10 = 1/12 (as before)
        const float n = g_val[O_Motion] / 10.0f;
        const float half = n * n * (10.0f / 120.0f) * 0.5f;
        for (int i = 0; i < 3; ++i) travel[i] += g_vel[i] * half;
    }
    float dir[3];
    if (moving) for (int i = 0; i < 3; ++i) dir[i] = g_vel[i] / speed;
    else Forward(g_start.yaw, 0, dir);
    const float bgLen = g_val[O_BgBlur] > 0 ? 0.0025f * std::pow((float)g_val[O_BgBlur], 1.7f) : 0.0f;
    if (bgLen > 0 && view) {
        // the bike's direction on screen (across in picture heights); nearly head-on or away: across the picture
        float u0, v0, u1, v1, sx = 1, sy = 0;
        const float ahead[3] = {g_target[0] + dir[0] * 60, g_target[1] + dir[1] * 60, g_target[2] + dir[2] * 60};
        if (CameraProject(g_target, aspect, u0, v0) && CameraProject(ahead, aspect, u1, v1)) {
            const float dx = (u1 - u0) * aspect, dy = v1 - v0, l = std::sqrt(dx * dx + dy * dy);
            if (l > 0.02f) { sx = dx / l; sy = dy / l; }
        }
        p.panScreen[0] = sx * bgLen / std::max(aspect, 0.1f);
        p.panScreen[1] = sy * bgLen;
    }
    if (((travel[0] != 0 || travel[1] != 0 || travel[2] != 0) || bgLen > 0) && view) {
        ToView(cv, travel, false, p.panHalf);
        p.pan = true;
        p.panTan[0] = cv.tanX;
        p.panTan[1] = cv.tanX / std::max(aspect, 0.1f);
        std::copy(centreV, centreV + 3, p.panCentre);
        // the bike and rider: an ellipsoid along the bike's horizontal travel (radius 64), up (56) and across (34);
        // roomy enough for a bike turned in a trick (user's trick photo 2026-12-21: the front wheel got smeared).
        // A pose stretches the rider out (Superman, Hart Attack: the feet reach ~90 in behind and ~85 up; test photo 2026-12-21): larger.
        float h[3] = {dir[0], 0, dir[2]};
        float hl = std::sqrt(h[0] * h[0] + h[2] * h[2]);
        if (hl < 1e-3f) { h[0] = 1; h[2] = 0; hl = 1; }
        h[0] /= hl; h[2] /= hl;
        const float upW[3] = {0, 1, 0}, side[3] = {-h[2], 0, h[0]};
        const float* dirs[3] = {h, upW, side};
        const float radii[3] = {g_poseShown ? 128.0f : 64.0f, g_poseShown ? 116.0f : 56.0f, g_poseShown ? 56.0f : 34.0f};
        for (int k = 0; k < 3; ++k) {
            ToView(cv, dirs[k], false, p.panAxes[k]);
            for (float& a : p.panAxes[k]) a /= radii[k];
            p.panRadii[k] = radii[k];
        }
        CameraRiderMask(cv, aspect, p.panMask);
        p.panMax = std::max(g_val[O_Motion] > 0 ? std::min(0.2f, 0.01f + 0.19f * (g_val[O_Motion] / 10.0f) * (g_val[O_Motion] / 10.0f)) : 0.0f, bgLen);
    }
    return p;
}

}  // namespace

// ---- script functions (the settings page) ------------------------------------------------------------------
// Pause menu > Photo Mode (the pause menu has slid out): true = it starts (on the next main loop pass) and the
// page opens; false = back to the pause menu.
bool __cdecl MTXE_PhotoMode(void* /*params*/, void* /*script*/) {
    if (g_active) return true;
    CamPose tmp;
    if (!g_testRun && !EngineGamePaused() && !NetGame()) { Log("photo mode: the game isn't paused, not started"); return false; }
    if (!CameraRead(tmp)) { Log("photo mode: no camera to start from"); return false; }
    if (!g_valInit) {
        for (int s = 0; s < O_COUNT; ++s) { g_val[s] = kDefs[s].def; g_key[s] = Crc(kDefs[s].name); }
        g_valInit = true;
    }
    g_enterPending = true;
    return true;
}

static int FindOpt(void* params) {
    static const uint32_t kOpt = Crc("mtxe_opt");
    uint32_t key = 0;
    if (!g_valInit || !params || !GetChecksum(params, nullptr, kOpt, &key, 0)) return -1;
    for (int s = 0; s < O_COUNT; ++s)
        if (g_key[s] == key) return s;
    return -1;
}

bool __cdecl MTXE_PhotoGet(void* params, void* script) {
    static const uint32_t kValue = Crc("value");
    const int o = FindOpt(params);
    if (void* out = ScriptParams(script); o >= 0 && out)
        AddInteger(out, nullptr, kValue, std::clamp(g_val[o], 0, kDefs[o].count - 1));
    return true;
}

bool __cdecl MTXE_PhotoSet(void* params, void* /*script*/) {
    static const uint32_t kValue = Crc("value");
    const int o = FindOpt(params);
    int v = 0;
    if (o < 0 || !GetInteger(params, nullptr, kValue, &v, 0)) return true;
    v = std::clamp(v, 0, kDefs[o].count - 1);
    if (o == O_Pose && g_live) v = 0;
    const int was = g_val[o];
    g_val[o] = v;
    if (o == O_Zoom) g_fov = 10.0f + v * 5.0f;
    if (o == O_Mode && v == 0 && was != 0 && g_active) OrbitFromPose();   // free -> orbit: round the rider from here
    return true;
}

// slider fill: bar_px = the stat meter's width (0..96 px, 4 px a scale step) for mtxe_photo_bar
bool __cdecl MTXE_PhotoBar(void* params, void* script) {
    static const uint32_t kBar = Crc("bar_px");
    const int o = FindOpt(params);
    void* out = ScriptParams(script);
    if (!out) return true;
    const float f = o >= 0 ? (float)g_val[o] / std::max(1, kDefs[o].count - 1) : 0.0f;
    AddFloat(out, nullptr, kBar, f * 24.0f);
    static int logged = 0;
    if (g_test.on && logged < 8) { ++logged; Log("photo mode: bar %s = %.1f", o >= 0 ? kDefs[o].name : "?", f * 24.0f); }
    return true;
}

// mtxe_photo_pose: anim = the pose's animation
bool __cdecl MTXE_PhotoPoseAnim(void* /*params*/, void* script) {
    static const uint32_t kAnim = Crc("anim");
    if (void* out = ScriptParams(script); out && g_poseAnim) AddChecksum(out, nullptr, kAnim, g_poseAnim);
    return g_poseAnim != 0;
}

bool __cdecl MTXE_PhotoExit(void* /*params*/, void* /*script*/) {
    if (g_active || g_enterPending) g_exitPending = true;
    g_enterPending = false;
    g_page = -1;
    return true;
}

bool __cdecl MTXE_PhotoKeyboard(void* /*params*/, void* /*script*/) { return Style() == PromptStyle::Keyboard; }
bool __cdecl MTXE_PhotoPlayStation(void* /*params*/, void* /*script*/) { return Style() == PromptStyle::PlayStation; }

bool __cdecl MTXE_PhotoPage(void* params, void* /*script*/) {
    static const uint32_t kPage = Crc("page");
    int p = 0;
    if (params && GetInteger(params, nullptr, kPage, &p, 0)) g_page = std::clamp(p, 0, kPageCount - 1);
    g_pageStyle = (int)Style();
    g_styleWait = 0;
    return true;
}

void TestCrashLog() { static PVOID veh = AddVectoredExceptionHandler(1, &TestCrashVeh); (void)veh; }

// ---- frame hooks ------------------------------------------------------------------------------------------
bool PhotoActive() { return g_active; }
void TestPhotoFly(float away) { if (g_active) { g_val[O_Mode] = 1; g_pose.pos[0] += away; g_pose.pos[1] += away / 4; CameraSetOverride(&g_pose); } }   // tests: do=...FN
void PhotoFollow() { if (g_active && g_live) LiveFollow(); }
bool PhotoFrozen() { return g_active && !g_live; }
bool PhotoHidesGameUi() { return g_active && (g_hidden || (g_captureFrame && !g_captureUi)); }
// After leaving, the game gets no input until every button and key is let go and a few frames have passed.
bool PhotoBlocksInput() { return g_active || g_enterPending || g_releasing; }

bool PhotoPointer() { return g_active && !g_hidden && g_page >= 0 && !g_mouseCam && !KeyHeld(VK_RBUTTON); }
bool PhotoAsking() { return g_resetAsk; }
void PhotoSwitchMouse() {
    g_mouseCam = !g_mouseCam;
    int x, y, w;
    KeysTakeMouse(x, y, w);
    if (g_page >= 0) EngineRunScript(g_mouseCam ? "mtxe_photo_mouse_camera" : "mtxe_photo_mouse_buttons");
    Log("photo mode: the mouse %s", g_mouseCam ? "moves the camera" : "works the buttons");
}
void PhotoClickTab(int i) {
    if (!g_active || g_resetAsk || g_page < 0) return;
    const int dir = i == 0 ? (Style() == PromptStyle::Keyboard ? 1 : -1) : i > kPageCount ? 1 : i - 1 - g_page;
    if (dir) SwitchPage(dir);
}
void PhotoClickHelp(int i) {
    if (!g_active) return;
    if (g_resetAsk) { g_clicked |= i == 0 ? kClickYes : i == 1 ? kClickNo : 0; return; }
    const bool keys = Style() == PromptStyle::Keyboard;
    if (i == 0) SwitchPage(1);
    else if (keys && i == 4) PhotoSwitchMouse();
    else g_clicked |= i == 1 ? kClickPhoto : i == 2 ? kClickHide : i == 3 ? kClickReset : 0;
}

uint32_t PhotoMenuPad() {
    if (g_testRun && g_active) return g_testPad;
    if (!g_active || g_hidden || g_page < 0 || !(KeysFront() || g_test.on)) return 0;
    if (g_resetAsk) { g_backLatch = true; return 0; }   // the reset question has the buttons
    PadState s = Pad();
    uint32_t m = 0;
    if (PadHeld(s, VBTN_DUP) || KeyHeld(VK_UP)) m |= 1;
    if (PadHeld(s, VBTN_DRIGHT) || KeyHeld(VK_RIGHT)) m |= 2;
    if (PadHeld(s, VBTN_DDOWN) || KeyHeld(VK_DOWN)) m |= 4;
    if (PadHeld(s, VBTN_DLEFT) || KeyHeld(VK_LEFT)) m |= 8;
    if (PadHeld(s, VBTN_B) || KeyHeld(VK_ESCAPE) || KeyHeld(VK_BACK)) { if (!g_backLatch) m |= 16; }
    else g_backLatch = false;
    m |= MouseMenuPad() & 31;
    return m;
}

void PhotoTick() {
    TestStep();
    if (g_active && g_val[O_Pose] != g_poseShown) PoseShow(g_val[O_Pose]);
    if (g_active) RiderBody(g_val[O_Rider] == 1);

    if (!g_active && g_releasing) {
        PadState s = PadsGet(0), s2 = PadsGet(1);
        bool held = (s.connected && (s.buttons || s.lt > 0.2f || s.rt > 0.2f)) || (s2.connected && s2.buttons);
        KeysCheck();
        if (KeysFront() || (g_test.on && g_test.stuck)) for (int vk = 0x08; vk < 0xFF && !held; ++vk) held = vk != VK_LBUTTON && vk != VK_RBUTTON && KeyDown(vk);
        if (held) g_lastHeld = FpsTickCount();
        else if (FpsTickCount() - g_lastHeld >= 8) g_releasing = false;
        // never for good: without an end to it one key that only counted as held kept the game deaf until it was closed (user 2026-12-28)
        if (held && GetTickCount() - g_releasedAt > 1500 && !(g_test.on && g_test.stuck == 2)) { g_releasing = false; Log("photo mode: something still counts as held, the game gets its input all the same"); }
        if (!g_releasing) Log("photo mode: the game has its input again (%lu ms)", GetTickCount() - g_releasedAt);
    }
    if (g_enterPending) {
        g_enterPending = false;
        Enter();
        if (!g_active) { EngineRunScript("mtxe_photo_failed"); g_page = -1; HoldInput(); }   // the pause menu again
        return;
    }
    if (!g_active) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = g_freq.QuadPart ? (float)(now.QuadPart - g_last.QuadPart) / g_freq.QuadPart : 1.0f / 60;
    g_last = now;
    dt = std::clamp(dt, 0.0f, 0.1f);
    if (g_exitPending) { Leave(); HoldInput(); return; }
    if (g_live && !LiveStep(dt)) { Leave(); HoldInput(); return; }
    if (!g_testRun || g_test.photoAt <= 0) Input(dt);
    else if (g_val[O_Mode] == 0) OrbitApply();
    if (g_flash > 0) g_flash = std::max(0.0f, g_flash - dt * 3.0f);
    // the Camera tab's rows follow changes made by the controls (not every frame: the rows run scripts)
    g_refreshWait = std::max(0.0f, g_refreshWait - dt);
    if (g_page != 0) g_cameraRowsStale = false;   // the page reads the values when it opens
    else if (g_cameraRowsStale && g_refreshWait <= 0) {
        EngineRunScript("mtxe_photo_refresh_camera");
        g_refreshWait = 0.1f;
        g_cameraRowsStale = false;
    }
    // the photo's sounds: the game's "go to the race" sound and the PDA's email sound (user 2026-12-21)
    if (g_shutter) {
        g_shutter = false;
        EngineRunScript("mtxe_photo_shutter");
    }
    // the prompts changed (controller <-> keyboard, another kind of controller): the page is made again with the
    // right buttons, once the change has held for a moment
    if (g_page >= 0 && !g_hidden && g_pageStyle >= 0 && (int)Style() != g_pageStyle) {
        g_styleWait += dt;
        if (g_styleWait >= 0.25f) {
            g_pageStyle = (int)Style();
            g_styleWait = 0;
            g_resetAsk = false;   // the page (and its help bar) is made again
            EngineRunScript((std::string("mtxe_photo_restyle_") + kPages[g_page]).c_str());
        }
    } else g_styleWait = 0;
    PhotoSaveResult r = PhotoLastSave();
    if (r.seq != g_saveSeq) {
        g_saveSeq = r.seq;
        if (!r.ok) g_captureFailed = true;
        else if (g_page >= 0) EngineRunScript("mtxe_photo_saved");
    }
    if (g_captureFailed) {
        g_captureFailed = false;
        if (g_page >= 0) EngineRunScript("mtxe_photo_save_failed");
    }
    CameraSetOverride(&g_pose);
}

// Filters on the 3D picture (before the game's 2D drawing). A photo is taken this frame: the 2D drawing is skipped
// (PhotoHidesGameUi) and the picture is read after the game's blur pass (PhotoAfterUi).
void PhotoBeforeUi(IDirect3DDevice9* dev) {
    if (!g_active || !dev) return;
    g_captureFrame = g_capture;
    g_capture = false;
    float aspect = 16.0f / 9.0f;
    IDirect3DSurface9* rt = nullptr;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        D3DSURFACE_DESC d{};
        rt->GetDesc(&d);
        rt->Release();
        if (d.Height) aspect = (float)d.Width / d.Height;
    }
    PhotoFxParams p = Params(aspect);
    p.punch = GameContrast();
    p.exposure *= GameExposure();   // Game Brightness and Exposure add up in stops, in one pass
    if (!PhotoFxApply(dev, p, false)) BrightnessBlend(dev, std::clamp(p.exposure, 0.0f, 2.0f));
    PhotoWatermark wm;
    wm.style = g_val[O_WmStyle];
    wm.logo = g_val[O_WmLogo];
    wm.corner = g_val[O_WmCorner];
    wm.letterbox = p.letterbox;
    wm.frame = p.frame;
    PhotoFxWatermark(dev, wm);
}

// After the game's 2D drawing and its blur pass, on the screen's back buffer: the photo, then the shutter flash.
void PhotoAfterUi(IDirect3DDevice9* dev) {
    if (!g_active || !dev) return;
    if (g_captureFrame) {
        g_captureFrame = false;
        g_captureUi = false;
        if (PhotoFxCapture(dev)) { g_flash = 1.0f; g_shutter = true; }
        else g_captureFailed = true;   // the note is shown by PhotoTick (no scripts while drawing)
    }
    if (g_flash > 0.01f) {
        PhotoUiState u;
        u.panel = false;
        u.style = Style();
        u.flash = g_flash;
        PhotoUiDraw(dev, u);
    }
}

void PhotoDeviceLost() {
    PhotoFxRelease();
    PhotoUiRelease();
}
