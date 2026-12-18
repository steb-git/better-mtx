// Lists the controllers SDL sees, with the plugin's SDL hints (RawInput + WGI on, as with impulse triggers on):
// name, type, vendor/product, path, rumble and trigger-rumble capability. No rumble is sent.
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    bool plain = argc > 1 && !std::strcmp(argv[1], "--plain");   // without the RawInput / WGI hints
    if (!plain) {
        SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "1");
        SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) { std::printf("SDL_Init failed: %s\n", SDL_GetError()); return 1; }
    SDL_Delay(1500);   // let the backends find their devices
    SDL_UpdateGamepads();
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    std::printf("%s: %d gamepad(s)\n", plain ? "default backends" : "RawInput + WGI", n);
    for (int i = 0; i < n; ++i) {
        SDL_Gamepad* g = SDL_OpenGamepad(ids[i]);
        if (!g) continue;
        SDL_PropertiesID p = SDL_GetGamepadProperties(g);
        const char* path = SDL_GetGamepadPath(g);
        std::printf("  %s  type=%s  vid=%04X pid=%04X\n    path=%s\n    rumble=%d trigger_rumble=%d\n",
                    SDL_GetGamepadName(g), SDL_GetGamepadStringForType(SDL_GetGamepadType(g)), SDL_GetGamepadVendor(g),
                    SDL_GetGamepadProduct(g), path ? path : "(none)",
                    SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false),
                    SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false));
        SDL_CloseGamepad(g);
    }
    SDL_free(ids);
    SDL_Quit();
    return 0;
}

