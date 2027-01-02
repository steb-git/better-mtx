#include "config.h"

#include <windows.h>

#include <cmath>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>

#include "log.h"
#include "names.h"
#include "pads.h"   // PadKind, VirtualButton

Config g_cfg;

static const char* kButtonNames[VBTN_COUNT] = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start", "L3", "R3", "Guide", "Touchpad",
    "DPadUp", "DPadDown", "DPadLeft", "DPadRight",
};
const char* VirtualButtonName(int b) { return kButtonNames[b]; }

static bool FileThere(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Until 1.2.0 the files were MTXEnhanced.*: take the settings (and their backups) and the registry backup over
// once, so an update keeps the player's choices and uninstall can still restore the controller settings.
static void TakeOverOldFiles(const std::string& dir) {
    static const char* kTails[] = {".ini", ".ini.v1-backup", ".ini.v2-backup", ".ini.v3-backup", ".ini.v4-backup",
                                   ".ini.v5-backup", ".ini.v6-backup", ".ini.v7-backup", ".regbackup.txt"};
    for (const char* t : kTails) {
        std::string from = dir + "\\" BMTX_OLD_FILE + t, to = dir + "\\" BMTX_FILE + t;
        if (FileThere(from) && !FileThere(to)) MoveFileA(from.c_str(), to.c_str());
    }
}

// Settings/log/backup live next to the game, unless the game is under Program Files (not writable
// without admin; Windows would silently redirect the files to VirtualStore). Then: %LOCALAPPDATA%\BetterMTX.
// A BetterMTX.ini placed in the game folder by hand always wins.
std::string SettingsDir(const std::string& gameDir) {
    if (FileThere(gameDir + "\\" BMTX_FILE ".ini") || FileThere(gameDir + "\\" BMTX_OLD_FILE ".ini")) {
        TakeOverOldFiles(gameDir);
        return gameDir;
    }
    // MTX is 32-bit: under WOW64 %ProgramFiles% is the (x86) folder, the 64-bit one is %ProgramW6432%.
    char pf[MAX_PATH] = {}, pf86[MAX_PATH] = {}, pf64[MAX_PATH] = {}, local[MAX_PATH] = {};
    GetEnvironmentVariableA("ProgramFiles", pf, MAX_PATH);
    GetEnvironmentVariableA("ProgramFiles(x86)", pf86, MAX_PATH);
    GetEnvironmentVariableA("ProgramW6432", pf64, MAX_PATH);
    auto under = [&](const char* root) {
        size_t n = std::strlen(root);
        return n && !_strnicmp(gameDir.c_str(), root, n) && (gameDir[n] == '\\' || gameDir[n] == 0);
    };
    if (!under(pf) && !under(pf86) && !under(pf64)) { TakeOverOldFiles(gameDir); return gameDir; }
    if (!GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH)) return gameDir;
    std::string d = std::string(local) + "\\" BMTX_FILE, old = std::string(local) + "\\" BMTX_OLD_FILE;
    if (!FileThere(d) && FileThere(old)) MoveFileA(old.c_str(), d.c_str());   // the whole folder, logs included
    CreateDirectoryA(d.c_str(), nullptr);
    TakeOverOldFiles(d);
    return d;
}

static const char* kActionNames[ActionCount] = {
    "ReleaseShocks", "CompressShocks", "SteerLeft", "SteerRight",
    "CamUp", "CamDown", "CamLeft", "CamRight",
    "Compress", "Trick1", "Brake", "Trick2", "Start", "Camera",
    "RotateLeft", "RotateRight", "Clutch", "Accelerate", "LeftThumb", "RightThumb",
};

// Defaults. Axis actions name a stick axis; the game reads both directions from one code.
static const char* kDefaults[ActionCount] = {
    "LeftY", "LeftY", "LeftX", "LeftX",
    "RightY", "RightY", "RightX", "RightX",
    "A", "X", "LT", "B", "Start", "Back",
    "LB", "RB", "Y", "RT", "L3", "R3",
};

const char* ActionName(int a) { return kActionNames[a]; }

static const char* kPS2Names[PS2_COUNT] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2",
                                           "Select", "Start", "L3", "R3"};
static const char* kPS2Defaults[PS2_COUNT] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start", "L3", "R3"};
const char* PS2ButtonName(int b) { return kPS2Names[b]; }

// Layout as a number: read by the SDL thread too, while the settings menu may change g_cfg.layout (game thread).
static std::atomic<int> g_layoutId{0};   // 0 triggers, 1 xbox, 2 ps2
void ApplyLayout() { g_layoutId = g_cfg.layout == "ps2" ? 2 : g_cfg.layout == "xbox" ? 1 : 0; }
bool UsesPS2Layout(PadKind) { return g_layoutId == 2; }

int GameInputControl(PadKind kind, int gi, bool riding) {
    if (UsesPS2Layout(kind)) {
        // PS2 controls (manual + tutorial text): Cross gas, Square brake, Circle/Triangle tricks, L2/R2 rotate.
        static const int kFromPS2[GI_COUNT] = {
            PS2_R1, PS2_Circle, PS2_Square, PS2_Triangle, PS2_L1, PS2_Cross, PS2_L2, PS2_R2,
            PS2_Select, PS2_Start, PS2_L3, PS2_R3};
        int ps2 = kFromPS2[gi];
        if (!riding && gi == GI_Cross) ps2 = PS2_Cross;
        if (!riding && gi == GI_R1) ps2 = PS2_R1;
        return g_cfg.ps2Map[ps2];
    }
    if (g_cfg.layout == "xbox") {
        // Original PC/Xbox layout: RT gas, LT clutch, X brake, LB/RB rotate.
        static const int kXbox[GI_COUNT] = {VBTN_A, VBTN_B, VBTN_X, VBTN_Y, VBTN_LT, VBTN_RT, VBTN_LB, VBTN_RB,
                                            VBTN_BACK, VBTN_START, VBTN_L3, VBTN_R3};
        return kXbox[gi];
    }
    // Trigger layout (default): RT gas, LT brake, X/Square clutch, LB/RB rotate; face buttons as in menus.
    static const int kTriggers[GI_COUNT] = {VBTN_A, VBTN_B, VBTN_LT, VBTN_Y, VBTN_X, VBTN_RT, VBTN_LB, VBTN_RB,
                                            VBTN_BACK, VBTN_START, VBTN_L3, VBTN_R3};
    // In menus the game's Square is its X button (pad_option: Preview / Delete, pad_square) and L1 its left
    // trigger (pad_l1), as in the original PC/Xbox layout; on the bike X is the clutch and LT the brake.
    if (!riding && gi == GI_Square) return VBTN_X;
    if (!riding && gi == GI_L1) return VBTN_LT;
    return kTriggers[gi];
}

static int ButtonForName(const char* s) {
    if (!_stricmp(s, "None")) return -1;
    for (int b = 0; b < VBTN_COUNT; ++b)
        if (!_stricmp(s, VirtualButtonName(b))) return b;
    return -2;
}

// Control names -> game codes for our virtual device layout (see pads.h).
static int CodeForControl(const char* s) {
    struct { const char* n; int code; } axes[] = {
        {"LeftX", 1}, {"LeftY", 2}, {"RightX", 6}, {"RightY", 7},
        {"PovX", 4}, {"PovY", 5}, {"None", 0},
    };
    for (auto& a : axes)
        if (!_stricmp(s, a.n)) return a.code;
    for (int b = 0; b < VBTN_COUNT; ++b)
        if (!_stricmp(s, VirtualButtonName(b))) return 11 + b;
    return -1;
}

static std::string Ini() { return g_cfg.gameDir + "\\" BMTX_FILE ".ini"; }

// Built-in Discord application ID for releases ("MTX Mototrax" app).
static const char* kDiscordAppId = "1583483061302206514";

static std::string ReadStr(const char* sec, const char* key, const char* def) {
    char buf[128];
    GetPrivateProfileStringA(sec, key, def, buf, sizeof buf, Ini().c_str());
    return buf;
}
static float ReadF(const char* sec, const char* key, float def) {
    char d[32];
    std::snprintf(d, sizeof d, "%g", def);
    return (float)std::atof(ReadStr(sec, key, d).c_str());
}
static bool ReadB(const char* sec, const char* key, bool def) {
    return GetPrivateProfileIntA(sec, key, def ? 1 : 0, Ini().c_str()) != 0;
}

static int ReadI(const char* sec, const char* key, int def) { return GetPrivateProfileIntA(sec, key, def, Ini().c_str()); }

static unsigned ParseColor(const std::string& v, unsigned def) {
    const char* p = v.c_str();
    while (*p == ' ' || *p == '#') ++p;
    char* end = nullptr;
    unsigned long rgb = std::strtoul(p, &end, 16);
    if (end == p || rgb > 0xFFFFFF) { Log("config: bad colour '%s', using %06X", v.c_str(), def); return def; }
    return (unsigned)rgb;
}

static std::string Lower(std::string s) {
    for (auto& ch : s) ch = (char)std::tolower((unsigned char)ch);
    return s;
}

static void ReadPS2Map(const char* sec) {
    for (int b = 0; b < PS2_COUNT; ++b) {
        std::string v = ReadStr(sec, kPS2Names[b], kPS2Defaults[b]);
        int vb = ButtonForName(v.c_str());
        if (vb == -2) {
            Log("config: unknown control '%s' for %s, using %s", v.c_str(), kPS2Names[b], kPS2Defaults[b]);
            vb = ButtonForName(kPS2Defaults[b]);
        }
        g_cfg.ps2Map[b] = vb;
    }
}

// Settings file version 1 (single [Input]/[Haptics]/[Lightbar]/[Speaker] layout): read once to convert.
static void LoadV1() {
    g_cfg.splitPlayers = ReadB("Input", "SplitPlayers", false);
    g_cfg.stickDeadzone = ReadF("Input", "StickDeadzone", 0.12f);
    g_cfg.triggerThreshold = ReadF("Input", "TriggerThreshold", 0.20f);
    g_cfg.analogTriggers = ReadB("Input", "AnalogTriggers", true);
    g_cfg.buttonPrompts = Lower(ReadStr("Interface", "ButtonPrompts", "auto"));
    g_cfg.rumbleScale = ReadF("Haptics", "RumbleScale", 1.0f);
    g_cfg.adaptiveTriggers = ReadB("Haptics", "AdaptiveTriggers", true);
    g_cfg.triggerRumble = ReadB("Haptics", "TriggerRumble", true);
    g_cfg.triggerRumbleScale = ReadF("Haptics", "TriggerRumbleScale", 0.6f);
    g_cfg.engineRumble = ReadB("Haptics", "EngineRumble", true);
    g_cfg.engineRumbleScale = ReadF("Haptics", "EngineRumbleScale", 1.0f);
    g_cfg.engineIdle = ReadF("Haptics", "EngineIdle", 0.0f);
    g_cfg.lightbarColor = ParseColor(ReadStr("Lightbar", "Color", "FFC800"), 0xFFC800);
    g_cfg.lightbarBikeColor = ReadB("Lightbar", "BikeColor", true);
    g_cfg.ds5LightbarColor = g_cfg.lightbarColor;
    g_cfg.ds5LightbarBikeColor = g_cfg.lightbarBikeColor;
    g_cfg.layout = Lower(ReadStr("Mapping", "Layout", "triggers"));
    g_cfg.speakerEnable = ReadB("Speaker", "Enable", true);
    g_cfg.speakerVolume = ReadI("Speaker", "Volume", 0x4B);
    g_cfg.speakerGain = ReadF("Speaker", "Gain", 1.0f);
    g_cfg.speakerVoice = ReadF("Speaker", "Announcer", 1.0f);
    g_cfg.speakerUI = ReadF("Speaker", "MenuSounds", 0.8f);
    g_cfg.speakerEngine = ReadF("Speaker", "Engine", 0.6f);
    ReadPS2Map("Mapping");
    g_cfg.gameBrightness = ReadI("Display", "GameBrightness", 135);
    g_cfg.uiBrightness = ReadI("Display", "UIBrightness", 110);
}

static void LoadV2() {
    static const Config d;   // the defaults, for lines an older file doesn't have
    g_cfg.windowMode = Lower(ReadStr("Display", "WindowMode", d.windowMode.c_str()));
    g_cfg.windowSize = Lower(ReadStr("Display", "WindowSize", d.windowSize.c_str()));
    // Not the defaults: a file without these two is from 1.5 or older, whose player had mph, and maybe a window
    g_cfg.renderWindow = Lower(ReadStr("Display", "RenderSize", "window")) != "full";
    g_cfg.gameBrightness = ReadI("Display", "GameBrightness", d.gameBrightness);
    g_cfg.uiBrightness = ReadI("Display", "UIBrightness", d.uiBrightness);
    g_cfg.contrast = std::clamp(ReadI("Display", "Contrast", d.contrast), 0, 10);
    g_cfg.supersampling = std::clamp(ReadI("Display", "Supersampling", d.supersampling), 1, 4);
    g_cfg.sharpening = std::clamp(ReadI("Display", "Sharpening", d.sharpening), 0, 10);
    g_cfg.frameRate = ReadI("Display", "FrameRate", d.frameRate);
    g_cfg.frameRate = g_cfg.frameRate <= 0 || g_cfg.frameRate > 45 ? 60 : g_cfg.frameRate > 26 ? 30 : 24;
    g_cfg.fpsLimit = ReadI("Display", "FPSLimit", d.fpsLimit);
    if (g_cfg.fpsLimit != 0 && g_cfg.fpsLimit != 1 && (g_cfg.fpsLimit < 60 || g_cfg.fpsLimit > 1000)) g_cfg.fpsLimit = d.fpsLimit;
    // The experimental companion used Display (1) as its generated default even if it wasn't installed.
    // Do not turn on the native variable-step patch for such an existing file without an explicit choice.
    if (g_cfg.fpsLimit == 1 && !ReadB("Display", "NativeFPSLimit", false)) g_cfg.fpsLimit = 60;
    g_cfg.vsync = ReadI("Display", "VSync", d.vsync);
    if (g_cfg.vsync < 0 || g_cfg.vsync > 2) g_cfg.vsync = d.vsync;
    g_cfg.buttonPrompts = Lower(ReadStr("Display", "ButtonPrompts", "auto"));
    g_cfg.uiKeep43 = ReadB("Display", "UI4x3", true);
    g_cfg.metric = Lower(ReadStr("Display", "Units", "imperial")) == "metric";
    g_cfg.skipIntro = ReadB("Display", "SkipIntro", d.skipIntro);
    g_cfg.smoothEdges = ReadB("Display", "SmoothEdges", true);
    g_cfg.realisticLighting = ReadB("Display", "RealisticLighting", true);
    g_cfg.surfaceDetail = ReadB("Display", "SurfaceDetail", true);
    g_cfg.sunRays = ReadB("Display", "SunRays", true);
    g_cfg.groundFog = ReadB("Display", "GroundFog", true);
    g_cfg.extraDirt = ReadB("Display", "ExtraDirt", true);
    g_cfg.ruts = ReadB("Display", "Ruts", true);
    g_cfg.rainOnCamera = ReadB("Display", "RainOnCamera", true);
    g_cfg.vignette = std::clamp(ReadI("Display", "Vignette", d.vignette), 0, 3);
    g_cfg.tracePad = ReadI("Debug", "TracePad", 0);                             // not written to the ini
    if (!g_cfg.tracePad) {   // or a BetterMTX-trace.txt next to the game (seconds inside, default 20): no settings save drops it
        if (FILE* t = nullptr; fopen_s(&t, (g_cfg.installDir + "\\" BMTX_FILE "-trace.txt").c_str(), "r") == 0 && t) {
            int s = 0;
            g_cfg.tracePad = fscanf_s(t, "%d", &s) == 1 && s > 0 ? s : 20;
            fclose(t);
        }
    }
    g_cfg.flipPresent = ReadB("Display", "FlipPresent", true);
    g_cfg.preciseFrameLimiter = ReadB("Display", "PreciseFrameLimiter", true);   // not written to the ini

    g_cfg.layout = Lower(ReadStr("Controls", "Layout", "triggers"));
    g_cfg.splitPlayers = ReadB("Controls", "SplitPlayers", false);
    g_cfg.mapperWarning = ReadB("Controls", "MapperWarning", true);
    g_cfg.disconnectPopup = ReadB("Controls", "DisconnectPopup", true);
    g_cfg.stickDeadzone = ReadF("Controls", "StickDeadzone", 0.12f);
    g_cfg.triggerThreshold = ReadF("Controls", "TriggerThreshold", 0.20f);
    g_cfg.analogTriggers = ReadB("Controls", "AnalogTriggers", true);
    g_cfg.gasStart = std::clamp(ReadF("Controls", "GasStart", 0.0f), 0.0f, 0.45f);
    g_cfg.gasFull = std::clamp(ReadF("Controls", "GasFull", 1.0f), 0.5f, 1.0f);
    g_cfg.brakeStart = std::clamp(ReadF("Controls", "BrakeStart", 0.0f), 0.0f, 0.45f);
    g_cfg.brakeFull = std::clamp(ReadF("Controls", "BrakeFull", 1.0f), 0.5f, 1.0f);
    g_cfg.joyCon2 = ReadB("Controls", "JoyCon2", false);
    g_cfg.gyroSteering = Lower(ReadStr("Controls", "Steering", "stick")) == "gyro";
    g_cfg.mouseSteering = Lower(ReadStr("Controls", "Steering", "stick")) == "mouse";
    g_cfg.mouseSensitivity = std::clamp(ReadI("Controls", "MouseSensitivity", d.mouseSensitivity), 1, 10);
    g_cfg.mouseReturn = std::clamp(ReadF("Controls", "MouseReturn", d.mouseReturn), 0.0f, 10.0f);
    // GyroSensitivity 1..10 (a 1.5 test build wrote GyroAngle in degrees instead: converted to the nearest step)
    if (ReadStr("Controls", "GyroSensitivity", "?") == "?" && ReadStr("Controls", "GyroAngle", "?") != "?")
        g_cfg.gyroSensitivity = (int)std::lround((65.0f - ReadF("Controls", "GyroAngle", 35.0f)) / 5.0f);
    else
        g_cfg.gyroSensitivity = ReadI("Controls", "GyroSensitivity", d.gyroSensitivity);
    g_cfg.gyroSensitivity = std::clamp(g_cfg.gyroSensitivity, 1, 10);
    g_cfg.gyroDeadzone = std::clamp(ReadF("Controls", "GyroDeadzone", 3.0f), 0.0f, 20.0f);
    ReadPS2Map("PS2Layout");

    g_cfg.rumble = ReadB("Vibration", "Rumble", true);
    g_cfg.rumbleScale = ReadF("Vibration", "RumbleStrength", d.rumbleScale);
    g_cfg.engineRumble = ReadB("Vibration", "EngineBuzz", true);
    g_cfg.engineRumbleScale = ReadF("Vibration", "EngineBuzzStrength", d.engineRumbleScale);
    g_cfg.engineIdle = ReadF("Vibration", "IdleBuzz", d.engineIdle);
    g_cfg.steamHaptics = std::clamp((int)ReadF("Vibration", "SteamHaptics", 1.0f), 0, 2);
    g_cfg.switchHdRumble = ReadB("Vibration", "SwitchHDRumble", true);
    g_cfg.groundRumble = ReadB("Vibration", "GroundRumble", true);
    g_cfg.brakeGrind = ReadB("Vibration", "BrakeGrind", true);

    g_cfg.triggerRumble = ReadB("Xbox", "ImpulseTriggers", true);
    g_cfg.triggerRumbleScale = ReadF("Xbox", "TriggerStrength", 0.6f);
    g_cfg.xboxEngineTriggers = ReadB("Xbox", "EngineOnTriggers", true);
    g_cfg.xboxTerrainTriggers = ReadB("Xbox", "TerrainOnTriggers", true);
    g_cfg.xboxLandingTriggers = ReadB("Xbox", "LandingKicks", true);
    if (ReadStr("Xbox", "BrakeGrind", "").size()) g_cfg.brakeGrind = ReadB("Xbox", "BrakeGrind", true);

    g_cfg.ds4Lightbar = ReadB("DualShock4", "Lightbar", true);
    g_cfg.lightbarColor = ParseColor(ReadStr("DualShock4", "LightbarColor", "00FF40"), d.lightbarColor);
    g_cfg.lightbarBikeColor = ReadB("DualShock4", "BikeColor", true);
    g_cfg.speakerEnable = ReadB("DualShock4", "Speaker", true);
    g_cfg.speakerVolume = ReadI("DualShock4", "SpeakerVolume", d.speakerVolume);
    g_cfg.speakerGain = ReadF("DualShock4", "SpeakerGain", 1.0f);
    g_cfg.speakerVoice = ReadF("DualShock4", "Announcer", 1.0f);
    g_cfg.speakerUI = ReadF("DualShock4", "MenuSounds", 0.8f);
    g_cfg.speakerEngine = ReadF("DualShock4", "EngineSound", 1.0f);

    g_cfg.adaptiveTriggers = ReadB("DualSense", "AdaptiveTriggers", true);
    g_cfg.ds5Lightbar = ReadB("DualSense", "Lightbar", true);
    g_cfg.ds5LightbarColor = ParseColor(ReadStr("DualSense", "LightbarColor", "FF6600"), d.ds5LightbarColor);
    g_cfg.ds5LightbarBikeColor = ReadB("DualSense", "BikeColor", true);
    g_cfg.ds5HdHaptics = ReadB("DualSense", "HDHaptics", true);
    g_cfg.ds5HapticStrength = ReadF("DualSense", "HapticStrength", 1.0f);
    g_cfg.ds5SpeakerBoost = ReadF("DualSense", "SpeakerBoost", 1.0f);   // not written to the ini
    g_cfg.ds5SpeakerPreGain = ReadI("DualSense", "SpeakerPreGain", 4);   // not written to the ini
    g_cfg.ds5SpeakerKbps = ReadI("DualSense", "SpeakerKbps", 160);   // not written to the ini

    g_cfg.fovOffset = std::clamp(ReadI("Camera", "FieldOfView", 0), -10, 30);
    g_cfg.extraCameras = ReadB("Camera", "ExtraCameras", true);
    g_cfg.cameraMotion = std::clamp(ReadI("Camera", "CameraMotion", d.cameraMotion), 0, 10);
    // 1.6: SpeedBlurAmount 0-10. A 1.5 file has SpeedBlur 0-3 instead: low = half, medium (and high) = 10
    const int oldBlur = std::clamp(ReadI("Camera", "SpeedBlur", 2), 0, 3);
    g_cfg.speedBlur = std::clamp(ReadI("Camera", "SpeedBlurAmount", oldBlur == 0 ? 0 : oldBlur == 1 ? 5 : 10), 0, 10);
    g_cfg.softShadows = std::clamp(ReadI("Camera", "SoftShadows", 1), 0, 2);

    g_cfg.discordEnable = ReadB("Discord", "Enable", true);
    g_cfg.discordAppId = ReadStr("Discord", "ApplicationID", kDiscordAppId);
    if (g_cfg.discordAppId.empty()) g_cfg.discordAppId = kDiscordAppId;
    g_cfg.discordShowTrack = ReadB("Discord", "ShowTrack", true);
    g_cfg.discordSmallIcons = ReadB("Discord", "SmallIcons", true);
}

static std::string F(float v) { char b[32]; std::snprintf(b, sizeof b, "%.2f", v); return b; }
static std::string B(bool v) { return v ? "1" : "0"; }
static std::string Hex(unsigned v) { char b[16]; std::snprintf(b, sizeof b, "%06X", v); return b; }

// Writes the whole settings file (version 9) from a Config (g_cfg, or the settings menu's copy).
static bool WriteIni(const Config& c = g_cfg) {
    std::string s =
        "; " BMTX_NAME " settings. 1 = on, 0 = off. Delete this file to get the defaults back.\n"
        "; Easiest: change them in the game, Options > " BMTX_NAME " Options (saved here straight away).\n"
        "; Edits made here take effect the next time you start the game.\n"
        "[" BMTX_FILE "]\nVersion=9\n\n"
        "[Display]\n"
        "; fullscreen = the game's own exclusive fullscreen; windowed = a window with a title bar, sized to fit\n"
        "; your screen; borderless = a borderless window covering the whole screen\n"
        "WindowMode=" + c.windowMode + "\n"
        "; Window size (windowed): fit = as large as fits your screen, 720p / 900p / 1080p / 1440p / 2160p, or a size\n"
        "; such as 1600x900. Drag the window edges to resize it; maximize fills the screen\n"
        "WindowSize=" + c.windowSize + "\n"
        "; In a window smaller than the game's resolution: window = drawn at the window's size, much faster; full = drawn\n"
        "; at the full resolution and shrunk, a little smoother, and photo mode saves larger pictures. Used at the next start\n"
        "RenderSize=" + std::string(c.renderWindow ? "window" : "full") + "\n"
        "; 1 = windowed and borderless are shown without Windows copying every picture. 0 = the older way, if a window flickers or\n"
        "; stays black. Used at the next start\n"
        "FlipPresent=" + std::to_string((int)c.flipPresent) + "\n"
        "; Brightness in percent, 50-150 (100 = normal). Game = the 3D world, UI = menus, HUD and text.\n"
        "GameBrightness=" + std::to_string(c.gameBrightness) + "\n"
        "UIBrightness=" + std::to_string(c.uiBrightness) + "\n"
        "; Contrast of the 3D world, 0-10: darker shadows, brighter lights (0 = the game's own)\n"
        "Contrast=" + std::to_string(c.contrast) + "\n"
        "; Supersampling: the game is drawn at 2, 3 or 4 times the size each way and shrunk to the screen, for smoother edges and\n"
        "; finer detail. 1 = off. Needs a strong graphics card: 2 is 4 times as many pixels, 4 is 16 times. Fullscreen becomes borderless\n"
        "Supersampling=" + std::to_string(c.supersampling) + "\n"
        "; Sharpening of the picture, 0-10 (0 = off), with or without Supersampling\n"
        "Sharpening=" + std::to_string(c.sharpening) + "\n"
        "; Pictures a second while riding: 60, 30, or 24 as in films. The game runs at the same speed, and menus stay at 60\n"
        "FrameRate=" + std::to_string(c.frameRate) + "\n"
        "; FPSLimit: original 60 by default; 60-1000 pictures a second, 1 = as many as the screen shows, 0 = no limit\n"
        "FPSLimit=" + std::to_string(c.fpsLimit) + "\n"
        "; Records that the native FPS option has been initialized (do not edit).\n"
        "NativeFPSLimit=1\n"
        "; VSync: 0 = chosen for the window mode, 1 = on, 2 = off. Used at the next start\n"
        "VSync=" + std::to_string(c.vsync) + "\n"
        "; Button icons: auto (follows what you last used: PlayStation icons for a Sony controller, Xbox icons\n"
        "; for others, key names after a key press or with no controller), playstation, xbox, keyboard (the\n"
        "; game's original key names)\n"
        "ButtonPrompts=" + c.buttonPrompts + "\n"
        "; 1 = menus, HUD and text keep their 4:3 shape in the middle of a wide screen (the 3D world and\n"
        ";     full-screen backgrounds still fill it); 0 = stretched to the whole width like the original\n"
        "UI4x3=" + B(c.uiKeep43) + "\n"
        "; Speed and trick distances: imperial (mph, feet) or metric (km/h, metres)\n"
        "Units=" + std::string(c.metric ? "metric" : "imperial") + "\n"
        "; 1 = skip the logo and intro movies when the game starts (straight to the main menu)\n"
        "SkipIntro=" + B(c.skipIntro) + "\n"
        "; 1 = smooth the jagged edges of the 3D world (anti-aliasing; menus and text stay sharp)\n"
        "SmoothEdges=" + B(c.smoothEdges) + "\n"
        "; 1 = better lighting: highlights and reflections on bikes, helmets and pads, light and shade on the ground, water,\n"
        ";     and light and air made for each place. 0 = classic: the light the game came with\n"
        "RealisticLighting=" + B(c.realisticLighting) + "\n"
        "; 1 = bumps, shine and metal on the world and the bikes (riders: shine only), worked out from their textures (needs RealisticLighting=1)\n"
        "SurfaceDetail=" + B(c.surfaceDetail) + "\n"
        "; 1 = sun rays and lens flares around the sun (needs RealisticLighting=1)\n"
        "SunRays=" + B(c.sunRays) + "\n"
        "; Mist and hanging dust close to the ground, where a place has it and where bikes ride (part of RealisticLighting).\n"
        "GroundFog=" + B(c.groundFog) + "\n"
        "; 1 = more dirt and dust from the rear wheel and from landings\n"
        "ExtraDirt=" + B(c.extraDirt) + "\n"
        "; 1 = the wheels dig ruts that stay and get deeper with every pass, and the bikes sink into them (needs ExtraDirt=1)\n"
        "Ruts=" + B(c.ruts) + "\n"
        "; 1 = where it rains, drops land on the camera, run down, and are blown away at speed\n"
        "RainOnCamera=" + B(c.rainOnCamera) + "\n"
        "; Darker edges while riding, for a focused look: 0 off, 1 sides, 2 top (as in GTA VI), 3 both\n"
        "Vignette=" + std::to_string(c.vignette) + "\n\n"
        "[Camera]\n"
        "; Field of view of the riding cameras: degrees added to the game's own (-10 to 30, 0 = original)\n"
        "FieldOfView=" + std::to_string(c.fovOffset) + "\n"
        "; 1 = Select (change camera) also goes through extra distances: close, far and high chase cameras\n"
        "ExtraCameras=" + B(c.extraCameras) + "\n"
        "; The camera moves a little with the bike: leaning, landings, gas and brakes (0 = off, 5 = normal, 10 = twice as much)\n"
        "CameraMotion=" + std::to_string(c.cameraMotion) + "\n"
        "; Speed blur while riding: the world streaks past with your speed, the rider stays sharp\n"
        "; (0 = off, 1 = a hint, 10 = full)\n"
        "SpeedBlurAmount=" + std::to_string(c.speedBlur) + "\n"
        "; Soft edges on the rider's shadow instead of the blocky original (0 = off, 1 = soft, 2 = softer)\n"
        "SoftShadows=" + std::to_string(c.softShadows) + "\n\n"
        "; ---------------- All controllers ----------------\n"
        "[Controls]\n"
        "; triggers = RT gas, LT brake/reverse, A/Cross compress, B/Circle trick 1, Y/Triangle trick 2,\n"
        ";            X/Square clutch, LB/RB rotate\n"
        "; xbox     = the original PC/Xbox layout (RT gas, LT clutch, X brake)\n"
        "; ps2      = PlayStation 2 positions, see [PS2Layout]\n"
        "Layout=" + c.layout + "\n"
        "; 0 = every controller drives player 1 (whichever you touched last), 1 = one controller per player\n"
        "SplitPlayers=" + B(c.splitPlayers) + "\n"
        "; 1 = when the controller you play with disconnects, the game pauses with a warning until you reconnect one\n"
        ";     (any button) or press a key to go on with the keyboard and mouse\n"
        "DisconnectPopup=" + B(c.disconnectPopup) + "\n"
        "; 1 = a warning in the menus when a controller mapper is at work (DS4Windows, DSX, Steam Input, reWASD, ...)\n"
        "MapperWarning=" + B(c.mapperWarning) + "\n"
        "; Middle of the sticks that does nothing (0.12 = 12 %)\n"
        "StickDeadzone=" + F(c.stickDeadzone) + "\n"
        "; Trigger Point: how far a trigger must be pulled to count as a button press (half of this value)\n"
        "TriggerThreshold=" + F(c.triggerThreshold) + "\n"
        "; Part throttle and braking: how far you pull the gas / brake trigger sets how much (light = gentle, full\n"
        ";     near the end of the travel; also lowers top speed). 0 = any pull past TriggerThreshold is full, like a button\n"
        "AnalogTriggers=" + B(c.analogTriggers) + "\n"
        "; Trigger calibration, any controller: the part of the pull that counts, gas = RT / R2, brake = LT / L2.\n"
        "; Start 0.00-0.45 = nothing up to here; Full 0.50-1.00 = all the way from here on (0.00 and 1.00 = as it comes)\n"
        "GasStart=" + F(c.gasStart) + "\nGasFull=" + F(c.gasFull) + "\n"
        "BrakeStart=" + F(c.brakeStart) + "\nBrakeFull=" + F(c.brakeFull) + "\n"
        "; stick = steer with the left stick; gyro = also steer by turning the controller like a steering wheel\n"
        ";     (DualShock 4, DualSense and other controllers with motion sensors; the stick keeps working too)\n"
        "; mouse = also steer by moving the mouse left and right (stick and keys keep working too)\n"
        "Steering=" + std::string(c.mouseSteering ? "mouse" : c.gyroSteering ? "gyro" : "stick") + "\n"
        "; Gyro sensitivity 1-10: higher = less turning for full lock (1 = 60 degrees, 6 = 35, 10 = 15)\n"
        "GyroSensitivity=" + std::to_string(c.gyroSensitivity) + "\n"
        "; Degrees around level that do nothing (small wobbles of your hands)\n"
        "GyroDeadzone=" + std::to_string((int)std::lround(c.gyroDeadzone)) + "\n"
        "; Mouse sensitivity 1-10: higher = less movement for full lock\n"
        "MouseSensitivity=" + std::to_string(c.mouseSensitivity) + "\n"
        "; Seconds until half of the steering is gone once the mouse rests (0 = it stays where you put it)\n"
        "MouseReturn=" + F(c.mouseReturn) + "\n"
        "; Joy-Con 2 (Switch 2), left and right together, over Bluetooth: 1 = look for them. Start the game, then hold the\n"
        "; sync button on both until they connect. Experimental; Windows 10 or newer\n"
        "JoyCon2=" + B(c.joyCon2) + "\n\n"
        "[Vibration]\n"
        "; Grip motors: crashes, landings and other game rumble\n"
        "Rumble=" + B(c.rumble) + "\n"
        "RumbleStrength=" + F(c.rumbleScale) + "\n"
        "; Engine buzz while you are on the gas. Xbox One/Series: in the grips (the gas trigger has its own switch,\n"
        "; Xbox 360 and generic pads: both motors, nothing at idle; DualShock 4 / DualSense: a light buzz\n"
        "EngineBuzz=" + B(c.engineRumble) + "\n"
        "EngineBuzzStrength=" + F(c.engineRumbleScale) + "\n"
        "; Buzz at idle too (0 = none, saves battery; 1 = strong); never on Xbox 360 and generic pads\n"
        "IdleBuzz=" + F(c.engineIdle) + "\n"
        "; Bumps, ground and landings in the grips, on every controller (the Xbox triggers have their own switches in [Xbox])\n"
        "GroundRumble=" + B(c.groundRumble) + "\n"
        "; Nintendo Switch Pro Controller and paired Joy-Cons: HD Rumble, the engine in the right grip and the front wheel and\n"
        "; brake in the left; 0 = plain rumble\n"
        "SwitchHDRumble=" + B(c.switchHdRumble) + "\n"
        "; Steam Controllers: 1 = the engine in the right grip, front wheel and brake in the left (the 2015 one: in its trackpads);\n"
        "; 2 = on the 2026 one also an engine tone on the right trackpad (experimental); 0 = plain rumble (2015: none)\n"
        "SteamHaptics=" + std::to_string(c.steamHaptics) + "\n"
        "; Brakes grind: in the grips on every controller, on Xbox One/Series in the brake trigger too\n"
        "BrakeGrind=" + B(c.brakeGrind) + "\n\n"
        "; ---------------- Xbox One / Series controllers ----------------\n"
        "[Xbox]\n"
        "; Impulse triggers (the small motors inside LT and RT), next to the grip motors.\n"
        "; 0 = the grips alone, as on an Xbox 360 controller\n"
        "ImpulseTriggers=" + B(c.triggerRumble) + "\n"
        "TriggerStrength=" + F(c.triggerRumbleScale) + "\n"
        "; Gas trigger buzzes with the engine while pressed (follows how far you press and the revs)\n"
        "EngineOnTriggers=" + B(c.xboxEngineTriggers) + "\n"
        "; Ground texture, bumps and sliding in the gas and brake triggers\n"
        "TerrainOnTriggers=" + B(c.xboxTerrainTriggers) + "\n"
        "; Kicks in the triggers on landings and crashes\n"
        "LandingKicks=" + B(c.xboxLandingTriggers) + "\n\n"
        "; ---------------- DualShock 4 ----------------\n"
        "[DualShock4]\n"
        "Lightbar=" + B(c.ds4Lightbar) + "\n"
        "; Default colour as RRGGBB; BikeColor=1 switches to your bike maker's colour when known\n"
        "LightbarColor=" + Hex(c.lightbarColor) + "\n"
        "BikeColor=" + B(c.lightbarBikeColor) + "\n"
        "; Controller speaker (Bluetooth or USB cable; this switch, the volume and the levels also apply to the DualSense):\n"
        "; menu sounds first, then your engine (quieter while a menu sound\n"
        "; plays). Announcer = the race announcer (rider and mission voice lines are never on the speaker)\n"
        "Speaker=" + B(c.speakerEnable) + "\n"
        "; Speaker volume 0-79\n"
        "SpeakerVolume=" + std::to_string(c.speakerVolume) + "\n"
        "; Loudness of everything sent to the speaker, on top of the volume (1.00 = as it is)\n"
        "SpeakerGain=" + F(c.speakerGain) + "\n"
        "; Level of each kind of sound on the speaker, 0 = not on the speaker\n"
        "Announcer=" + F(c.speakerVoice) + "\n"
        "MenuSounds=" + F(c.speakerUI) + "\n"
        "EngineSound=" + F(c.speakerEngine) + "\n\n"
        "; ---------------- DualSense ----------------\n"
        "[DualSense]\n"
        "; Trigger resistance and vibration on the gas and brake triggers while riding (free when paused or in menus)\n"
        "AdaptiveTriggers=" + B(c.adaptiveTriggers) + "\n"
        "Lightbar=" + B(c.ds5Lightbar) + "\n"
        "LightbarColor=" + Hex(c.ds5LightbarColor) + "\n"
        "BikeColor=" + B(c.ds5LightbarBikeColor) + "\n"
        "; Engine, ground and impacts played as a waveform on the grip actuators (HD haptics), over Bluetooth or a USB cable.\n"
        "; 0 = classic rumble. HapticStrength 0.0..2.0\n"
        "HDHaptics=" + B(c.ds5HdHaptics) + "\n"
        "HapticStrength=" + F(c.ds5HapticStrength) + "\n\n"
        "; ---------------- Discord ----------------\n"
        "[Discord]\n"
        "; Show what you are doing in the game on your Discord profile (mode, track, time). Discord must be\n"
        "; running on this PC. ApplicationID: empty = the built-in MTX Mototrax app; or your own app's ID.\n"
        "Enable=" + B(c.discordEnable) + "\n"
        "ApplicationID=" + (c.discordAppId == kDiscordAppId ? std::string() : c.discordAppId) + "\n"
        "ShowTrack=" + B(c.discordShowTrack) + "\n"
        "; small icon next to the logo showing what you are doing (racing, free ride, menus, PDA, paused ...)\n"
        "SmallIcons=" + B(c.discordSmallIcons) + "\n\n"
        "; ---------------- PS2 layout (Layout=ps2) ----------------\n"
        "[PS2Layout]\n"
        "; Cross gas, Square brake, Circle/Triangle tricks, L1 clutch, R1 compress, L2/R2 rotate.\n"
        "; Each PS2 button below is pressed with this control on your controller:\n"
        "; A B X Y LB RB LT RT Back Start L3 R3 Guide Touchpad, or None (A/B/X/Y = Cross/Circle/Square/Triangle)\n";
    for (int b = 0; b < PS2_COUNT; ++b) {
        int vb = c.ps2Map[b];
        s += std::string(kPS2Names[b]) + "=" + (vb >= 0 ? VirtualButtonName(vb) : "None") + "\n";
    }
    // Write a temp file and swap it in, so a failed write never leaves a truncated settings file.
    std::string tmp = Ini() + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) { Log("config: cannot write %s (errno %d)", tmp.c_str(), errno); return false; }
    bool ok = std::fputs(s.c_str(), f) >= 0;
    ok = std::fclose(f) == 0 && ok;
    if (ok && !MoveFileExA(tmp.c_str(), Ini().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Log("config: cannot replace %s (error %lu)", Ini().c_str(), GetLastError());
        ok = false;
    }
    if (!ok) { Log("config: writing settings failed"); DeleteFileA(tmp.c_str()); }
    return ok;
}

bool SaveConfig(const Config& c) { return WriteIni(c); }

SettingsResult LoadConfig(const std::string& gameDir) {
    g_cfg.gameDir = gameDir;
    if (g_cfg.installDir.empty()) g_cfg.installDir = gameDir;   // main.cpp sets it; setup and the test programs don't need it
    SettingsResult result = SettingsResult::Existing;
    bool exists = GetFileAttributesA(Ini().c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!exists) {
        for (int b = 0; b < PS2_COUNT; ++b) g_cfg.ps2Map[b] = ButtonForName(kPS2Defaults[b]);
        if (WriteIni()) { Log("config: created %s", Ini().c_str()); result = SettingsResult::Created; }
        else result = SettingsResult::Failed;
    } else if (int ver = ReadI(BMTX_FILE, "Version", ReadI(BMTX_OLD_FILE, "Version", 1)); ver < 9) {   // section renamed in 1.2; 9: 1.3 (DualSense HD haptics)
        // Older layout: keep the player's choices and rewrite the file so it lists every current option.
        if (ver < 2) LoadV1(); else LoadV2();
        // 1.2.0: Announcer = the announcer only (voice lines are never on the speaker), so back on; EngineSound
        // default 0.6 -> 1.0 (only when still at the old default).
        if (g_cfg.speakerVoice <= 0.0f) g_cfg.speakerVoice = 1.0f;
        if (std::fabs(g_cfg.speakerEngine - 0.6f) < 0.01f) g_cfg.speakerEngine = 1.0f;
        std::string bak = Ini() + (ver < 2 ? ".v1-backup" : ver < 3 ? ".v2-backup" : ver < 4 ? ".v3-backup" : ver < 5 ? ".v4-backup" : ver < 6 ? ".v5-backup" : ver < 7 ? ".v6-backup" : ver < 8 ? ".v7-backup" : ".v8-backup");
        CopyFileA(Ini().c_str(), bak.c_str(), TRUE);   // never overwrite an earlier backup
        if (!WriteIni()) {
            // Could not convert (read-only file, locked folder): keep the old file's values for this session.
            Log("config: kept the old settings layout for now");
            ApplyLayout();
            for (int a = 0; a < ActionCount; ++a) g_cfg.codes[a] = CodeForControl(kDefaults[a]);
            return SettingsResult::Failed;
        }
        Log("config: updated settings file to version 9 (old file: %s)", bak.c_str());
        result = SettingsResult::Converted;
    }
    LoadV2();
    // Mark an existing experimental INI once, updating only these keys. A failed reset must not write
    // the marker (the in-memory 60 is safe and the next startup retries). A normal settings save also marks it.
    if (result == SettingsResult::Existing && !ReadB("Display", "NativeFPSLimit", false)) {
        const std::string ini = Ini();
        const bool ambiguous = ReadI("Display", "FPSLimit", 60) == 1;
        if ((!ambiguous || WritePrivateProfileStringA("Display", "FPSLimit", "60", ini.c_str())) &&
            WritePrivateProfileStringA("Display", "NativeFPSLimit", "1", ini.c_str())) {
            if (ambiguous) Log("config: previous experimental default Display reset to original 60; choose Display again to unlock");
        } else Log("config: could not initialize native FPS option; will retry next start");
    }
    // A current file from before the rename ([MTXEnhanced] section): same values, rewritten under the new name.
    if (result == SettingsResult::Existing && ReadI(BMTX_FILE, "Version", 0) == 0 && WriteIni())
        Log("config: settings file renamed to " BMTX_FILE ".ini, values kept");
    // 1.3.2 added [Display] SkipIntro, 1.5 [Controls] Steering / Gyro* and [Camera] to version 9 files: list them
    // (values kept, nothing else changes).
    else if (result == SettingsResult::Existing &&
             (ReadStr("Display", "SkipIntro", "?") == "?" || ReadStr("Controls", "Steering", "?") == "?" ||
              ReadStr("Controls", "GyroSensitivity", "?") == "?" || ReadStr("Controls", "MouseSensitivity", "?") == "?" || ReadStr("Camera", "FieldOfView", "?") == "?" ||
              ReadStr("Camera", "CameraMotion", "?") == "?" || ReadStr("Display", "RenderSize", "?") == "?" || ReadStr("Display", "Ruts", "?") == "?" || ReadStr("Display", "RainOnCamera", "?") == "?" || ReadStr("Display", "Contrast", "?") == "?" || ReadStr("Display", "FrameRate", "?") == "?" || ReadStr("Display", "FPSLimit", "?") == "?" || ReadStr("Display", "VSync", "?") == "?" || ReadStr("Display", "Supersampling", "?") == "?") &&
             WriteIni())
        Log("config: added the new options to " BMTX_FILE ".ini, values kept");
    ApplyLayout();
    for (int a = 0; a < ActionCount; ++a) g_cfg.codes[a] = CodeForControl(kDefaults[a]);
    return result;
}