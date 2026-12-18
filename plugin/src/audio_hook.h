#pragma once

// DirectSound hooks on MTX.exe's own sound device (Bink videos use their own and are untouched).
// Gives engine telemetry for haptics: the bike engine is a looping buffer whose pitch the game
// re-sets every frame from the revs.
void InstallAudioHooks();

struct EngineTelemetry {
    bool running = false;   // an engine sound is playing and being pitched right now
    float revs = 0;         // 0..1, normalised from the pitch range seen so far
    float ratio = 0;        // raw playback-rate / base-rate of the loudest engine layer
};
EngineTelemetry GetEngineTelemetry();   // SDL thread only (keeps normalisation state)
bool EngineRunning();                    // any thread

// Controller speaker: mixes the routed game sounds as 32 kHz mono into out[n] (called every few ms
// from the speaker thread). Returns how many sounds contributed.
struct SpeakerRouting {
    float voice = 1.0f;   // announcer / speech (mono streams)
    float ui = 1.0f;      // menu sounds (one-shots while not riding)
    float engine = 1.0f;  // bike engine loops
};
int AudioMixSpeaker(float* out, int n, const SpeakerRouting& r);