#pragma once

// DualSense over Bluetooth: HD haptics (the grip actuators play a waveform, 3 kHz stereo, instead of the classic
// two-motor rumble; fed from the SDL thread, haptics.cpp) and the speaker (the routed game sounds). Own thread.
struct Ds5HapticFeed {
    float engine = 0;       // 0..1 engine strength
    float revs = 0;         // 0..1 (firing rate and pitch)
    float gasTex = 0;       // 0..1 ground under the rear wheel (right grip)
    float brakeTex = 0;     // 0..1 ground under the front wheel + brake grind (left grip)
    float thump = 0;        // 0..1 landings, bumps (both grips, low)
    float impactBig = 0;    // 0..1 the game's own rumble, heavy motor
    float impactSmall = 0;  // 0..1 the game's own rumble, light motor
    float gripLight = 0;    // 0..1 the classic grip rumble's riding feel (as the light / heavy motor would get it)
    float gripHeavy = 0;
    float speed = 0;        // 0..1 bike speed on the ground: handlebar shake
};

void Ds5HapticsFeed(const Ds5HapticFeed& f);
bool Ds5HapticsLive();      // a DualSense is connected over Bluetooth and takes the haptics reports
void Ds5HapticsStart();
void Ds5HapticsStop();
