// Xbox controller rumble/impulse-trigger test using the same SDL3 as the plugin.
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <cmath>
#include <cstdio>
#include <cstring>

static void Step(SDL_Gamepad* g, const char* what, Uint16 low, Uint16 high, Uint16 lt, Uint16 rt, int ms) {
    std::printf("  %-44s", what);
    bool a = SDL_RumbleGamepad(g, low, high, ms + 100);
    bool b = SDL_RumbleGamepadTriggers(g, lt, rt, ms + 100);
    std::printf(" rumble %s, triggers %s\n", a ? "ok" : "FAIL", b ? "ok" : SDL_GetError());
    SDL_Delay(ms);
    SDL_RumbleGamepad(g, 0, 0, 0);
    SDL_RumbleGamepadTriggers(g, 0, 0, 0);
    SDL_Delay(400);
}

int main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_VIDEO)) { std::printf("SDL_Init failed: %s\n", SDL_GetError()); return 1; }
    SDL_Delay(1500);
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    SDL_Gamepad* xbox = nullptr;
    std::printf("%d gamepad(s):\n", n);
    for (int i = 0; i < n; ++i) {
        SDL_Gamepad* g = SDL_OpenGamepad(ids[i]);
        if (!g) continue;
        SDL_PropertiesID p = SDL_GetGamepadProperties(g);
        SDL_GamepadType t = SDL_GetGamepadType(g);
        const char* path = SDL_GetGamepadPath(g);
        std::printf("  [%d] %s  type=%s  vid=%04X pid=%04X  conn=%d\n      path=%s\n      rumble=%d trigger_rumble=%d\n", i,
                    SDL_GetGamepadName(g), SDL_GetGamepadStringForType(t), SDL_GetGamepadVendor(g), SDL_GetGamepadProduct(g),
                    (int)SDL_GetGamepadConnectionState(g), path ? path : "(none)",
                    SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false),
                    SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false));
        if (!xbox && (t == SDL_GAMEPAD_TYPE_XBOXONE || t == SDL_GAMEPAD_TYPE_XBOX360)) xbox = g;
        else SDL_CloseGamepad(g);
    }
    SDL_free(ids);
    if (!xbox) { std::puts("no Xbox controller found"); SDL_Quit(); return 1; }
    if (argc > 1 && !std::strcmp(argv[1], "probe")) { SDL_CloseGamepad(xbox); SDL_Quit(); return 0; }

    // Windows.Gaming.Input (used for the trigger motors) only gets input in the foreground app.
    SDL_Window* win = SDL_CreateWindow("Xbox trigger test - keep this window in front", 640, 160, 0);
    if (win) { SDL_RaiseWindow(win); SDL_PumpEvents(); }
    std::puts("\n>>> Press A on the Xbox controller (60 s)...");
    std::fflush(stdout);
    bool pressed = false;
    for (int i = 0; i < 6000 && !pressed; ++i) {
        SDL_PumpEvents();
        SDL_UpdateGamepads();
        pressed = SDL_GetGamepadButton(xbox, SDL_GAMEPAD_BUTTON_SOUTH);
        SDL_Delay(10);
    }
    if (!pressed) { std::puts("no button press seen"); SDL_CloseGamepad(xbox); SDL_Quit(); return 1; }
    for (int i = 0; i < 30; ++i) { SDL_PumpEvents(); SDL_UpdateGamepads(); SDL_Delay(10); }
    std::puts("A pressed.");
    if (argc > 1 && !std::strcmp(argv[1], "live")) {
        // Interactive: each trigger buzzes its own motor as hard as you pull it; left stick drives the big
        // (left grip) motor, right stick the small (right grip) motor. 60 s, or press B to stop.
        std::puts("\nLIVE: pull LT/RT -> that trigger buzzes. Move left stick -> left grip motor,"
                  " right stick -> right grip motor. Press B to finish.");
        std::fflush(stdout);
        auto mag = [&](SDL_GamepadAxis x, SDL_GamepadAxis y) {
            float fx = SDL_GetGamepadAxis(xbox, x) / 32767.0f, fy = SDL_GetGamepadAxis(xbox, y) / 32767.0f;
            float m = std::sqrt(fx * fx + fy * fy);
            return m < 0.15f ? 0.0f : std::fmin(1.0f, (m - 0.15f) / 0.85f);
        };
        bool failed = false;
        int okCount = 0, failCount = 0;
        float peakL = 0, peakR = 0, peakBig = 0, peakSmall = 0;
        for (int i = 0; i < 6000; ++i) {
            SDL_PumpEvents();
            SDL_UpdateGamepads();
            if (SDL_GetGamepadButton(xbox, SDL_GAMEPAD_BUTTON_EAST)) break;
            float lt = SDL_GetGamepadAxis(xbox, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0f;
            float rt = SDL_GetGamepadAxis(xbox, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0f;
            float big = mag(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY);
            float small = mag(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY);
            if (lt < 0.05f) lt = 0;
            if (rt < 0.05f) rt = 0;
            peakL = std::fmax(peakL, lt); peakR = std::fmax(peakR, rt);
            peakBig = std::fmax(peakBig, big); peakSmall = std::fmax(peakSmall, small);
            if (i % 2 == 0) {   // every 20 ms
                bool ok = SDL_RumbleGamepadTriggers(xbox, (Uint16)(lt * 65535), (Uint16)(rt * 65535), 200);
                (ok ? okCount : failCount)++;
                if (!ok && !failed) { failed = true; std::printf("trigger rumble failed: %s\n", SDL_GetError()); }
                if (ok && failed && okCount == 1) std::printf("trigger rumble working after %d failures\n", failCount);
                SDL_RumbleGamepad(xbox, (Uint16)(big * 65535), (Uint16)(small * 65535), 200);
            }
            SDL_Delay(10);
        }
        SDL_RumbleGamepadTriggers(xbox, 0, 0, 0);
        SDL_RumbleGamepad(xbox, 0, 0, 0);
        std::printf("trigger commands: %d ok, %d failed\n", okCount, failCount);
        std::printf("done. furthest seen: LT %.0f%%  RT %.0f%%  left stick %.0f%%  right stick %.0f%%\n",
                    peakL * 100, peakR * 100, peakBig * 100, peakSmall * 100);
        SDL_Delay(200); SDL_CloseGamepad(xbox); SDL_Quit(); return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "triggers")) {
        std::puts("\nLEFT trigger: 3 taps");
        for (int i = 0; i < 3; ++i) { SDL_RumbleGamepadTriggers(xbox, 0xFFFF, 0, 250); SDL_Delay(250); SDL_RumbleGamepadTriggers(xbox, 0, 0, 0); SDL_Delay(350); }
        SDL_Delay(1000);
        std::puts("RIGHT trigger: one long buzz");
        SDL_RumbleGamepadTriggers(xbox, 0, 0xFFFF, 2100); SDL_Delay(2000); SDL_RumbleGamepadTriggers(xbox, 0, 0, 0);
        SDL_Delay(300); SDL_CloseGamepad(xbox); SDL_Quit(); return 0;
    }
    std::puts("\nPlaying on the Xbox controller:");
    Step(xbox, "1. left grip, big motor", 0xC000, 0, 0, 0, 1000);
    Step(xbox, "2. right grip, small motor", 0, 0xC000, 0, 0, 1000);
    Step(xbox, "3. LEFT TRIGGER (brake) only", 0, 0, 0xC000, 0, 1200);
    Step(xbox, "4. RIGHT TRIGGER (gas) only", 0, 0, 0, 0xC000, 1200);
    std::printf("  %-44s", "5. engine on the gas: pulsing right trigger");
    bool ok = true;
    for (int i = 0; i < 100; ++i) {   // 2 s, pulse rate rising like revs
        float rev = i / 100.0f, ph = std::fmod(i * (0.15f + 0.35f * rev), 1.0f);
        Uint16 v = (Uint16)((ph < 0.4f ? 0.55f : 0.25f) * (0.5f + 0.5f * rev) * 65535);
        ok &= SDL_RumbleGamepadTriggers(xbox, 0, v, 100);
        SDL_RumbleGamepad(xbox, 0, (Uint16)(v / 3), 100);
        SDL_Delay(20);
    }
    SDL_RumbleGamepad(xbox, 0, 0, 0);
    SDL_RumbleGamepadTriggers(xbox, 0, 0, 0);
    std::printf(" %s\n", ok ? "ok" : SDL_GetError());
    SDL_Delay(300);
    SDL_CloseGamepad(xbox);
    SDL_Quit();
    return 0;
}
