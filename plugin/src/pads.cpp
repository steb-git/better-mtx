#include "pads.h"
#include "terrain.h"

#include <windows.h>
#include <timeapi.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

#include "config.h"
#include "audio_hook.h"
#include "bikecolor.h"
#include "haptics.h"
#include "patches.h"
#include "log.h"
#include "test.h"

// VirtualButtonName lives in config.cpp (shared with the setup program).


namespace {

struct Physical {
    SDL_JoystickID id = 0;
    SDL_Gamepad* pad = nullptr;
    PadKind kind = PadKind::Other;
    PadState state;
    Uint64 lastActive = 0;
    DWORD lastInputTick = 0;      // GetTickCount of the last input (disconnect popup: was it in use?)
    HapticOutput haptic;
    bool triggerMotors = false;   // impulse triggers reported by SDL (Xbox One/Series)
};

std::mutex g_mutex;                     // guards g_players and g_rumble
PadState g_players[kMaxPlayers];
float g_rumble[kMaxPlayers][2] = {};
std::atomic<bool> g_run{false};
HANDLE g_thread = nullptr;
std::atomic<bool> g_triggerHints{false};   // SDL started with the impulse-trigger input backends
std::atomic<unsigned> g_ledPreview[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};   // settings menu preview: DS4, DualSense
std::atomic<unsigned> g_lostSeq{0};
std::atomic<unsigned long> g_lostActive{0};
std::atomic<int> g_connected{0};

PadKind KindOf(SDL_Gamepad* p) {
    switch (SDL_GetGamepadType(p)) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return PadKind::Xbox;
    case SDL_GAMEPAD_TYPE_PS3: return PadKind::DualShock3;
    case SDL_GAMEPAD_TYPE_PS4: return PadKind::DualShock4;
    case SDL_GAMEPAD_TYPE_PS5: return PadKind::DualSense;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PadKind::Switch;
    default: return PadKind::Other;
    }
}

float Axis(SDL_Gamepad* p, SDL_GamepadAxis a) {
    return std::max(-1.0f, SDL_GetGamepadAxis(p, a) / 32767.0f);
}

// Radial deadzone with rescale so small movements still start from zero.
void Deadzone(float& x, float& y, float dz) {
    float m = std::sqrt(x * x + y * y);
    if (m < dz) { x = y = 0; return; }
    float s = std::min(1.0f, (m - dz) / (1 - dz)) / m;
    x *= s; y *= s;
}

PadState Read(Physical& ph) {
    PadState s;
    SDL_Gamepad* p = ph.pad;
    s.connected = true;
    s.kind = ph.kind;
    s.lx = Axis(p, SDL_GAMEPAD_AXIS_LEFTX);  s.ly = Axis(p, SDL_GAMEPAD_AXIS_LEFTY);
    s.rx = Axis(p, SDL_GAMEPAD_AXIS_RIGHTX); s.ry = Axis(p, SDL_GAMEPAD_AXIS_RIGHTY);
    Deadzone(s.lx, s.ly, g_cfg.stickDeadzone);
    Deadzone(s.rx, s.ry, g_cfg.stickDeadzone);
    s.lt = std::max(0.0f, Axis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    s.rt = std::max(0.0f, Axis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    struct { int v; SDL_GamepadButton b; } map[] = {
        {VBTN_A, SDL_GAMEPAD_BUTTON_SOUTH}, {VBTN_B, SDL_GAMEPAD_BUTTON_EAST},
        {VBTN_X, SDL_GAMEPAD_BUTTON_WEST}, {VBTN_Y, SDL_GAMEPAD_BUTTON_NORTH},
        {VBTN_LB, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {VBTN_RB, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {VBTN_BACK, SDL_GAMEPAD_BUTTON_BACK}, {VBTN_START, SDL_GAMEPAD_BUTTON_START},
        {VBTN_L3, SDL_GAMEPAD_BUTTON_LEFT_STICK}, {VBTN_R3, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
        {VBTN_GUIDE, SDL_GAMEPAD_BUTTON_GUIDE}, {VBTN_TOUCHPAD, SDL_GAMEPAD_BUTTON_TOUCHPAD},
        {VBTN_DUP, SDL_GAMEPAD_BUTTON_DPAD_UP}, {VBTN_DDOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {VBTN_DLEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {VBTN_DRIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    };
    for (auto& m : map)
        if (SDL_GetGamepadButton(p, m.b)) s.buttons |= 1u << m.v;
    if (s.lt > g_cfg.triggerThreshold) s.buttons |= 1u << VBTN_LT;
    if (s.rt > g_cfg.triggerThreshold) s.buttons |= 1u << VBTN_RT;
    return s;
}

bool Active(const PadState& s) {
    return s.buttons || std::fabs(s.lx) > 0.3f || std::fabs(s.ly) > 0.3f || std::fabs(s.rx) > 0.3f ||
           std::fabs(s.ry) > 0.3f || s.lt > 0.3f || s.rt > 0.3f;
}

void ThreadMain() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Xbox One/Series: through XInput SDL has no trigger motors. RawInput + Windows.Gaming.Input gives the
    // impulse triggers (USB and Bluetooth); they start working after the first button press, once the
    // two are matched up. (WGI only sees input while the game window is in front, which it is when playing.)
    g_triggerHints = g_cfg.triggerRumble;   // read once per SDL start: switching on later restarts this thread
    if (g_triggerHints) {
        SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "1");
        SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
    } else {
        SDL_ResetHint(SDL_HINT_JOYSTICK_RAWINPUT);
        SDL_ResetHint(SDL_HINT_JOYSTICK_WGI);
    }
    // DualShock 3: Windows has no built-in driver. With Sony's sixaxis.sys or DsHidMini (SDL mode) SDL reads it
    // directly (buttons, sticks, both motors); in DsHidMini's XInput/DS4Windows modes it shows up as those pads.
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3_SIXAXIS_DRIVER, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        Log("SDL_Init failed: %s", SDL_GetError());
        return;
    }
    Log("SDL %d.%d.%d initialised", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);
    timeBeginPeriod(1);
    std::vector<Physical> phys;
    SDL_JoystickID ownerId[kMaxPlayers] = {};   // who played as whom on the last pass (disconnect popup)

    while (g_run) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                Physical ph;
                ph.id = e.gdevice.which;
                ph.pad = SDL_OpenGamepad(ph.id);
                if (!ph.pad) { Log("open gamepad %u failed: %s", ph.id, SDL_GetError()); continue; }
                ph.kind = KindOf(ph.pad);
                ph.lastActive = SDL_GetTicks();
                Log("connected: %s (type %d, kind %d)", SDL_GetGamepadName(ph.pad), (int)SDL_GetGamepadType(ph.pad), (int)ph.kind);
                ph.triggerMotors = SDL_GetBooleanProperty(SDL_GetGamepadProperties(ph.pad), SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false);
                {   // Pads that pose as an Xbox One (e.g. a Stadia controller through WinStadia: vid 045E pid 02FD, but
                    // its HID path says VID_18D1) have no trigger motors, yet SDL's RawInput/WGI path reports them;
                    // the engine and brakes then went to motors that don't exist (user, 2026-12-19). Trust the path.
                    const char* path = SDL_GetGamepadPath(ph.pad);
                    char up[512] = {};
                    for (size_t i = 0; path && path[i] && i + 1 < sizeof up; ++i) up[i] = (char)toupper((unsigned char)path[i]);
                    const char* vid = std::strstr(up, "VID_");
                    if (vid && std::strncmp(vid, "VID_045E", 8)) ph.triggerMotors = false;
                    Log("  id %04X:%04X, %s", SDL_GetGamepadVendor(ph.pad), SDL_GetGamepadProduct(ph.pad), path ? path : "(no path)");
                }
                Log("  rumble: %s", SDL_GetBooleanProperty(SDL_GetGamepadProperties(ph.pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false)
                                        ? "yes" : "no (SDL found no motors on this controller / connection)");
                if (ph.kind == PadKind::Xbox)
                    Log("  impulse triggers: %s", ph.triggerMotors ? "yes" : "no (this controller or connection has none): big motor instead");
                phys.push_back(ph);
            } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
                for (size_t i = 0; i < phys.size(); ++i)
                    if (phys[i].id == e.gdevice.which) {
                        Log("disconnected: %s", SDL_GetGamepadName(phys[i].pad));
                        bool owned = false;
                        for (SDL_JoystickID o : ownerId) owned |= o == phys[i].id;
                        DWORD active = phys[i].lastInputTick;
                        SDL_CloseGamepad(phys[i].pad);
                        phys.erase(phys.begin() + i);
                        // a player's controller, and (one shared player) no other controller to take over
                        if (owned && (g_cfg.splitPlayers || phys.empty())) {
                            g_lostActive = active;
                            ++g_lostSeq;
                        }
                        break;
                    }
            }
        }

        Uint64 now = SDL_GetTicks();
        for (auto& ph : phys) {
            ph.state = Read(ph);
            if (Active(ph.state)) { ph.lastActive = now; ph.lastInputTick = GetTickCount(); }
        }

        // Player assignment: shared mode -> most recently active controller is player 1.
        // Split mode -> controllers in connection order.
        Physical* owner[kMaxPlayers] = {};
        if (g_cfg.splitPlayers) {
            for (int p = 0; p < kMaxPlayers && p < (int)phys.size(); ++p) owner[p] = &phys[p];
        } else {
            for (auto& ph : phys)
                if (!owner[0] || ph.lastActive > owner[0]->lastActive) owner[0] = &ph;
        }

        for (int p = 0; p < kMaxPlayers; ++p) ownerId[p] = owner[p] ? owner[p]->id : 0;
        g_connected = (int)phys.size();
        float rumble[kMaxPlayers][2];
        {
            std::lock_guard lock(g_mutex);
            for (int p = 0; p < kMaxPlayers; ++p) {
                g_players[p] = owner[p] ? owner[p]->state : PadState{};
                rumble[p][0] = g_rumble[p][0];
                rumble[p][1] = g_rumble[p][1];
            }
        }

        EngineTelemetry engine = GetEngineTelemetry();
        TerrainSample terrain = TakeTerrainSample();
        {   // every 5 s while riding: what the terrain feedback is working from (for tuning)
            static float maxBump[2], maxSlide; static int lastT[2] = {-1, -1}; static DWORD lastLog; static bool any;
            if (terrain.valid) {
                any = true;
                for (int w = 0; w < 2; ++w) { maxBump[w] = std::max(maxBump[w], terrain.bump[w]); if (terrain.terrain[w] >= 0) lastT[w] = terrain.terrain[w]; }
                maxSlide = std::max({maxSlide, terrain.slide[0], terrain.slide[1]});
            }
            if (GetTickCount() - lastLog > 5000) {
                if (any) Log("terrain: speed %.1f m/s %s, surface rear %d front %d, max bump %.4f/%.4f m, max slide %.2f m/s",
                             terrain.speed, terrain.inAir ? "air" : "ground", lastT[0], lastT[1], maxBump[0], maxBump[1], maxSlide);
                maxBump[0] = maxBump[1] = maxSlide = 0; any = false; lastLog = GetTickCount();
            }
            if (terrain.landing > 0) Log("terrain: landing at %.1f m/s", terrain.landing);
        }
        unsigned bikeColor = CurrentBikeColor();
        auto ledFor = [&](PadKind k) {   // [DualShock4] / [DualSense] LightbarColor + BikeColor
            bool ds5 = k == PadKind::DualSense;
            unsigned preview = g_ledPreview[ds5 ? 1 : 0];
            if (preview != 0xFFFFFFFFu) return preview;
            unsigned c = ds5 ? g_cfg.ds5LightbarColor : g_cfg.lightbarColor;
            if ((ds5 ? g_cfg.ds5LightbarBikeColor : g_cfg.lightbarBikeColor) && bikeColor != 0xFFFFFFFFu) c = bikeColor;
            return c;
        };
        for (auto& ph : phys) {
            int player = -1;
            for (int p = 0; p < kMaxPlayers; ++p)
                if (owner[p] == &ph) player = p;
            // Shared player: a controller used at the same moment as player 1's is its twin - the same physical
            // pad seen twice, e.g. a Stadia controller read by SDL directly and through an Xbox emulator (ViGEm)
            // without HidHide. It gets the same vibration, so the motors don't stop and start as "last used"
            // flips between the two.
            if (player < 0 && !g_cfg.splitPlayers && owner[0] && now - ph.lastActive < 500) player = 0;
            if (player < 0) {           // idle controller: keep it quiet
                HapticsReset(ph.pad, ph.kind, ph.haptic);
                continue;
            }
            HapticInputs in;
            in.rumbleBig = rumble[player][0];
            in.rumbleSmall = rumble[player][1];
            {
                auto val = [&](int vb) {
                    if (vb == VBTN_LT) return ph.state.lt;
                    if (vb == VBTN_RT) return ph.state.rt;
                    return vb >= 0 && (ph.state.buttons >> vb & 1) ? 1.0f : 0.0f;
                };
                auto side = [](int vb) { return vb == VBTN_LT ? 0 : vb == VBTN_RT ? 1 : -1; };
                int gas = GameInputControl(ph.kind, GI_R1), brake = GameInputControl(ph.kind, GI_Square);
                in.throttle = val(gas);
                in.brake = val(brake);
                in.clutch = val(GameInputControl(ph.kind, GI_L1));
                in.gasTrigger = side(gas);
                in.brakeTrigger = side(brake);
            }
            if (player == 0) {
                // Keyboard / button gas: only when gas is not on a trigger (else an untouched RT would buzz).
                if (in.gasTrigger < 0) in.throttle = std::max(in.throttle, GameGasPressure() / 255.0f);
                // Riding = player 1's bike physics is running (not paused, menus or loading). The engine sound
                // is only a fallback: it depends on the SFX volume and can come from other bikes.
                in.onBike = TerrainHookActive() ? terrain.valid : engine.running;
                in.revs = engine.revs;
                if (terrain.valid) {
                    in.terrainValid = true;
                    in.speed = std::fabs(terrain.speed);
                    in.inAir = terrain.inAir;
                    for (int w = 0; w < 2; ++w) {
                        in.rough[w] = terrain.touching[w] ? TerrainRoughness(terrain.terrain[w]) : 0.0f;
                        in.bump[w] = terrain.bump[w];
                        in.slide[w] = terrain.slide[w];
                    }
                    in.landing = terrain.landing;
                }
            }
            in.ledColor = ledFor(ph.kind);
            in.lightbar = (ph.kind == PadKind::DualSense ? g_cfg.ds5Lightbar : g_cfg.ds4Lightbar) ||
                          g_ledPreview[ph.kind == PadKind::DualSense ? 1 : 0] != 0xFFFFFFFFu;
            in.triggerMotors = ph.kind == PadKind::Xbox && ph.triggerMotors && g_cfg.triggerRumble;
            HapticsUpdate(ph.pad, ph.kind, in, ph.haptic);
        }
        SDL_Delay(4);
    }

    for (auto& ph : phys) { HapticsReset(ph.pad, ph.kind, ph.haptic); SDL_CloseGamepad(ph.pad); }
    timeEndPeriod(1);
    SDL_Quit();
}

}  // namespace

// Win32 thread rather than std::thread: a joinable std::thread destroyed at process exit calls
// std::terminate, and the game may exit without releasing DirectInput.
void PadsStart() {
    if (g_test.on) return;   // background test: the player's controllers are left alone (test.cpp)
    if (g_run.exchange(true)) return;
    g_thread = CreateThread(nullptr, 0, [](LPVOID) -> DWORD { ThreadMain(); return 0; }, nullptr, 0, nullptr);
}

void PadsStop() {
    if (!g_run.exchange(false)) return;
    if (g_thread) {
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
}

PadState PadsGet(int player) {
    if (PadState t; TestPad(player, t)) return t;
    std::lock_guard lock(g_mutex);
    return (player >= 0 && player < kMaxPlayers) ? g_players[player] : PadState{};
}

void PadsSetGameRumble(int player, float heavy, float light) {
    if (player < 0 || player >= kMaxPlayers) return;
    std::lock_guard lock(g_mutex);
    g_rumble[player][0] = std::clamp(heavy, 0.0f, 1.0f);
    g_rumble[player][1] = std::clamp(light, 0.0f, 1.0f);
}

int PadsVirtualCount() { return g_cfg.splitPlayers ? kMaxPlayers : 1; }

PadsLost PadsLastLost() { return {g_lostSeq.load(), g_lostActive.load()}; }
int PadsConnectedCount() { return g_test.on ? 1 : (int)g_connected; }

void PadsSetLedPreview(PadKind kind, unsigned rgb) { g_ledPreview[kind == PadKind::DualSense ? 1 : 0] = rgb; }

// [Xbox] ImpulseTriggers switched on while SDL runs without the RawInput / WGI backends it needs: restart the
// controller thread (SDL reopens the controllers; about a quarter second without input).
void PadsApplyTriggerSetting() {
    if (!g_cfg.triggerRumble || g_triggerHints || !g_run) return;
    Log("impulse triggers on: restarting the controller thread for its input backends");
    PadsStop();
    PadsStart();
}
