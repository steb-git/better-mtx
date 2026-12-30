// In-game settings page: Options > Better MTX (Display, Controls, Vibration, Xbox, DualShock 4, DualSense).
// The pages and their value lists are QB data written by Setup (tools\menu_settings.py, keep the two in step:
// option names and list lengths). Values are list indexes; this file maps them to the settings.
// All calls come from the game's script interpreter, i.e. the game thread.
#include "settings_menu.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "config.h"
#include "discord.h"
#include "display.h"
#include "ds4_speaker.h"
#include "log.h"
#include "names.h"
#include "pads.h"
#include "patches.h"
#include "units.h"
#include "photo_engine.h"

namespace {

// ---- script parameter access (same CStruct helpers as brightness.cpp) ----------------------------
using GetChecksum_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, uint32_t* out, int required);
using GetInteger_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, int* out, int required);
using AddInteger_t = void(__fastcall*)(void* cstruct, void* edx, uint32_t name, int value);
const GetChecksum_t GetChecksum = (GetChecksum_t)0x411100;
const GetInteger_t GetInteger = (GetInteger_t)0x410D80;
const AddInteger_t AddInteger = (AddInteger_t)0x4121B0;
constexpr uint32_t kValue = 0xE288A7CB;   // 'value'

// QB name checksum: CRC-32 of the lower-case name without the final inversion.
uint32_t Crc(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)tolower((unsigned char)*s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c;
}

// ---- pending edits -------------------------------------------------------------------------------
// The pages change g_edit only; MTXE_ApplySettings (run when a page is left with Done or Back, i.e. when the
// Better MTX page comes back) copies the changes into the live settings, switches what needs switching
// (window mode, button icons, Discord, layout, DS4 speaker) and saves the file. Nothing waits for a restart.
Config g_edit;
bool g_dirty = false;
unsigned g_ds4Custom = 0, g_ds5Custom = 0;
bool g_ready = false;

const char* kWindow[] = {"windowed", "borderless", "fullscreen"};
// Window Size; index 6 = Custom (the last size the window was dragged to, or the one from the settings file).
const char* kWinSize[] = {"fit", "720p", "900p", "1080p", "1440p", "2160p"};
std::string g_customSize;
const char* kPrompts[] = {"auto", "playstation", "xbox", "keyboard"};
const char* kLayout[] = {"triggers", "xbox", "ps2"};
// Lightbar presets; index 9 = Custom (the colour from the settings file at start).
const unsigned kColours[] = {0xFFC800, 0xFF6600, 0xFF0000, 0xFF3399, 0x8000FF, 0x0040FF, 0x00C8FF, 0x00FF40, 0xFFFFFF};
constexpr int kColourCount = 10;

int IndexOf(const char* const* list, int n, const std::string& s) {
    for (int i = 0; i < n; ++i)
        if (s == list[i]) return i;
    return 0;
}
// 0 = Off, 1..15 = 10..150 %
int PctGet(bool on, float scale) { return on ? std::clamp((int)std::lround(scale * 10.0f), 1, 15) : 0; }
void PctSet(int v, bool& on, float& scale) { on = v > 0; if (v > 0) scale = v / 10.0f; }
int LevelGet(float level) { return std::clamp((int)std::lround(level * 10.0f), 0, 15); }   // 0 = Off .. 1.5
int StartGet(float v) { return std::clamp((int)std::lround(v * 20.0f), 0, 9); }
int FullGet(float v) { return std::clamp((int)std::lround((v - 0.5f) * 20.0f), 0, 10); }
int NowGet(bool gas) {   // the live readings, with the values on the page (0..20 = 0..100 %)
    const PadState s = PadsGet(0);
    const float v = gas ? TriggerRange(s.rtRaw, g_edit.gasStart, g_edit.gasFull) : TriggerRange(s.ltRaw, g_edit.brakeStart, g_edit.brakeFull);
    return std::clamp((int)std::lround(v * 20.0f), 0, 20);
}
int ColourGet(unsigned c) {
    for (int i = 0; i < 9; ++i)
        if (kColours[i] == c) return i;
    return 9;
}
unsigned ColourSet(int v, unsigned custom) { return v < 9 ? kColours[v] : custom; }

struct Opt {
    const char* name;
    int count;   // entries in the QB list
    int (*get)();
    void (*set)(int);
    uint32_t key = 0;
};

Opt g_opts[] = {
    // Display
    {"window_mode", 3, [] { return IndexOf(kWindow, 3, g_edit.windowMode); }, [](int v) { g_edit.windowMode = kWindow[v]; }},
    {"window_size", 7, [] { for (int i = 0; i < 6; ++i) if (g_edit.windowSize == kWinSize[i]) return i; return 6; },
     [](int v) { g_edit.windowSize = v < 6 ? kWinSize[v] : g_customSize.empty() ? std::string("fit") : g_customSize; }},
    {"render_size", 2, [] { return g_edit.renderWindow ? 0 : 1; }, [](int v) { g_edit.renderWindow = v == 0; }},   // at the next start
    {"button_icons", 4, [] { return IndexOf(kPrompts, 4, g_edit.buttonPrompts); }, [](int v) { g_edit.buttonPrompts = kPrompts[v]; }},
    {"stretch_ui", 2, [] { return g_edit.uiKeep43 ? 0 : 1; }, [](int v) { g_edit.uiKeep43 = v == 0; }},
    {"discord", 2, [] { return g_edit.discordEnable ? 1 : 0; },
     [](int v) { g_edit.discordEnable = v != 0; }},
    {"units", 2, [] { return g_edit.metric ? 1 : 0; }, [](int v) { g_edit.metric = v != 0; }},
    {"alert_lost", 2, [] { return g_edit.disconnectPopup ? 1 : 0; }, [](int v) { g_edit.disconnectPopup = v != 0; }},
    {"alert_apps", 2, [] { return g_edit.mapperWarning ? 1 : 0; }, [](int v) { g_edit.mapperWarning = v != 0; }},
    {"skip_intro", 2, [] { return g_edit.skipIntro ? 1 : 0; }, [](int v) { g_edit.skipIntro = v != 0; }},
    // Controls
    {"layout", 3, [] { return IndexOf(kLayout, 3, g_edit.layout); }, [](int v) { g_edit.layout = kLayout[v]; }},
    {"split_players", 2, [] { return g_edit.splitPlayers ? 1 : 0; }, [](int v) { g_edit.splitPlayers = v != 0; }},
    {"stick_deadzone", 16, [] { return std::clamp((int)std::lround(g_edit.stickDeadzone * 50.0f), 0, 15); },
     [](int v) { g_edit.stickDeadzone = v * 0.02f; }},
    {"trigger_point", 10, [] { return std::clamp((int)std::lround(g_edit.triggerThreshold * 20.0f) - 1, 0, 9); },
     [](int v) { g_edit.triggerThreshold = (v + 1) * 0.05f; }},
    // Trigger Calibration: percent of the pull, steps of 5 (Start 0..45, Full 50..100)
    {"gas_start", 10, [] { return StartGet(g_edit.gasStart); }, [](int v) { g_edit.gasStart = v * 0.05f; }},
    {"gas_full", 11, [] { return FullGet(g_edit.gasFull); }, [](int v) { g_edit.gasFull = 0.5f + v * 0.05f; }},
    {"brake_start", 10, [] { return StartGet(g_edit.brakeStart); }, [](int v) { g_edit.brakeStart = v * 0.05f; }},
    {"brake_full", 11, [] { return FullGet(g_edit.brakeFull); }, [](int v) { g_edit.brakeFull = 0.5f + v * 0.05f; }},
    {"gas_now", 21, [] { return NowGet(true); }, [](int) {}},
    {"brake_now", 21, [] { return NowGet(false); }, [](int) {}},
    {"analog_triggers", 2, [] { return g_edit.analogTriggers ? 1 : 0; }, [](int v) { g_edit.analogTriggers = v != 0; }},
    {"steering", 3, [] { return g_edit.mouseSteering ? 2 : g_edit.gyroSteering ? 1 : 0; }, [](int v) { g_edit.gyroSteering = v == 1; g_edit.mouseSteering = v == 2; }},
    {"steer_sensitivity", 10, [] { return std::clamp((g_edit.mouseSteering ? g_edit.mouseSensitivity : g_edit.gyroSensitivity) - 1, 0, 9); },   // 1..10, of what is chosen above
     [](int v) { (g_edit.mouseSteering ? g_edit.mouseSensitivity : g_edit.gyroSensitivity) = v + 1; }},
    // Camera
    {"field_of_view", 9, [] { return std::clamp(g_edit.fovOffset / 5 + 2, 0, 8); }, [](int v) { g_edit.fovOffset = (v - 2) * 5; }},
    {"extra_cameras", 2, [] { return g_edit.extraCameras ? 1 : 0; }, [](int v) { g_edit.extraCameras = v != 0; }},
    {"camera_motion", 11, [] { return std::clamp(g_edit.cameraMotion, 0, 10); }, [](int v) { g_edit.cameraMotion = v; }},
    // Advanced Display: on / off; the ini keeps the levels (SpeedBlur 1-3, SoftShadows 1-2) for whoever wants them
    {"speed_blur", 11, [] { return std::clamp(g_edit.speedBlur, 0, 10); }, [](int v) { g_edit.speedBlur = v; }},   // Off, 1..10
    {"soft_shadows", 2, [] { return g_edit.softShadows > 0 ? 1 : 0; },
     [](int v) { g_edit.softShadows = v ? (g_edit.softShadows > 0 ? g_edit.softShadows : 1) : 0; }},
    {"smooth_edges", 2, [] { return g_edit.smoothEdges ? 1 : 0; }, [](int v) { g_edit.smoothEdges = v != 0; }},
    {"real_lighting", 2, [] { return g_edit.realisticLighting ? 1 : 0; }, [](int v) { g_edit.realisticLighting = v != 0; }},
    {"surface_detail", 2, [] { return g_edit.surfaceDetail ? 1 : 0; }, [](int v) { g_edit.surfaceDetail = v != 0; }},
    {"sun_rays", 2, [] { return g_edit.sunRays ? 1 : 0; }, [](int v) { g_edit.sunRays = v != 0; }},
    {"ground_fog", 2, [] { return g_edit.groundFog ? 1 : 0; }, [](int v) { g_edit.groundFog = v != 0; }},
    {"contrast", 11, [] { return std::clamp(g_edit.contrast, 0, 10); }, [](int v) { g_edit.contrast = v; }},
    {"supersampling", 4, [] { return std::clamp(g_edit.supersampling, 1, 4) - 1; }, [](int v) { g_edit.supersampling = v + 1; }},
    {"sharpening", 11, [] { return std::clamp(g_edit.sharpening, 0, 10); }, [](int v) { g_edit.sharpening = v; }},
    {"frame_rate", 3, [] { return g_edit.frameRate == 24 ? 0 : g_edit.frameRate == 30 ? 1 : 2; }, [](int v) { g_edit.frameRate = v == 0 ? 24 : v == 1 ? 30 : 60; }},
    {"extra_dirt", 2, [] { return g_edit.extraDirt ? 1 : 0; }, [](int v) { g_edit.extraDirt = v != 0; }},
    {"vignette", 4, [] { return std::clamp(g_edit.vignette, 0, 3); }, [](int v) { g_edit.vignette = v; }},
    // Vibration
    {"game_rumble", 16, [] { return PctGet(g_edit.rumble, g_edit.rumbleScale); }, [](int v) { PctSet(v, g_edit.rumble, g_edit.rumbleScale); }},
    {"engine_buzz", 16, [] { return PctGet(g_edit.engineRumble, g_edit.engineRumbleScale); },
     [](int v) { PctSet(v, g_edit.engineRumble, g_edit.engineRumbleScale); }},
    {"idle_buzz", 11, [] { return std::clamp((int)std::lround(g_edit.engineIdle * 10.0f), 0, 10); }, [](int v) { g_edit.engineIdle = v / 10.0f; }},
    {"ground_rumble", 2, [] { return g_edit.groundRumble ? 1 : 0; }, [](int v) { g_edit.groundRumble = v != 0; }},
    {"brake_feel", 2, [] { return g_edit.brakeGrind ? 1 : 0; }, [](int v) { g_edit.brakeGrind = v != 0; }},
    // Xbox
    {"impulse_triggers", 16, [] { return PctGet(g_edit.triggerRumble, g_edit.triggerRumbleScale); },
     [](int v) { PctSet(v, g_edit.triggerRumble, g_edit.triggerRumbleScale); }},
    {"engine_trigger", 2, [] { return g_edit.xboxEngineTriggers ? 1 : 0; }, [](int v) { g_edit.xboxEngineTriggers = v != 0; }},
    {"ground_triggers", 2, [] { return g_edit.xboxTerrainTriggers ? 1 : 0; }, [](int v) { g_edit.xboxTerrainTriggers = v != 0; }},
    {"landing_kicks", 2, [] { return g_edit.xboxLandingTriggers ? 1 : 0; }, [](int v) { g_edit.xboxLandingTriggers = v != 0; }},
    // DualShock 4
    {"ds4_lightbar", 2, [] { return g_edit.ds4Lightbar ? 1 : 0; }, [](int v) { g_edit.ds4Lightbar = v != 0; }},
    {"ds4_colour", kColourCount, [] { return ColourGet(g_edit.lightbarColor); }, [](int v) { g_edit.lightbarColor = ColourSet(v, g_ds4Custom); }},
    {"ds4_bike_colour", 2, [] { return g_edit.lightbarBikeColor ? 1 : 0; }, [](int v) { g_edit.lightbarBikeColor = v != 0; }},
    {"ds4_speaker", 2, [] { return g_edit.speakerEnable ? 1 : 0; }, [](int v) { g_edit.speakerEnable = v != 0; }},
    {"ds4_volume", 11, [] { return std::clamp((int)std::lround(g_edit.speakerVolume * 10.0f / 79.0f), 0, 10); },
     [](int v) { g_edit.speakerVolume = (int)std::lround(v * 7.9f); }},
    {"ds4_menu_sounds", 16, [] { return LevelGet(g_edit.speakerUI); }, [](int v) { g_edit.speakerUI = v / 10.0f; }},
    {"ds4_engine_sound", 16, [] { return LevelGet(g_edit.speakerEngine); }, [](int v) { g_edit.speakerEngine = v / 10.0f; }},
    {"ds4_voices", 16, [] { return LevelGet(g_edit.speakerVoice); }, [](int v) { g_edit.speakerVoice = v / 10.0f; }},
    // DualSense
    {"ds5_adaptive", 2, [] { return g_edit.adaptiveTriggers ? 1 : 0; }, [](int v) { g_edit.adaptiveTriggers = v != 0; }},
    {"ds5_lightbar", 2, [] { return g_edit.ds5Lightbar ? 1 : 0; }, [](int v) { g_edit.ds5Lightbar = v != 0; }},
    {"ds5_colour", kColourCount, [] { return ColourGet(g_edit.ds5LightbarColor); },
     [](int v) { g_edit.ds5LightbarColor = ColourSet(v, g_ds5Custom); }},
    {"ds5_bike_colour", 2, [] { return g_edit.ds5LightbarBikeColor ? 1 : 0; }, [](int v) { g_edit.ds5LightbarBikeColor = v != 0; }},
};

Opt* Find(void* params) {
    if (!g_ready || !params) return nullptr;
    static const uint32_t kOpt = Crc("mtxe_opt");
    uint32_t key = 0;
    if (!GetChecksum(params, nullptr, kOpt, &key, 0)) return nullptr;
    for (auto& o : g_opts)
        if (o.key == key) return &o;
    return nullptr;
}

}  // namespace

// The picture's own settings show at once, while one goes through them (user 2026-12-28: "make the look settings (classic/better) load immediately upon
// setting"); saved like all others when the page is left.
static bool g_lookChanged = false;
static bool g_pictureRows = false;   // Supersampling to be shown again (the card refused a size)
static void LookNow() {
    const Config& e = g_edit;
    Config& c = g_cfg;
    auto set = [](auto& dst, const auto& src) { if (dst != src) { dst = src; g_lookChanged = true; } };
    set(c.realisticLighting, e.realisticLighting); set(c.surfaceDetail, e.surfaceDetail); set(c.sunRays, e.sunRays); set(c.groundFog, e.groundFog);
    set(c.extraDirt, e.extraDirt); set(c.vignette, e.vignette); set(c.softShadows, e.softShadows); set(c.smoothEdges, e.smoothEdges);
    set(c.contrast, e.contrast); set(c.sharpening, e.sharpening); set(c.frameRate, e.frameRate); set(c.speedBlur, e.speedBlur); set(c.fovOffset, e.fovOffset);
}
// The FPS unlock's two rows (plugin/fps) are its own; the values are kept with ours, in the same file, and saved like ours when the page is left.
static int* UnlockOption(Config& c, const char* name) {
    return !std::strcmp(name, "fpsLimit") ? &c.fpsLimit : !std::strcmp(name, "vsync") ? &c.vsync : nullptr;
}
extern "C" __declspec(dllexport) int BetterMTXGetOption(const char* name) {
    const int* v = UnlockOption(g_cfg, name);
    return v ? *v : 0;
}
extern "C" __declspec(dllexport) void BetterMTXSetOption(const char* name, int value) {
    int* v = UnlockOption(g_cfg, name);
    if (!v || *v == value) return;
    *v = *UnlockOption(g_edit, name) = value;
    g_dirty = g_lookChanged = true;
}
static void ResetEdit() {
    g_edit = g_cfg;
    g_dirty = false;
}

void SettingsInit() {
    for (auto& o : g_opts) o.key = Crc(o.name);
    g_ds4Custom = g_cfg.lightbarColor;
    g_ds5Custom = g_cfg.ds5LightbarColor;
    if (IndexOf(kWinSize, 6, g_cfg.windowSize) == 0 && g_cfg.windowSize != "fit") g_customSize = g_cfg.windowSize;
    g_ready = true;
    ResetEdit();
}

void SettingsMapperWarningOff() {
    g_cfg.mapperWarning = g_edit.mapperWarning = false;
    SettingsSave();
}

void SettingsSave() {
    if (!g_ready) return;
    if (!SaveConfig(g_cfg)) Log("settings menu: could not save " BMTX_FILE ".ini");
}

// option_read_script: put the current list index into the calling script's params (like the game's GetRandomMode).
bool __cdecl MTXE_GetOption(void* params, void* script) {
    Opt* o = Find(params);
    void* out = script ? *(void**)((uint8_t*)script + 0x14) : nullptr;
    if (o && out) AddInteger(out, nullptr, kValue, std::clamp(o->get(), 0, o->count - 1));
    return true;
}

static bool g_steerRow = false;   // Steering changed: the sensitivity row below shows the other one's

// option_write_script: 'value' = the new list index. Kept until the page is left.
bool __cdecl MTXE_SetOption(void* params, void* /*script*/) {
    Opt* o = Find(params);
    int v = 0;
    if (o && GetInteger(params, nullptr, kValue, &v, 0)) {
        v = std::clamp(v, 0, o->count - 1);
        o->set(v);
        g_dirty = true;
        LookNow();
        // Lightbar Color: show each colour on the pad while scrolling through them (until the page is left)
        static const uint32_t kDs4Colour = Crc("ds4_colour"), kDs5Colour = Crc("ds5_colour");
        if (o->key == kDs4Colour) PadsSetLedPreview(PadKind::DualShock4, g_edit.lightbarColor);
        if (o->key == kDs5Colour) PadsSetLedPreview(PadKind::DualSense, g_edit.ds5LightbarColor);
        // Window Mode and Window Size take effect at once (saved when the page is left)
        static const uint32_t kWinMode = Crc("window_mode"), kWinSizeKey = Crc("window_size");
        if (o->key == kWinMode) DisplaySetMode(g_edit.windowMode);
        if (o->key == kWinSizeKey) DisplaySetWindowSize(g_edit.windowSize);
        static const uint32_t kSteering = Crc("steering");
        if (o->key == kSteering) g_steerRow = true;
        static const uint32_t kSuper = Crc("supersampling");
        if (o->key == kSuper) DisplaySetSupersampling(g_edit.supersampling);
    }
    return true;
}

static bool g_menuOpen = false;
static DWORD g_menuClosedAt = 0;

// Every menu change applies what was changed (user 2026-12-21: "make sure all the settings are applied instantly
// after pressing done or quitting"): Done / Back to another page, Start to the pause menu, the menus closed. Before,
// moving between our own pages kept the changes pending (a list of page titles, out of date after the rename).
static bool g_exiting = false;
static bool g_lightingPage = false;
static bool g_controlsPage = false;
static bool g_triggerPage = false;   // Trigger Calibration is open: its readings follow the triggers
void SettingsMenuTitle(const std::string& title) {
    g_menuOpen = !title.empty();
    g_triggerPage = title == "Trigger Calibration";
    g_lightingPage = title == "Lighting";
    g_controlsPage = title == "Controls";
    if (!g_menuOpen) g_menuClosedAt = GetTickCount();
    if (g_dirty) {
        Log("settings menu: page left for '%s', applying", g_menuOpen ? title.c_str() : "(menus closed)");
        MTXE_ApplySettings(nullptr, nullptr);
    }
}

// The game closing with changes still pending (closed from a settings page): saved, nothing switched on or off.
void SettingsExit() {
    if (!g_ready || !g_dirty) return;
    g_exiting = true;
    Log("settings menu: game closing, saving the changes");
    MTXE_ApplySettings(nullptr, nullptr);
}

void SettingsPoll() {
    static int gasWas = -1, brakeWas = -1;
    if (!g_triggerPage) gasWas = brakeWas = -1;
    else if (const int gas = NowGet(true), brake = NowGet(false); gas != gasWas || brake != brakeWas) {
        gasWas = gas; brakeWas = brake;
        EngineRunScript("mtxe_refresh_triggers");
    }
    if (g_steerRow) {
        g_steerRow = false;
        if (g_controlsPage) EngineRunScript("mtxe_refresh_steering");
    }
    if (g_pictureRows) {
        g_pictureRows = false;
        if (g_lightingPage) EngineRunScript("mtxe_refresh_picture");
    }
    if (g_dirty && !g_menuOpen && GetTickCount() - g_menuClosedAt > 1000) {
        Log("settings menu: menus closed, applying");
        MTXE_ApplySettings(nullptr, nullptr);
    }
}

// Called by mtxe_create_menu: a page was left (Done or Back). Apply and save what changed.
bool __cdecl MTXE_ApplySettings(void* /*params*/, void* /*script*/) {
    if (!g_exiting) {
        PadsSetLedPreview(PadKind::DualShock4, 0xFFFFFFFFu);   // colour previews end with the page
        PadsSetLedPreview(PadKind::DualSense, 0xFFFFFFFFu);
    }
    if (!g_ready || !g_dirty) return true;
    const Config& e = g_edit;
    Config& c = g_cfg;
    int changed = 0;
    const bool live = !g_exiting;   // closing: only take the values over and save (no window, sound or controller changes)
    auto set = [&](auto& dst, const auto& src) { if (dst != src) { dst = src; ++changed; } };
    // Display
    set(c.uiKeep43, e.uiKeep43);
    bool discordWas = c.discordEnable;
    set(c.discordEnable, e.discordEnable);
    if (live && c.discordEnable != discordWas) { if (c.discordEnable) DiscordStart(); DiscordSetEnabled(c.discordEnable); }
    std::string windowWas = c.windowMode, promptsWas = c.buttonPrompts;
    set(c.windowMode, e.windowMode);
    if (live && c.windowMode != windowWas) DisplaySetMode(c.windowMode);   // a window move now, or a reset next frame
    set(c.renderWindow, e.renderWindow);
    set(c.windowSize, e.windowSize);
    if (live) DisplaySetWindowSize(c.windowSize);
    set(c.buttonPrompts, e.buttonPrompts);
    if (live && c.buttonPrompts != promptsWas) ApplyButtonPrompts();       // icons <-> key names; the font follows
    const bool metricWas = c.metric;
    set(c.metric, e.metric);
    if (live && c.metric != metricWas) UnitsApply();
    set(c.skipIntro, e.skipIntro);   // used at the next start (was missing until 1.5: the switch never saved)
    set(c.disconnectPopup, e.disconnectPopup);   // read live by unplug.cpp / mapper.cpp
    set(c.mapperWarning, e.mapperWarning);
    // Controls
    std::string layoutWas = c.layout;
    set(c.layout, e.layout);
    if (live && c.layout != layoutWas) ApplyLayout();
    set(c.splitPlayers, e.splitPlayers);   // read live by the controller thread and the pad hook
    set(c.stickDeadzone, e.stickDeadzone);
    set(c.triggerThreshold, e.triggerThreshold);
    set(c.gasStart, e.gasStart); set(c.gasFull, e.gasFull);   // read live by the controller thread
    set(c.brakeStart, e.brakeStart); set(c.brakeFull, e.brakeFull);
    set(c.analogTriggers, e.analogTriggers);
    set(c.gyroSteering, e.gyroSteering);   // the controller thread switches the motion sensors to match
    set(c.gyroSensitivity, e.gyroSensitivity);
    set(c.mouseSteering, e.mouseSteering);   // read live by mouse.cpp
    set(c.mouseSensitivity, e.mouseSensitivity);
    // Camera (read live by camera.cpp)
    set(c.fovOffset, e.fovOffset);
    set(c.extraCameras, e.extraCameras);
    set(c.cameraMotion, e.cameraMotion);
    set(c.speedBlur, e.speedBlur);   // read live by ride_blur.cpp
    set(c.softShadows, e.softShadows);   // read live by shadows.cpp
    set(c.smoothEdges, e.smoothEdges);   // read live by photo_fx.cpp
    set(c.realisticLighting, e.realisticLighting);   // read live by lighting.cpp
    set(c.surfaceDetail, e.surfaceDetail);   // read live by surface.cpp
    set(c.sunRays, e.sunRays);           // read live by sun.cpp
    set(c.groundFog, e.groundFog);       // read live by fog.cpp
    set(c.extraDirt, e.extraDirt);       // read live by dirt.cpp
    set(c.contrast, e.contrast);         // read live by brightness.cpp
    set(c.supersampling, e.supersampling);
    if (live) DisplaySetSupersampling(c.supersampling);
    set(c.sharpening, e.sharpening);     // read live by sharpen.cpp
    set(c.frameRate, e.frameRate);       // read live by perf.cpp
    set(c.vignette, e.vignette);         // read live by vignette.cpp
    // Vibration
    set(c.rumble, e.rumble); set(c.rumbleScale, e.rumbleScale);
    set(c.engineRumble, e.engineRumble); set(c.engineRumbleScale, e.engineRumbleScale);
    set(c.engineIdle, e.engineIdle);
    set(c.groundRumble, e.groundRumble);
    set(c.brakeGrind, e.brakeGrind);
    // Xbox
    set(c.triggerRumble, e.triggerRumble); set(c.triggerRumbleScale, e.triggerRumbleScale);
    if (live) PadsApplyTriggerSetting();   // turned on: the controller thread may need other input backends
    set(c.xboxEngineTriggers, e.xboxEngineTriggers);
    set(c.xboxTerrainTriggers, e.xboxTerrainTriggers);
    set(c.xboxLandingTriggers, e.xboxLandingTriggers);
    // DualShock 4
    set(c.ds4Lightbar, e.ds4Lightbar);
    set(c.lightbarColor, e.lightbarColor);
    set(c.lightbarBikeColor, e.lightbarBikeColor);
    bool speakerWas = c.speakerEnable;
    set(c.speakerEnable, e.speakerEnable);
    if (live && c.speakerEnable != speakerWas) { if (c.speakerEnable) SpeakerStart(); else SpeakerStop(); }
    set(c.speakerVolume, e.speakerVolume);
    set(c.speakerUI, e.speakerUI);
    set(c.speakerEngine, e.speakerEngine);
    set(c.speakerVoice, e.speakerVoice);
    // DualSense
    set(c.adaptiveTriggers, e.adaptiveTriggers);
    set(c.ds5Lightbar, e.ds5Lightbar);
    set(c.ds5LightbarColor, e.ds5LightbarColor);
    set(c.ds5LightbarBikeColor, e.ds5LightbarBikeColor);
    if (g_lookChanged) { ++changed; g_lookChanged = false; }   // already in use, not saved yet
    if (changed) {
        SettingsSave();
        Log("settings menu: %d change%s applied and saved", changed, changed == 1 ? "" : "s");
    }
    ResetEdit();
    return true;
}

void SettingsSupersampling(int scale) {
    g_cfg.supersampling = scale;
    if (g_ready) g_edit.supersampling = scale;
    g_pictureRows = true;
    SettingsSave();
}

void SettingsWindowResized(const std::string& size) {
    g_customSize = size;
    g_cfg.windowSize = size;
    if (g_ready) g_edit.windowSize = size;   // an open Display page shows Custom and doesn't undo it on leaving
    SettingsSave();
}