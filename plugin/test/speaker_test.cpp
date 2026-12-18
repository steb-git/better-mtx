// Plays a 2 s two-tone chime on a Bluetooth DS4 speaker through ds4_speaker.cpp, using a stub mixer.
#include <windows.h>
#include <cmath>
#include <cstdio>
#include "../src/audio_hook.h"
#include "../src/config.h"
#include "../src/ds4_speaker.h"
#include "../src/log.h"

Config g_cfg;
static double g_t = 0;
int AudioMixSpeaker(float* out, int n, const SpeakerRouting&) {
    for (int i = 0; i < n; ++i, g_t += 1.0 / 32000) {
        double f = g_t < 1.0 ? 880.0 : 1320.0;
        double env = g_t < 2.0 ? std::exp(-3.0 * std::fmod(g_t, 1.0)) : 0.0;
        out[i] = (float)(0.6 * env * std::sin(2 * 3.14159265 * f * g_t));
    }
    return g_t < 2.0;
}

int main() {
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir);
    LogInit(std::string(dir) + "\\speaker_test.log");
    SpeakerSetLightbar(0xFF0000);   // red at start
    SpeakerStart();
    Sleep(1200);
    SpeakerSetLightbar(0x00FF20);   // green mid-chime
    Sleep(3300);
    SpeakerStop();
    std::puts("done");
}
