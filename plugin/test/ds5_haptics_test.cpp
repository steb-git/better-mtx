// Tests a Bluetooth DualSense through ds5_haptics.cpp.
//   ds5_haptics_test          grips: 1.5 s engine revving up, 1 s ground right, 1 s left, two thumps;
//                             speaker at the same time: a 2 s two-tone chime
//   ds5_haptics_test file X   speaker only: 6 s steady tone, then 6 s of X (raw 32 kHz mono float32)
//   ds5_haptics_test offline X  the same after Enter, for the user to run alone
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../src/audio_hook.h"
#include "../src/config.h"
#include "../src/ds5_haptics.h"
#include "../src/log.h"

Config g_cfg;
static volatile double g_t = 0;
static std::vector<float> g_file;
static size_t g_filePos = 0;
int AudioMixSpeaker(float* out, int n, const SpeakerRouting&) {
    if (!g_file.empty()) {
        int played = 0;
        for (int i = 0; i < n; ++i) out[i] = g_filePos < g_file.size() ? (++played, g_file[g_filePos++]) : 0.0f;
        return played > 0;
    }
    double t = g_t;
    for (int i = 0; i < n; ++i, t += 1.0 / 32000) {
        double f = t < 1.0 ? 880.0 : 1320.0;
        double env = t < 2.0 ? std::exp(-3.0 * std::fmod(t, 1.0)) : 0.0;
        out[i] = (float)(0.6 * env * std::sin(2 * 3.14159265 * f * t));
    }
    g_t = t;
    return t < 2.0;
}

// Speaker: a 6 s steady tone, 1.5 s silence, then the first 6 s of the file.
static void PlayToneAndMusic(const char* path) {
    FILE* fp = std::fopen(path, "rb");
    if (!fp) { std::puts("cannot open the music file"); return; }
    std::vector<float> music;
    float buf[4096];
    size_t k;
    while ((k = std::fread(buf, sizeof(float), 4096, fp)) > 0) music.insert(music.end(), buf, buf + k);
    std::fclose(fp);
    if (music.size() > 6 * 32000) music.resize(6 * 32000);
    g_file.assign(music.size(), 0.0f);
    g_filePos = g_file.size();
    Ds5HapticsStart();
    Sleep(1000);
    if (!Ds5HapticsLive()) { std::puts("No DualSense found over Bluetooth."); Ds5HapticsStop(); return; }
    for (int i = 0; i < 2; ++i) {
        if (i == 0) for (size_t j = 0; j < g_file.size(); ++j) g_file[j] = (float)(0.5 * std::sin(2 * 3.14159265 * 660.0 * j / 32000.0));
        else g_file = music;
        Log("speaker test: %s", i ? "music" : "tone");
        std::puts(i ? "Playing: music" : "Playing: steady tone");
        g_filePos = 0;
        Sleep((DWORD)(g_file.size() / 32) + 1500);
    }
    Ds5HapticsStop();
}

int main(int argc, char** argv) {
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir);
    LogInit(std::string(dir) + "\\ds5_haptics_test.log");
    if (argc > 2 && !std::strcmp(argv[1], "file")) { PlayToneAndMusic(argv[2]); std::puts("done"); return 0; }
    if (argc > 2 && !std::strcmp(argv[1], "loud")) {
        // Speaker loudness: the music at about the game's speaker level (peak ~0.3), volume 71, per variant.
        FILE* fp = std::fopen(argv[2], "rb");
        if (!fp) { std::puts("cannot open the music file"); return 1; }
        float buf[4096];
        size_t k;
        while ((k = std::fread(buf, sizeof(float), 4096, fp)) > 0) g_file.insert(g_file.end(), buf, buf + k);
        std::fclose(fp);
        if (g_file.size() > 5 * 32000) g_file.resize(5 * 32000);
        for (float& x : g_file) x *= 0.22f;
        g_cfg.speakerVolume = 71;
        g_filePos = g_file.size();
        Ds5HapticsStart();
        Sleep(1000);
        struct { float boost; int pre; } v[] = {{1, 4}, {3, 4}, {3, 7}};
        for (int i = 0; i < 3; ++i) {
            g_cfg.ds5SpeakerBoost = v[i].boost;
            g_cfg.ds5SpeakerPreGain = v[i].pre;
            Log("variant %d: boost %.1f, preamp %d", i + 1, v[i].boost, v[i].pre);
            std::printf("variant %d\n", i + 1);
            g_filePos = 0;
            Sleep((DWORD)(g_file.size() / 32) + 1500);
        }
        Ds5HapticsStop();
        std::puts("done");
        return 0;
    }    if (argc > 2 && !std::strcmp(argv[1], "offline")) {
        std::puts("DualSense speaker test\n");
        std::puts("1. Make sure the DualSense is connected over Bluetooth.");
        std::puts("2. Press Enter, then listen: a steady tone (6 s), a short pause, then music (6 s).\n");
        std::getchar();
        PlayToneAndMusic(argv[2]);
        std::puts("\nDone. Tell Claude whether the tone and the music still had gaps. Press Enter to close.");
        std::getchar();
        return 0;
    }    Ds5HapticsStart();
    for (int i = 0; i < 100 && !Ds5HapticsLive(); ++i) Sleep(50);
    std::printf("live: %d\n", Ds5HapticsLive());
    Ds5HapticFeed f;
    for (int i = 0; i <= 30; ++i) { f.engine = 0.8f; f.revs = i / 30.0f; Ds5HapticsFeed(f); Sleep(50); }
    f = {}; f.gasTex = 0.9f; Ds5HapticsFeed(f); Sleep(1000);
    f = {}; f.brakeTex = 0.9f; Ds5HapticsFeed(f); Sleep(1000);
    for (int k = 0; k < 2; ++k) { f = {}; f.thump = 1.0f; Ds5HapticsFeed(f); Sleep(30); f = {}; Ds5HapticsFeed(f); Sleep(500); }
    Ds5HapticsStop();
    std::puts("done");
}
