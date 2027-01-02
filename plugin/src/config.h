#pragma once
#include <array>
#include <string>

// The 20 game actions, in the order of the game's gp0..gp19 / k0..k19 slots
// (traced from MTX.exe 0x5F6AC3 and Config.exe's dialog table).
enum Action {
    ReleaseShocks, CompressShocks, SteerLeft, SteerRight,
    CamUp, CamDown, CamLeft, CamRight,
    Compress, Trick1, Brake, Trick2, Start, Camera,
    RotateLeft, RotateRight, Clutch, Accelerate, LeftThumb, RightThumb,
    ActionCount
};

// The defaults: the author's own settings since 1.6 (user 2026-12-28: "make my current settings the new default (except for the brightness, step it down
// slightly)"). Lines missing from an existing settings file get these too, but Units and RenderSize, which then stay as 1.5 was (config.cpp, LoadV2).
struct Config {
    std::string gameDir;           // where the settings and logs are (SettingsDir): not the game's folder when that is under Program Files
    std::string installDir;        // the game's own folder: for its files and the imported songs
    bool splitPlayers = false;     // false: every controller drives player 1 (last used wins)
    bool mapperWarning = true;    // [Controls] MapperWarning: say so when DS4Windows, DSX, Steam Input... are at work (mapper.cpp)
    bool disconnectPopup = true;   // [Controls] DisconnectPopup: pause with the game's warning box when the controller goes
    float stickDeadzone = 0.12f;
    float triggerThreshold = 0.20f;
    // [Controls] trigger calibration, all controllers: the part of each trigger's travel that counts (0..1 of the raw
    // value): Start = still nothing, Full = already all the way (worn or short triggers, trigger stops). pads.cpp
    float gasStart = 0.0f, gasFull = 1.0f, brakeStart = 0.0f, brakeFull = 1.0f;
    bool analogTriggers = true;            // trigger travel -> PS2 pressure bytes
    // [Controls] Steering = stick | gyro | mouse: mouse = moving the mouse left / right leans the stick (mouse.cpp); gyro = turning the controller like a steering wheel also steers
    // (controllers with motion sensors: DualShock 4, DualSense, Switch Pro; added to the left stick while riding,
    // in the air too: turning there changes how you land, as with the stick)
    bool joyCon2 = false;                   // look for Joy-Con 2 over Bluetooth (joycon2.h)
    bool gyroSteering = false;
    bool mouseSteering = false;
    int mouseSensitivity = 5;              // 1..10: full lock after 640 (1) .. 107 (10) pixels of movement
    float mouseReturn = 0.5f;              // seconds for half of the steering to go once the mouse rests, 0 = it stays
    int gyroSensitivity = 5;               // 1..10: full lock at 60 (1) .. 15 (10) degrees of turn, 5 per step
    float gyroDeadzone = 3.0f;             // degrees around level that do nothing
    bool engineRumble = true;              // engine vibration from throttle/revs
    float engineRumbleScale = 0.4f;
    float engineIdle = 0.2f;               // idle vibration, 0 = none, 1 = strong
    unsigned lightbarColor = 0x00FF40;     // default lightbar RGB (green)
    bool lightbarBikeColor = true;         // follow the bike's colour when known

    // DualShock 4 speaker (Bluetooth)
    bool speakerEnable = true;
    int speakerVolume = 71;              // controller speaker volume 0..79
    float speakerGain = 1.0f;
    float speakerVoice = 1.0f, speakerUI = 0.8f, speakerEngine = 1.0f;
    std::string buttonPrompts = "auto";  // auto | playstation | xbox | keyboard
    std::array<int, ActionCount> codes{};   // game control codes for the PC config slots (virtual pad)
    std::array<int, 12> ps2Map{};            // PS2Button -> VirtualButton (or -1)
    std::string layout = "triggers";        // triggers | xbox | ps2 (see config.cpp)

    // Haptics (all controllers)
    bool rumble = true;                     // grip motors at all
    float rumbleScale = 0.9f;
    bool adaptiveTriggers = true;           // DualSense
    bool triggerRumble = true;              // Xbox impulse triggers
    float triggerRumbleScale = 0.6f;
    bool xboxEngineTriggers = true;         // engine pulses on the gas trigger
    bool xboxTerrainTriggers = true;        // terrain / bumps / sliding on both triggers
    bool xboxLandingTriggers = true;        // landing + crash kicks on the triggers
    bool brakeGrind = true;                 // brake grinding (Xbox: LT; no trigger motors: the grips)
    int steamHaptics = 1;                   // Steam Controllers: 0 SDL's rumble, 1 ours, 2 with the engine tone (steam_haptics.h)
    bool switchHdRumble = true;             // Switch Pro Controller, Joy-Cons: HD Rumble tones instead of SDL's plain rumble
    bool groundRumble = true;               // controllers without trigger motors: ground + landings in the grips

    // Lightbar per controller (lightbarColor/lightbarBikeColor above are the DualShock 4's)
    bool ds4Lightbar = true;
    bool ds5Lightbar = true;
    unsigned ds5LightbarColor = 0xFF6600;   // (orange)
    bool ds5LightbarBikeColor = true;
    bool ds5HdHaptics = true;               // DualSense over Bluetooth: waveform haptics instead of classic rumble
    float ds5HapticStrength = 1.0f;
    float ds5SpeakerBoost = 1.0f;           // DualSense speaker: gain on top of the DualShock 4 speaker level
    int ds5SpeakerPreGain = 4;              // DualSense speaker preamp 0..7 (0 = not sent; 4 picked by the user
                                            // 2026-12-19: louder, clean; boost 3 with it distorted)
    int ds5SpeakerKbps = 160;               // DualSense speaker Opus bitrate (32..160; 96 crunches, user 2026-12-19)

    // Display
    std::string windowMode = "fullscreen";  // fullscreen | windowed | borderless
    bool renderWindow = false;              // [Display] RenderSize: 1 windowed, the picture is drawn at the window's size, not larger
    std::string windowSize = "1080p";       // windowed: fit | 720p | 900p | 1080p | 1440p | 2160p | WxH (client size)
    int gameBrightness = 125;               // 50..150 % (1.5's default: 135 game, 110 UI)
    int uiBrightness = 110;
    int frameRate = 60;                     // [Display] FrameRate: pictures a second while riding, 24, 30 or 60 (perf.cpp)
    int fpsLimit = 1;                       // [Display] FPSLimit: for the FPS unlock (plugin/fps): 1 the screen's refresh rate, 0 unlimited, or 60..1000
    int vsync = 0;                          // [Display] VSync: for the FPS unlock: 0 auto (display.cpp decides), 1 on, 2 off
    int contrast = 7;                       // [Display] Contrast: 0 the game's own .. 10 (brightness.cpp)
    int supersampling = 1;                  // [Display] Supersampling: drawn at 1 (off) .. 4 times the size each way, and shrunk (display.cpp)
    int sharpening = 0;                     // [Display] Sharpening: of the finished picture, 0 off .. 10 (sharpen.cpp)
    int tracePad = 0;                       // [Debug] TracePad (hidden): log the game code reading gas / brake (test.cpp)
    bool flipPresent = true;                // [Display] FlipPresent: windows shown without a copy (flip.cpp)
    bool preciseFrameLimiter = true;        // [Display] PreciseFrameLimiter (hidden): exact 60 fps wait instead of Sleep
    bool uiKeep43 = true;                   // [Display] UI4x3: 2D UI keeps 4:3 proportions on wide screens
    bool metric = true;                     // [Display] Units: imperial (mph, ft) | metric (km/h, m) (units.cpp)
    bool skipIntro = true;                  // [Display] SkipIntro: no logo / intro movies at startup (intro.cpp)

    // Camera (camera.cpp)
    int fovOffset = 0;                      // [Camera] FieldOfView: degrees added to the ride cameras' view (-10..30)
    bool extraCameras = true;
                                            // [Camera] ExtraCameras: more distances when cycling cameras with Select
    int cameraMotion = 6;                   // [Camera] CameraMotion: how much the ride camera moves with the bike, 0 off, 5 as made, 10 twice that
    int speedBlur = 10;                     // [Camera] SpeedBlurAmount: 0 off .. 10 (= 1.5's Medium, the only look its menu had)
    int softShadows = 1;                    // [Camera] SoftShadows: 0 off, 1 soft, 2 softer (shadows.cpp)
    bool smoothEdges = true;                // [Display] SmoothEdges: FXAA on the 3D world (photo_fx.cpp)
    enum class Lighting { Classic, Better, PS2 };
    Lighting lighting = Lighting::Better;   // [Display] RealisticLighting: keep the original 0/1 values
    bool surfaceDetail = true;              // [Display] SurfaceDetail (surface.cpp)
    bool groundFog = true;                  // [Display] GroundFog (fog.cpp)
    bool sunRays = true;                    // [Display] SunRays (sun.cpp)
    bool extraDirt = true;                  // [Display] ExtraDirt (dirt.cpp)
    bool ruts = true;                       // [Display] Ruts (ruts.cpp), with ExtraDirt
    bool rainOnCamera = true;               // [Display] RainOnCamera (rain_lens.cpp)
    int vignette = 3;                       // [Display] Vignette: 0 off, 1 sides, 2 top, 3 both, while riding (vignette.cpp)

    // Discord Rich Presence
    bool discordEnable = true;
    std::string discordAppId;               // Discord application ID (developer portal); empty = off
    bool discordShowTrack = true;
    bool discordSmallIcons = true;
};

// PS2 DualShock 2 buttons, in the order used for Config::ps2Map.
enum PS2Button { PS2_Cross, PS2_Circle, PS2_Square, PS2_Triangle, PS2_L1, PS2_R1, PS2_L2, PS2_R2,
                 PS2_Select, PS2_Start, PS2_L3, PS2_R3, PS2_COUNT };
const char* PS2ButtonName(int b);

// What the PC build's gameplay reads from its pad packet (Xbox-style roles, see patches.cpp).
enum GameInput { GI_Cross /*Compress, menu accept*/, GI_Circle /*Trick 1*/, GI_Square /*Brake*/, GI_Triangle /*Trick 2*/,
                 GI_L1 /*Clutch*/, GI_R1 /*Gas*/, GI_RotL, GI_RotR, GI_Select, GI_Start, GI_L3, GI_R3, GI_COUNT };
enum class PadKind;
bool UsesPS2Layout(PadKind kind);
// The controller button (VirtualButton, or -1) that drives a game input on this kind of controller.
// riding=false (menus): the PS2 layout maps one-to-one so Cross accepts and Circle goes back.
int GameInputControl(PadKind kind, int gi, bool riding = true);

extern Config g_cfg;

// Reads BetterMTX.ini in dir (taking an MTXEnhanced.ini from before the rename over), creating it (defaults) or converting an older layout first.
enum class SettingsResult { Existing, Created, Converted, Failed };
SettingsResult LoadConfig(const std::string& dir);
// Writes the whole settings file from c (game thread; used by the in-game settings menu).
bool SaveConfig(const Config& c);
// Re-reads g_cfg.layout into the number the controller thread uses.
void ApplyLayout();
// Folder for the settings/log: the game folder, or %LOCALAPPDATA%\BetterMTX for a game in Program Files.
std::string SettingsDir(const std::string& gameDir);
const char* ActionName(int a);
// Gyro steering: degrees of controller turn for full lock at a Gyro Sensitivity (1..10).
inline float GyroFullLockAngle(int sensitivity) { return 65.0f - 5.0f * (sensitivity < 1 ? 1 : sensitivity > 10 ? 10 : sensitivity); }
