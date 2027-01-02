#include "patches.h"
#include "discord.h"
#include "unplug.h"
#include "mapper.h"

#include <windows.h>
#include <setupapi.h>
#include <initguid.h>
#include <hidclass.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>

#include "config.h"
#include "log.h"
#include "net_riders.h"
#include "pads.h"
#include "audio_hook.h"
#include "bikecolor.h"
#include "terrain.h"
#include "water.h"
#include "throttle.h"
#include "units.h"
#include "mouse.h"
#include "intro.h"
#include "ps2_movie.h"
#include "ps2_palette.h"
#include "ps2_particles.h"
#include "world_draw.h"
#include "psp_music.h"
#include "brightness.h"
#include "display.h"
#include "perf.h"
#include "keys.h"
#include "konami.h"
#include "dirt.h"
#include "rain_lens.h"
#include "ruts.h"
#include "test.h"
#include "photo_mode.h"
#include "shadows.h"
#include "photo_engine.h"
#include "camera.h"

namespace {

// ---- memory helpers --------------------------------------------------------------------------
bool Matches(uintptr_t addr, const char* bytes, size_t n) { return !std::memcmp((void*)addr, bytes, n); }

void Write(uintptr_t addr, const void* data, size_t n) {
    DWORD old;
    VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)addr, data, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
}

// Redirect an E8 rel32 call; returns the original target or 0 if the bytes don't match.
uintptr_t HookCall(uintptr_t site, void* fn, uintptr_t expectTarget) {
    if (*(uint8_t*)site != 0xE8) return 0;
    uintptr_t target = site + 5 + *(int32_t*)(site + 1);
    if (target != expectTarget) return 0;
    int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    Write(site + 1, &rel, 4);
    return target;
}

// ---- pad packet ------------------------------------------------------------------------------
// 0x56A370 (thiscall, 1 arg) reads the PC pad and converts it into the DualShock 2 style packet the
// gameplay code reads (this+0x1C..0x30). The PC build runs with IsXbox = true, so gameplay reads that
// packet with Xbox roles: Cross = Compress (A), Circle = Trick 1, Square = Brake, Triangle = Trick 2,
// L1 = Clutch (LT, L2 bit on a hard pull), R1 = Gas (RT, R2 bit on a hard pull), +0x30 bit0/bit1 = rotate
// left/right (Xbox Black/White). We write those roles from the controller according to the layout
// (config.cpp GameInputControl); the virtual DirectInput pad itself reports no input.
//   +0x1E btn1 active-low: Select L3 R3 Start Up Right Down Left
//   +0x1F btn2 active-low: L2 R2 L1 R1 Triangle Circle Cross Square
//   +0x20 RX +0x21 RY +0x22 LX +0x23 LY (0..255, 0 = up/left)
//   +0x24 R +0x25 L +0x26 U +0x27 D pressures, +0x28 Tri +0x29 Circ +0x2A Cross +0x2B Sq +0x2C L1 +0x2D R1
//   +0x30 rotate bits, +0xE0 set when the packet was refreshed, +0xEC any button down, +0xED start/cross down
using PadUpdate_t = void(__fastcall*)(uint8_t*, void*, int);
PadUpdate_t g_padUpdate = nullptr;
std::atomic<uint8_t> g_gasPressure{0};   // player 1 gas (R1 role) pressure, for engine haptics
bool g_psPrompts = false;                 // PlayStation button font in use
bool g_glyphPrompts = false;              // button icons (not keyboard names) in use
bool g_promptPatchOk = false, g_promptPatch2 = false;   // the glyph-path jumps can be switched (main, help renderer)
std::atomic<int> g_p1Kind{(int)PadKind::None};          // player 1's controller, last seen
uint8_t GasGlyph(int vbtn, bool ps);
void SetGlyphPrompts(bool on);

// ---- live prompt font switching -----------------------------------------------------------------
// Both button fonts are loaded (fonts.pre); the text renderers draw icons from the font at [0x75FEAC], which
// the font set-up CFunction (0x5762C0, 'buttons_font' flag) sets once through 0x576150 -> vtable +0x10
// (0x59D010: [0x75FEAC] = font+8). We set up the other button font too (same spacing/colours), then flip
// [0x75FEAC] on the game thread whenever player 1 picks up a different kind of controller.
using FontSetup_t = void(__cdecl*)(const char* name, int charSpacing, int spaceSpacing, void* colorTab, int buttons);
using NameCrc_t = uint32_t(__cdecl*)(const char*);   // 0x40DAD0
using FontByCrc_t = uint8_t*(__cdecl*)(uint32_t);    // 0x575FC0: loaded font by name checksum, or null
uint8_t* g_fontXbox = nullptr;
uint8_t* g_fontPs = nullptr;

uint8_t* FindFont(const char* n) { return ((FontByCrc_t)0x575FC0)(((NameCrc_t)0x40DAD0)(n)); }

void __cdecl FontSetupHook(const char* name, int a, int b, void* colorTab, int buttons) {
    auto orig = (FontSetup_t)0x576150;
    bool isButtons = (buttons & 0xFF) && name && (!_stricmp(name, "ButtonsXbox") || !_stricmp(name, "ButtonsPs2"));
    if (!isButtons) { orig(name, a, b, colorTab, buttons); return; }
    const char* other = _stricmp(name, "ButtonsXbox") ? "ButtonsXbox" : "ButtonsPs2";
    // 0x576150 loads a font that isn't loaded yet (0x5761C6: 0x59D440 + register), then sets it up
    orig(other, a, b, colorTab, buttons);                        // load + set up the other one first...
    orig(name, a, b, colorTab, buttons);                         // ...so the chosen one ends up active
    g_fontXbox = FindFont("ButtonsXbox");
    g_fontPs = FindFont("ButtonsPs2");
    Log("prompt fonts ready for switching: Xbox %s, PlayStation %s", g_fontXbox ? "ok" : "missing", g_fontPs ? "ok" : "missing");
}

// Game thread. kind = player 1's current controller (None when there is no pad).
// Follows [Display] ButtonPrompts live (the settings menu changes it on the game thread): auto = by controller,
// playstation / xbox = fixed, also with no controller connected.
void UpdatePromptFont(PadKind kind) {
    if (!g_glyphPrompts || !g_fontXbox || !g_fontPs) return;
    const std::string& m = g_cfg.buttonPrompts;
    bool ps;
    if (m == "playstation") ps = true;
    else if (m == "xbox") ps = false;
    else if (m == "auto" && kind != PadKind::None)
        ps = kind == PadKind::DualShock4 || kind == PadKind::DualSense || kind == PadKind::DualShock3;
    else return;
    if (ps == g_psPrompts) return;
    uint32_t data = *(uint32_t*)((ps ? g_fontPs : g_fontXbox) + 8);
    if (!data) return;
    *(volatile uint32_t*)0x75FEAC = data;
    g_psPrompts = ps;
    Log("prompt font: %s", ps ? "PlayStation" : "Xbox");
}

// ---- auto: keyboard names while the keyboard is in use -----------------------------------------
// ButtonPrompts=auto follows the last input: a key press (game window in front) switches the prompts to key names,
// a controller button / trigger / stick push (or a controller connecting) back to icons. With no controller
// connected the prompts are key names. Mouse buttons, Alt, Win, Print Screen and media keys don't count
// (window handling, screenshots, volume).
bool g_kbActive = false;

bool KeyboardPressed() {
    if (!KeysFront()) return false;   // keys.cpp: the game window's own key messages (no kernel call a frame)
    for (int vk = 0x08; vk < 0xFF; ++vk) {
        if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS ||
            vk == VK_SNAPSHOT || (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) || vk == VK_PACKET)
            continue;
        if (KeyDown(vk)) return true;
    }
    return false;
}

bool PadInput() {
    for (int p = 0; p < PadsVirtualCount(); ++p) {
        PadState s = PadsGet(p);
        if (!s.connected) continue;
        if (s.buttons || s.lt > 0.5f || s.rt > 0.5f || std::fabs(s.lx) > 0.5f || std::fabs(s.ly) > 0.5f ||
            std::fabs(s.rx) > 0.5f || std::fabs(s.ry) > 0.5f)
            return true;
    }
    return false;
}

// icons or key names, from the setting and (auto) the last input
void ApplyPromptMode(const char* why) {
    const std::string& m = g_cfg.buttonPrompts;
    bool on = m != "keyboard" && !(m == "auto" && g_kbActive);
    if (!g_promptPatchOk || on == g_glyphPrompts) return;
    SetGlyphPrompts(on);
    Log("button prompts: %s (%s)", on ? "controller icons" : "keyboard names", why);
}

void PollPromptSource() {
    static bool prevKey = false, prevPad = false;
    static int prevCount = -1;
    bool key = KeyboardPressed(), pad = PadInput();
    int count = PadsConnectedCount();
    const char* why = nullptr;
    if (count == 0 && !g_kbActive) { g_kbActive = true; why = "no controller"; }
    else if (count > prevCount && prevCount >= 0 && g_kbActive) { g_kbActive = false; why = "controller connected"; }
    else if (key && !prevKey && !g_kbActive) { g_kbActive = true; why = "keyboard used"; }
    else if (pad && !prevPad && count > 0 && g_kbActive) { g_kbActive = false; why = "controller used"; }
    prevKey = key;
    prevPad = pad;
    prevCount = count;
    if (g_cfg.buttonPrompts == "auto") ApplyPromptMode(why ? why : "auto");
}

// Player 1's prompts, every frame on the game thread, with or without a controller: icons / key names, the icon
// font, and the gas prompt in the meta table (filled by scripts from meta_button_map_xbox): \mk, entry 20, glyph
// 15 = RT in the Xbox font, R1 in the PlayStation font, made to show the control gas is really on.
void UpdatePrompts() {
    PadState s = PadsGet(0);
    if (s.connected && s.kind != PadKind::None) g_p1Kind = (int)s.kind;
    if (!g_promptPatchOk) return;
    PollPromptSource();
    UpdatePromptFont(s.connected ? s.kind : PadKind::None);
    volatile uint8_t* meta = (volatile uint8_t*)0x736518;
    // entries are hex-digit characters ('0'-'9', 'a'-'v'), parsed again by 0x401E90. Recomputed every frame (the
    // font, controller or icon setting can change); a value we didn't write is the script's own, and with keyboard
    // names it is left as the script set it.
    static uint8_t written = 0, scriptValue = 0;
    if (meta[20] != written) scriptValue = meta[20];
    uint8_t want = g_glyphPrompts ? GasGlyph(GameInputControl((PadKind)g_p1Kind.load(), GI_R1, true), g_psPrompts) : 0;
    uint8_t v = (scriptValue == 'f' && want) ? want : scriptValue;
    if (meta[20] != v) meta[20] = v;
    written = v;
}

float ControlValue(const PadState& s, int vb) {
    if (vb < 0) return 0;
    if (vb == VBTN_LT) return s.lt;
    if (vb == VBTN_RT) return s.rt;
    return (s.buttons >> vb & 1) ? 1.0f : 0.0f;
}

uint8_t StickByte(float v) { return (uint8_t)std::clamp((v + 1.0f) * 127.5f + 0.5f, 0.0f, 255.0f); }

// Front end (main menu with the riding demo behind it): the script CFunction InFrontEnd (0x4F9C30) is
// skate_mod [0x6D2C28] -> game mode (+0xD0) -> 0x47A590 (game mode param is_frontend). Polled on the game thread.
// The main menu's riding demo is not front end though: it is the game's demo mode, script global
// DemoModeState = On / Paddock (Off while the player rides; MX_SetDemoState in MOTOX_RaceManager.qb, also used
// for goal intro fly-bys). Globals: hash table [0x66BCE4], 0x1000 buckets of 20-byte entries
// (+1 type, +4 name checksum, +0xC value, +0x10 next) - the lookup of 0x413580, read only.
uint32_t ScriptGlobal(uint32_t name, bool* found) {
    uint8_t* tab = *(uint8_t**)0x66BCE4;
    *found = false;
    if (!tab) return 0;
    uint8_t* e = tab + (name & 0xFFF) * 20;
    if (*(uint32_t*)(e + 4) != name) {
        e = *(uint8_t**)(e + 0x10);
        while (e && *(uint32_t*)(e + 4) != name) e = *(uint8_t**)(e + 0x10);
    }
    if (!e) return 0;
    *found = true;
    return *(uint32_t*)(e + 0xC);
}
constexpr uint32_t kDemoModeState = 0xD30A9172, kOff = 0xD443A2BC;   // 'DemoModeState', 'off'

std::atomic<bool> g_frontEnd{false};
void PollFrontEnd() {
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    void* mode = skate ? *(void**)(skate + 0xD0) : nullptr;
    bool fe = mode && ((bool(__fastcall*)(void*, void*))0x47A590)(mode, nullptr);
    bool found = false;
    uint32_t demo = ScriptGlobal(kDemoModeState, &found);
    bool inDemo = found && demo != kOff;
    static uint32_t lastDemo = 1;
    if (demo != lastDemo) { Log("demo mode state: %08X%s", demo, found ? (inDemo ? " (demo running)" : " (off)") : " (not found)"); lastDemo = demo; }
    fe = fe || inDemo;
    if (g_frontEnd.exchange(fe) != fe) Log("front end / demo: %s", fe ? "yes (no rumble, speaker menu sounds only)" : "no");
}

void PadUpdate(uint8_t* self, void* edx, int arg) {
    int player = *(int*)(self + 0xC);
    if (player == 0) g_gasPressure = 0;
    ThrottleSet(player, 1.0f, 1.0f);   // full torque unless a trigger below says otherwise
    self[0xE0] = 0;
    g_padUpdate(self, edx, arg);
    PerfScope perfScope(kPerfPad);   // the rest is Better MTX's own work
    if (player == 0) { BikeColorPoll(); PollFrontEnd(); DiscordPoll(); UnplugPoll(); MapperPoll(); UpdatePrompts(); MousePoll(); }   // game thread, outside any script call (see bikecolor.cpp)
    if (player == 0) TestTracePad(self);
    if (PhotoBlocksInput()) {   // photo mode reads the controller and keyboard itself: the game sees nothing pressed
        self[0x1E] = self[0x1F] = 0xFF;
        for (int o = 0x20; o <= 0x23; ++o) self[o] = 0x80;
        for (int o = 0x24; o <= 0x2F; ++o) self[o] = 0;
        self[0x30] = 0;
        self[0xEC] = self[0xED] = 0;
        // ... but its settings list (a game menu) gets the d-pad / arrow keys and Back (Circle)
        const uint32_t m = player == 0 ? PhotoMenuPad() : 0;
        static const struct { int bit, b1bit, off; } kMenu[] = {{0, 4, 0x26}, {1, 5, 0x24}, {2, 6, 0x27}, {3, 7, 0x25}};
        for (auto& k : kMenu)
            if (m >> k.bit & 1) { self[0x1E] &= ~(1 << k.b1bit); self[k.off] = 0xFF; }
        if (m & 16) { self[0x1F] &= ~(1 << 5); self[0x29] = 0xFF; }
        if (m) self[0xEC] = 1;
        return;
    }
    if (!self[0xE0]) return;  // game skipped the read (window inactive, input locked, ...)
    if (const uint32_t m = player == 0 ? MouseMenuPad() : 0) {   // the mouse in a menu: as controller presses
        static const struct { int bit, b1bit, off; } kDir[] = {{0, 4, 0x26}, {1, 5, 0x24}, {2, 6, 0x27}, {3, 7, 0x25}};
        for (auto& k : kDir)
            if (m >> k.bit & 1) { self[0x1E] &= ~(1 << k.b1bit); self[k.off] = 0xFF; }
        if (m & 16) { self[0x1F] &= ~(1 << 5); self[0x29] = 0xFF; }
        if (m & 32) { self[0x1F] &= ~(1 << 6); self[0x2A] = 0xFF; self[0xED] = 1; }
        self[0xEC] = 1;
    }
    if (player < 0 || player >= PadsVirtualCount()) return;
    PadState s = PadsGet(player);
    if (!s.connected) return;
    // On the bike = the player's bike physics is ticking (stops while paused) and not the front end / main menu
    // demo / paddock, where other bikes' engines run. Without the physics hook: an engine is running, as before.
    bool riding = TerrainHookActive() ? PlayerRiding() && !GameInFrontEnd() && !GameInPaddock() : EngineRunning();

    uint8_t b1 = self[0x1E], b2 = self[0x1F];
    auto value = [&](int gi) {
        int vb = GameInputControl(s.kind, gi, riding);
        float v = ControlValue(s, vb);
        bool trig = vb == VBTN_LT || vb == VBTN_RT;
        return v > (trig ? g_cfg.triggerThreshold * 0.5f : 0.5f) ? (trig ? v : 1.0f) : 0.0f;
    };
    auto press = [&](int off, float v) {
        uint8_t p = (uint8_t)std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f);
        if (!g_cfg.analogTriggers && p) p = 0xFF;
        if (p > self[off]) self[off] = p;
    };
    // {game input, btn2 bit, pressure offset}
    static const struct { int gi, bit, off; } kB2[] = {
        {GI_L1, 2, 0x2C}, {GI_R1, 3, 0x2D}, {GI_Triangle, 4, 0x28}, {GI_Circle, 5, 0x29},
        {GI_Cross, 6, 0x2A}, {GI_Square, 7, 0x2B}};
    // Gas and brake are on/off in the game (2026-12-20 trace on the user's ride: nothing reads the pressure bytes).
    // Pulsing the buttons for part throttle / braking was tried and dropped: the game reacts to each new press
    // (gas: the rider's rev animation restarts; brake with gas held: rapid spins; user's recording 2026-12-20).
    // Instead the buttons stay held and throttle.cpp scales the bike's drive / brake torque by the pull.
    if (g_cfg.analogTriggers && riding) {
        auto factor = [&](int gi) {
            const int vb = GameInputControl(s.kind, gi, true);
            if (vb != VBTN_LT && vb != VBTN_RT) return 1.0f;   // on a button: on/off as before
            const float v = value(gi);
            return v > 0 ? ThrottleCurve(v, g_cfg.triggerThreshold * 0.5f) : 1.0f;
        };
        ThrottleSet(player, factor(GI_R1), factor(GI_Square));
    }
    for (auto& k : kB2) {
        float v = value(k.gi);
        if (v <= 0) continue;
        b2 &= ~(1 << k.bit);
        press(k.off, v);
        if (k.gi == GI_L1 && v > 0.5f) b2 &= ~1;   // hard pull = L2 / R2, as the stock conversion does
        if (k.gi == GI_R1 && v > 0.5f) b2 &= ~2;
    }
    // Trick variations: in the air the game reads Square (its brake role) with the trick buttons, e.g. the
    // lander versions. With the Triggers layout that role is on LT and face Square/X is the clutch, so the face
    // button sends Square too while airborne and for 0.4 s after landing (on the ground it stays the clutch;
    // braking with it would slow the bike).
    if (player == 0 && riding && GameInputControl(s.kind, GI_Square, true) != VBTN_X && (s.buttons >> VBTN_X & 1) &&
        MsSinceAirborne() < 400) {
        b2 &= ~(1 << 7);
        self[0x2B] = 0xFF;
    }
    if (value(GI_RotL) > 0) self[0x30] |= 1;
    if (value(GI_RotR) > 0) self[0x30] |= 2;
    static const struct { int gi, bit; } kB1[] = {{GI_Select, 0}, {GI_L3, 1}, {GI_R3, 2}, {GI_Start, 3}};
    for (auto& k : kB1)
        if (value(k.gi) > 0) b1 &= ~(1 << k.bit);
    static const struct { int vb, bit, off; } kDpad[] = {
        {VBTN_DUP, 4, 0x26}, {VBTN_DRIGHT, 5, 0x24}, {VBTN_DDOWN, 6, 0x27}, {VBTN_DLEFT, 7, 0x25}};
    for (auto& k : kDpad)
        if (s.buttons >> k.vb & 1) { b1 &= ~(1 << k.bit); self[k.off] = 0xFF; }
    self[0x1E] = b1;
    self[0x1F] = b2;

    // Gyro steering ([Controls] Steering=gyro): the controller's tilt is added to the left stick, only while riding
    // (menus keep the stick alone). In the air too, like the stick: turning there sets up the landing (a 1.5 test
    // build ignored tilt during jumps; the user missed that control, 2026-12-20).
    float lx = s.lx;
    if (g_cfg.gyroSteering && s.tiltValid && riding) lx = std::clamp(lx + GyroSteerValue(s.tilt), -1.0f, 1.0f);
    // sticks: controller wins when it is off centre (keyboard keeps working otherwise)
    if (std::fabs(s.rx) > 0.01f || std::fabs(s.ry) > 0.01f) { self[0x20] = StickByte(s.rx); self[0x21] = StickByte(s.ry); }
    if (std::fabs(lx) > 0.01f || std::fabs(s.ly) > 0.01f) { self[0x22] = StickByte(lx); self[0x23] = StickByte(s.ly); }

    if (b1 != 0xFF || b2 != 0xFF || self[0x30]) self[0xEC] = 1;
    if (!(b1 & 0x08) || !(b2 & 0x40)) self[0xED] = 1;
    if (player == 0 && !(b2 & 0x08)) g_gasPressure = std::max<uint8_t>(self[0x2D], 0x40);
}
void __fastcall PadUpdateHook(uint8_t* self, void* edx, int arg) {
    PadUpdate(self, edx, arg);
    if (const float m = MouseSteer(); *(int*)(self + 0xC) == 0 && m != 0 && self[0xE0] && !PhotoBlocksInput())   // on top of the stick or the keys
        self[0x22] = StickByte(std::clamp(self[0x22] / 127.5f - 1.0f + m, -1.0f, 1.0f));
    if (*(int*)(self + 0xC) == 0) { KonamiTick(self); DirtWash(); EngineSoundTick(); NetRidersTick(); }
}
// ---- console button prompts ------------------------------------------------------------------
// Glyph (as a hex-digit char) for a controller button. Both fonts: 0 Y/Triangle, 1 X/Square, 2 B/Circle,
// 3 A/Cross. PlayStation font: 14 L1, 15 R1, 16 L2, 17 R2. Xbox font: 14 LT, 15 RT (no LB/RB glyphs).
// 0 = no matching glyph, leave the prompt alone.
uint8_t GasGlyph(int vbtn, bool ps) {
    switch (vbtn) {
        case VBTN_Y: return '0';
        case VBTN_X: return '1';
        case VBTN_B: return '2';
        case VBTN_A: return '3';
        case VBTN_LB: return ps ? 'e' : 0;
        case VBTN_RB: return ps ? 'f' : 0;
        case VBTN_LT: return ps ? 'g' : 'e';
        case VBTN_RT: return ps ? 'h' : 'f';
        default: return 0;
    }
}

// Button codes in text: \b<digit/letter> = 0..31. 22 (\bm) and 23 (\bn) are "accept" and "back"; the PC
// build only turned those into Enter/Esc names on its keyboard path, so on the icon path they fell
// through to icon 0 (Triangle). Map them to the real accept/back buttons (Cross/A, Circle/B).
// 24 (\bo, "Preview" in the Playlist, "Delete") is pad_option, the game's X/Square on PC: shown as the button
// that sends Square in menus. (25 \bp = pad_space = Y/Triangle already lands on icon 0; no game text uses
// \m codes from 24 up, so this doesn't touch meta lookups.) Codes 24-31 have no glyph of their own: the
// Xbox table in MenuButtonRemap.qb says which event each one is.
using ParseButton_t = int(__cdecl*)(const char*);
int __cdecl ParseButtonHook(const char* p) {
    int n = ((ParseButton_t)0x401E90)(p);
    if (!g_glyphPrompts) return n;   // keyboard names: the game's own Enter / Esc
    if (n == 22) return 3;
    if (n == 23) return 2;
    auto glyph = [](uint8_t c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    const PadKind kind = (PadKind)g_p1Kind.load();
    if (n == 24) {
        uint8_t c = GasGlyph(GameInputControl(kind, GI_Square, false), g_psPrompts);
        if (c) return glyph(c);
    }
    // 26 / 27 (\bq \br "Rotate" in the bike shop) = pad_l2 / pad_r2 = the Xbox White / Black buttons, which the
    // pad sends from the rotate controls (+0x30 bits). Shown as those buttons (LB/RB -> L1/R1 in the PlayStation
    // font); the Xbox font has no LB/RB, so there White / Black (glyphs 16 / 17, L2 / R2 in the PS font).
    if (n == 26 || n == 27) {
        uint8_t c = GasGlyph(GameInputControl(kind, n == 26 ? GI_RotL : GI_RotR, false), g_psPrompts);
        return c ? glyph(c) : n == 26 ? 16 : 17;
    }
    return n;
}

// Key names with keyboard prompts: the renderers draw \b codes as the bound key's name from 0x569D50 (in the game's
// key-name yellow, 0xC8B408). Codes 28-31 (\bs \bt \bu \bv) appear in no game text and are bound to nothing; photo
// mode's help bar uses them for its own keys (user 2026-12-21: "the keyboard control guides arent yellow like the
// rest"), so they read like every other key name.
using KeyName_t = const char*(__cdecl*)(int);
const char* __cdecl KeyNameHook(int code) {
    static const char* const kOwn[4] = {"TAB", "H", "R", "SPACE"};
    if (code >= 28 && code <= 31) return kOwn[code - 28];
    if (code == 26 && PhotoActive()) return "M";   // (the bike shop's Rotate elsewhere)
    return ((KeyName_t)0x569D50)(code);
}

bool SonyControllerPresent() {
    HDEVINFO set = SetupDiGetClassDevsA(&GUID_DEVINTERFACE_HID, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    SP_DEVICE_INTERFACE_DATA ifd{sizeof ifd};
    for (DWORD i = 0; !found && SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVINTERFACE_HID, i, &ifd); ++i) {
        char buf[1024];
        auto* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_A*)buf;
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!SetupDiGetDeviceInterfaceDetailA(set, &ifd, det, sizeof buf, nullptr, nullptr)) continue;
        std::string path = det->DevicePath;
        std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (path.find("vid_054c") != std::string::npos || path.find("vid&0002054c") != std::string::npos) found = true;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

// Button icons on or off (keyboard key names). Game thread only (the text renderers run there).
// 0x5AFD35: PC build sends most buttons to the keyboard-name path; the jump takes the glyph path.
// 0x5B0CA0 (second text renderer: help screens, tutorial pages): same check at 0x5B0DDC.
void SetGlyphPrompts(bool on) {
    if (!g_promptPatchOk || on == g_glyphPrompts) return;
    if (on) {
        Write(0x5AFD35, "\xEB\x7C", 2);                                   // jmp 0x5AFDB3
        if (g_promptPatch2) Write(0x5B0DDC, "\xE9\x84\x00\x00\x00", 5);   // jmp 0x5B0E65 (glyph path)
    } else {
        Write(0x5AFD35, "\x83\xF8", 2);
        if (g_promptPatch2) Write(0x5B0DDC, "\x83\xFD\x04\x72\x0F", 5);
    }
    g_glyphPrompts = on;
}

void PatchPrompts() {
    if (!Matches(0x5AFD35, "\x83\xF8\x04\x72\x0F", 5)) { Log("prompt patch: unexpected bytes, skipped"); return; }
    g_promptPatch2 = Matches(0x5B0DDC, "\x83\xFD\x04\x72\x0F", 5);
    g_promptPatchOk = true;
    const bool keyboard = g_cfg.buttonPrompts == "keyboard";
    SetGlyphPrompts(!keyboard);
    Log("console prompts %s (renderers: main ok, help %s)", keyboard ? "off: keyboard names" : "on", g_promptPatch2 ? "ok" : "FAILED");
    int hooked = 0;
    for (uintptr_t site : {0x5AFCEBu, 0x5AFD13u, 0x5AFD2Du, 0x5B0DA7u, 0x5B0DD2u})
        hooked += HookCall(site, (void*)&ParseButtonHook, 0x401E90) != 0;
    Log("accept/back prompt hooks: %d/5", hooked);
    int named = 0;
    for (uintptr_t site : {0x5AFD4Au, 0x5B0E07u, 0x5B0E53u}) named += HookCall(site, (void*)&KeyNameHook, 0x569D50) != 0;
    Log("own key name hooks: %d/3", named);

    bool ps = !keyboard && (g_cfg.buttonPrompts == "playstation" ||
                            (g_cfg.buttonPrompts == "auto" && SonyControllerPresent()));
    if (ps) {
        if (Matches(0x633214, "ButtonsXbox\0", 12)) {
            Write(0x633214, "ButtonsPs2\0\0", 12);
            g_psPrompts = true;
            Log("prompt font: PlayStation");
        } else {
            Log("prompt font: unexpected string, left as is");
        }
    } else {
        Log("prompt font: Xbox");
    }
    // set-up call of the button font (0x5763E8: call 0x576150) -> also set up the other font, for live switching
    if (!HookCall(0x5763E8, (void*)&FontSetupHook, 0x576150))
        Log("prompt font switching: unexpected bytes, fixed at start-up choice");
}

}  // namespace

// The game's permanent string pool (0x4108A0, used while scripts load): text is appended to one buffer of
// 280,000 bytes / 8,000 entries set up at 0x409DF1 (push 8000; push 0x445C0; call 0x410980), with no bounds
// check. The stock scripts nearly fill it; with Better MTX's menu text (and more so with other script mods) it ran
// past the end and overwrote whatever followed on the heap: found 2026-12-19 with page heap (write at
// 0x4108FA, 279,916 of 280,000 bytes used). That was behind the random crashes (0x5B0B01, 0x4103D3), the heap
// freezes after races and the hangs on quit. Now 1 MB / 32,768 entries.
static void PatchStringPool() {
    const char want[] = "\x68\x40\x1f\x00\x00\x68\xc0\x45\x04\x00\xe8";
    if (!Matches(0x409DF1, want, sizeof want - 1)) { Log("string pool: unexpected bytes, not enlarged"); return; }
    uint32_t entries = 0x8000, bytes = 0x100000;
    Write(0x409DF2, &entries, 4);
    Write(0x409DF7, &bytes, 4);
    Log("string pool enlarged to %u bytes, %u entries", bytes, entries);
}

// The loading bar builds one RGB triple per scaled pixel in [0x73E9E0, 0x7425E0).
// At 3840 wide the default 280 pixels become 1680, overwriting the loading screen
// pointer at 0x742604. Limit only the gradient loop, not the on-screen bar width.
static __declspec(naked) void LoadingGradientCount() {
    __asm {
        mov eax, 0x5FB678   // original conversion: ST(0) -> EDX:EAX
        call eax
        cmp eax, 1280
        jle done
        mov eax, 1280
    done:
        ret
    }
}

// Two crashes in the game's script engine, from crash dumps (1.5.1).
//  * ForEachIn (0x4F4730, table entry 0x65B30C) with a list that doesn't exist reads address 8 (0x4F47FA; Paddock with a save
//    that refers to content the data doesn't have). Now nothing to go through: the script goes on.
//  * 0x4103B0 drops a script from the cache; when the cache's table is already gone (quitting) it reads next to address 0
//    (0x4103D3). The game's own check there tests the entry's address, which is never 0: it now tests the table's
//    (test eax,eax -> test edx,edx), and returns as for a script that isn't in it.
using CFunc_t = bool(__cdecl*)(void* params, void* script);
static bool __cdecl ForEachInHook(void* params, void* script) {
    void* list = nullptr;
    using GetArray_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, void** out, int required);
    ((GetArray_t)0x411010)(params, nullptr, 0, &list, 0);
    if (!list) {
        static int told = 0;
        if (told < 5) { ++told; Log("scripts: ForEachIn without its list, skipped (this crashed the game)"); }
        return true;
    }
    return ((CFunc_t)0x4F4730)(params, script);
}
static void PatchScriptCrashes() {
    int ok = 0;
    if (Matches(0x65B30C, "\x30\x47\x4F\x00", 4) && Matches(0x4F4730, "\x6A\xFF\x68\x2B\x12\x61\x00", 7)) {
        const uint32_t fn = (uint32_t)(uintptr_t)&ForEachInHook;
        Write(0x65B30C, &fn, 4);
        ++ok;
    }
    if (Matches(0x4103CC, "\x8D\x04\x82\x85\xC0\x74\x3A", 7)) { Write(0x4103CF, "\x85\xD2", 2); ++ok; }
    Log("script crash fixes: %d/2", ok);
}

void ApplyGamePatches() {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const char* name = std::strrchr(exe, '\\');
    if ((uintptr_t)GetModuleHandleA(nullptr) != 0x400000 || !name || _stricmp(name + 1, "MTX.exe")) {
        Log("host is not MTX.exe, game patches skipped");
        return;
    }
    // 0x56AAD3: call 0x56A370; 0x56AD80: jmp 0x56A370 (tail call from the pad-type dispatcher)
    bool callOk = *(uint8_t*)0x56AAD3 == 0xE8 && 0x56AAD8 + *(int32_t*)0x56AAD4 == 0x56A370;
    bool jmpOk = *(uint8_t*)0x56AD80 == 0xE9 && 0x56AD85 + *(int32_t*)0x56AD81 == 0x56A370;
    if (callOk && jmpOk) {
        g_padUpdate = (PadUpdate_t)0x56A370;
        int32_t rel = (int32_t)((uintptr_t)&PadUpdateHook - 0x56AAD8);
        Write(0x56AAD4, &rel, 4);
        rel = (int32_t)((uintptr_t)&PadUpdateHook - 0x56AD85);
        Write(0x56AD81, &rel, 4);
        Log("pad packet hook installed (layout %s)", g_cfg.layout.c_str());
    } else {
        Log("pad packet hook: unexpected bytes, skipped");
    }
    PatchPrompts();
    PatchStringPool();
    PatchScriptCrashes();
    if (!HookCall(0x5A042B, (void*)&LoadingGradientCount, 0x5FB678))
        Log("loading bar: unexpected conversion call, gradient limit not applied");
    if (!(g_test.skip & 0x1)) InstallFrameLimiter();
    if (!(g_test.skip & 0x2)) InstallAudioHooks();
    if (!(g_test.skip & 0x4)) InstallBikeColorHook();
    if (!(g_test.skip & 0x8)) InstallTerrainHook();
    if (!(g_test.skip & 0x100)) InstallWater();
    if (!(g_test.skip & 0x8)) { InstallRuts(); InstallRainLens(); }
    if (!(g_test.skip & 0x2000)) InstallWorldDraw();
    if (!(g_test.skip & 0x10)) InstallThrottleHook();
    if (!(g_test.skip & 0x20)) InstallUnits();
    if (!(g_test.skip & 0x40)) InstallIntroHook();
    if (!(g_test.skip & 0x80)) InstallPspMusic();
    if (!(g_test.skip & 0x80)) InstallPs2Movies();
    if (!(g_test.skip & 0x100)) { InstallBrightness(); InstallPs2Palette(); InstallPs2Particles(); }
    if (!(g_test.skip & 0x200)) InstallDisplayMode();
    if (!(g_test.skip & 0x400)) InstallCamera();        // photo mode's free camera, Field of View, more ride cameras
    if (!(g_test.skip & 0x800)) InstallPhotoEngine();   // photo mode: frozen texture animation, pause menu, game motion blur
    if (!(g_test.skip & 0x1000)) InstallShadows();       // soft shadow edges
}

bool HookImportThunk(uintptr_t thunk, uintptr_t slot, void* hook) {
    uint8_t want[6] = {0xFF, 0x25};
    std::memcpy(want + 2, &slot, 4);
    if (IsBadReadPtr((void*)thunk, 6) || std::memcmp((void*)thunk, want, 6)) return false;
    uint8_t b[6] = {0xE9, 0, 0, 0, 0, 0x90};
    int32_t rel = (int32_t)((uintptr_t)hook - (thunk + 5));
    std::memcpy(b + 1, &rel, 4);
    DWORD old;
    if (!VirtualProtect((void*)thunk, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy((void*)thunk, b, 6);
    VirtualProtect((void*)thunk, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)thunk, 6);
    return true;
}

uint8_t GameGasPressure() { return g_gasPressure; }
bool PS2PadHookActive() { return g_padUpdate != nullptr; }
bool GameInFrontEnd() { return g_frontEnd.load(std::memory_order_relaxed); }

// [Display] ButtonPrompts changed in the settings menu (game thread): icons <-> keyboard names now; the icon font
// (auto / PlayStation / Xbox) follows on the next pad update.
void ApplyButtonPrompts() { ApplyPromptMode("setting changed"); }

// Help pages for player 1's controller: PlayStation art for a PlayStation pad (or when the icon setting says so),
// Xbox art otherwise.
bool __cdecl MTXE_PlayStationPad(void* /*params*/, void* /*script*/) {
    const std::string& m = g_cfg.buttonPrompts;
    if (m == "playstation") return true;
    if (m == "xbox") return false;
    PadKind k = (PadKind)g_p1Kind.load();
    return k == PadKind::DualShock4 || k == PadKind::DualSense || k == PadKind::DualShock3;
}

// Photo mode page: what the game's prompts draw right now (icons or key names, which icon font). Read from the
// renderer's own state, so the page's \b codes and its plain text always agree (2026-12-20 screenshot: the page
// was made for PlayStation icons while the help bar drew key names).
int PromptStyleNow() {
    if (g_promptPatchOk) return !g_glyphPrompts ? 0 : g_psPrompts ? 2 : 1;
    const std::string& m = g_cfg.buttonPrompts;
    if (m == "keyboard" || (m == "auto" && g_kbActive)) return 0;
    if (m == "playstation") return 2;
    if (m == "xbox") return 1;
    PadKind k = (PadKind)g_p1Kind.load();
    return k == PadKind::DualShock4 || k == PadKind::DualSense || k == PadKind::DualShock3 ? 2 : 1;
}

