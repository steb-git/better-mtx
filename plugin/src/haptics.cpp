#include "haptics.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "config.h"
#include "discord.h"
#include "ds4_speaker.h"
#include "ds5_haptics.h"
#include "log.h"
#include "patches.h"

namespace {

// DualSense output state block as SDL_SendGamepadEffect expects it (SDL_hidapi_ps5.c, 47 bytes).
#pragma pack(push, 1)
struct DS5Effects {
    Uint8 enable1, enable2, rumbleRight, rumbleLeft, headphoneVol, speakerVol, micVol, audioEnable,
        micLight, audioMute;
    Uint8 triggerR[11];
    Uint8 triggerL[11];
    Uint8 unknown1[6];
    Uint8 ledFlags, unknown2[2], ledAnim, ledBrightness, padLights, ledR, ledG, ledB;
};
#pragma pack(pop)
static_assert(sizeof(DS5Effects) == 47);

constexpr Uint8 kDS5EnableTriggerR = 0x04, kDS5EnableTriggerL = 0x08;

// Zone-based trigger effects (Nielk1's DualSense trigger notes). strengths: 10 zones, 0 = off, 1..8.
void ZoneEffect(Uint8 out[11], Uint8 mode, const int strengths[10], Uint8 freq = 0) {
    std::memset(out, 0, 11);
    Uint16 mask = 0;
    Uint32 packed = 0;
    for (int z = 0; z < 10; ++z) {
        if (strengths[z] <= 0) continue;
        mask |= 1u << z;
        packed |= (Uint32)((std::min(strengths[z], 8) - 1) & 7) << (3 * z);
    }
    out[0] = mode;
    out[1] = mask & 0xFF; out[2] = mask >> 8;
    out[3] = packed & 0xFF; out[4] = (packed >> 8) & 0xFF; out[5] = (packed >> 16) & 0xFF; out[6] = (packed >> 24) & 0xFF;
    if (mode == 0x26) out[9] = freq;
}

void TriggerOff(Uint8 out[11]) { std::memset(out, 0, 11); out[0] = 0x05; }

Uint16 U16(float v) { return (Uint16)(std::clamp(v, 0.0f, 1.0f) * 65535.0f); }

void SendDS5Triggers(SDL_Gamepad* pad, HapticOutput& out, const Uint8 r[11], const Uint8 l[11], Uint64 now) {
    if (out.ds5Sent && !std::memcmp(r, out.ds5TriggerR, 11) && !std::memcmp(l, out.ds5TriggerL, 11)) return;
    if (out.ds5Sent && now - out.lastSend < 16) return;   // ~60 Hz cap
    DS5Effects fx{};
    fx.enable1 = kDS5EnableTriggerR | kDS5EnableTriggerL;
    std::memcpy(fx.triggerR, r, 11);
    std::memcpy(fx.triggerL, l, 11);
    if (!SDL_SendGamepadEffect(pad, &fx, sizeof fx)) {
        static int warned = 0;
        if (warned++ < 3) Log("DualSense trigger effect failed: %s", SDL_GetError());
    }
    std::memcpy(out.ds5TriggerR, r, 11);
    std::memcpy(out.ds5TriggerL, l, 11);
    out.ds5Sent = true;
    out.lastSend = now;
}

}  // namespace

void HapticsUpdate(SDL_Gamepad* pad, PadKind kind, const HapticInputs& in, HapticOutput& out) {
    Uint64 now = SDL_GetTicks();
    // Main menu: the riding demo behind it would drive the game rumble, engine and ground - all off.
    bool frontEnd = GameInFrontEnd();
    float grip = g_cfg.rumble && !frontEnd ? g_cfg.rumbleScale : 0.0f;   // [Vibration] Rumble / RumbleStrength
    float heavy = std::clamp(in.rumbleBig * grip, 0.0f, 1.0f);
    float light = std::clamp(in.rumbleSmall * grip, 0.0f, 1.0f);
    const float gameHeavy = heavy, gameLight = light;
    float g = frontEnd ? 0.0f : std::clamp(std::max(in.rumbleBig, in.rumbleSmall) * g_cfg.rumbleScale, 0.0f, 1.0f);   // game impacts only (drives trigger effects)

    // Shared feel signals (player 1 riding): engine firing phase, brake grind texture, terrain, landings.
    bool riding = in.onBike && !frontEnd;
    float t = in.throttle > 0.05f ? in.throttle : 0.0f;   // resting finger: nothing
    float b = in.brake > 0.10f ? in.brake : 0.0f;
    if (t > 0 || b > 0) out.lastPedal = now;
    // Ground and landings only while the player is riding: the bike's physics also runs in instant replays,
    // after the finish (CPU takes over) and in demo mode, with nobody on the controls.
    bool driven = riding && out.lastPedal && now - out.lastPedal < 3000;
    if (riding) {   // firing beat: rate follows the revs
        out.phase += 0.004f * (7.0f + 16.0f * in.revs);
        out.phase -= std::floor(out.phase);
    }
    float firing = out.phase < 0.35f ? 1.0f : 0.70f;
    if (now >= out.grindNext) {
        // Brake grind: rough, uneven texture refreshed every 15-35 ms, with an occasional hard bite.
        out.rng = out.rng * 1664525u + 1013904223u;
        float r = ((out.rng >> 8) & 0xFFFF) / 65535.0f;
        out.grind = (r > 0.88f) ? 1.6f : 0.30f + 0.40f * (r / 0.88f);   // grit 0.30..0.70, bite 1.6 (clear jolt)
        out.grindNext = now + 15 + ((out.rng >> 4) % 21);
    }
    if (now - out.noiseAt >= 25) {   // ground texture jitter
        out.rng = out.rng * 1664525u + 1013904223u;
        out.noise = 0.55f + 0.45f * ((out.rng >> 8) & 0xFFFF) / 65535.0f;
        out.noiseAt = now;
    }
    for (int w = 0; w < 2; ++w)
        out.bumpEnv[w] = std::max(out.bumpEnv[w] * 0.92f, std::min(1.0f, in.bump[w] * 50.0f));
    out.landEnv = std::max(out.landEnv * 0.94f, std::min(1.0f, driven ? in.landing / 8.0f : 0.0f));
    float terrGas = 0, terrBrk = 0;   // rear wheel -> gas, front wheel -> brake
    if (driven && in.terrainValid && !in.inAir) {
        float sp = std::min(1.0f, in.speed / 18.0f);   // ~65 km/h = full texture
        float slideR = std::min(1.0f, in.slide[0] / 4.0f), slideAny = std::min(1.0f, std::max(in.slide[0], in.slide[1]) / 4.0f);
        terrGas = 0.40f * in.rough[0] * sp * out.noise + 0.55f * out.bumpEnv[0] + 0.25f * slideR;
        terrBrk = 0.50f * in.rough[1] * sp * out.noise + 0.70f * out.bumpEnv[1] + 0.35f * slideAny;
    }
    // Grinding needs the wheels turning: light at a standstill (reverse), full from ~30 km/h.
    float moving = in.terrainValid ? 0.35f + 0.65f * std::min(1.0f, in.speed / 8.0f) : 1.0f;

    // Big-motor feel: engine, brake grind, ground and landings. Used by controllers without trigger motors
    // (generic pads, Switch, Xbox 360), and on Xbox One/Series for whatever is not on a trigger (gas or brake
    // mapped to a button). Each part has its own switch; [Vibration] Rumble is the game's own rumble only.
    bool bigGas = !in.triggerMotors || in.gasTrigger < 0, bigBrake = !in.triggerMotors || in.brakeTrigger < 0;
    // Xbox One / Series with impulse triggers: the grips get the DualShock's riding feel too (user 2026-12-21: "the
    // impulse triggers are only the ones working and not the grip rumble, can we make them shake too just like how
    // the dualshock did"); before, its grips carried only the game's own rumble.
    const bool xboxGrip = kind == PadKind::Xbox && in.triggerMotors;
    bool bigKind = kind != PadKind::DualShock4 && kind != PadKind::DualSense && !xboxGrip;
    if (riding && bigKind && (bigGas || bigBrake)) {   // engine/grind need a pedal; ground/landing need 'driven'
        float engine = 0, grind = 0;
        if (bigGas && g_cfg.engineRumble)
            engine = (t * (0.14f + 0.16f * t + 0.10f * in.revs) + 0.08f * g_cfg.engineIdle) * firing * g_cfg.engineRumbleScale;
        if (bigBrake && g_cfg.brakeGrind && b > 0) grind = (0.10f + (0.04f + 0.14f * b) * moving * out.grind);
        float ground = 0, land = 0;
        if (g_cfg.groundRumble) {   // with impulse triggers, only the wheel whose control is not on a trigger
            ground = 0.6f * std::min(1.0f, std::max(bigGas ? terrGas : 0.0f, bigBrake ? terrBrk : 0.0f));
            if (bigGas && bigBrake) land = out.landEnv * 0.6f;   // else the landing kick is in the triggers
        }
        heavy = std::max(heavy, std::min(1.0f, engine + grind + ground));
        heavy = std::max(heavy, std::min(1.0f, land));
    }
    // DualShock 4 / DualSense body motors, and an Xbox One / Series pad's grips (light = right, heavy = left).
    //  Gas:   light-motor buzz whose strength, beat rate and beat depth follow the revs, each beat a little
    //         different; the heavy motor surges while the engine pulls (revs climbing) and kicks once when the
    //         revs drop suddenly under throttle (gear change, bogging on a landing).
    //  Brake: a soft, slightly uneven drag on the heavy motor, firmer with the pull and with speed.
    //  Ground and landings: rear-wheel texture on the light motor, bumps and landings on the heavy one.
    // Revs come from the bike's own engine sound (see audio_hook: loops that rev, not ambience).
    float feelLight = 0, feelHeavy = 0;   // the riding feel alone (no game rumble), for the DualSense HD grip layer
    if (!bigKind && riding) {
        float dt = 0.004f;   // SDL thread tick
        float prevSlow = out.revsSlow;
        out.revsSlow += (in.revs - out.revsSlow) * 0.03f;
        float climb = (out.revsSlow - prevSlow) / dt;   // revs per second
        out.accEnv = std::max(out.accEnv * 0.985f, std::clamp(climb * 0.6f, 0.0f, 1.0f) * (t > 0 ? 1.0f : 0.0f));
        if (t > 0.4f && in.revs < out.revsSlow - 0.12f && out.shiftEnv < 0.2f) {   // sudden drop: gear change
            out.shiftEnv = 1.0f;
            out.cut = true; out.cutRevs = in.revs; out.cutAt = now;
        }
        out.shiftEnv *= 0.93f;   // ~60 ms kick
        // Engine feel cut, like a real bike (user, 2026-12-19): pulling the clutch or changing gear stops the
        // buzz for a moment; it comes back as soon as the revs climb again (or after 0.6 s).
        bool clutch = in.clutch > 0.3f;
        if (clutch && !out.clutchWas) { out.cut = true; out.cutRevs = in.revs; out.cutAt = now; }
        out.clutchWas = clutch;
        if (out.cut) {
            out.cutRevs = std::min(out.cutRevs, in.revs);
            if ((now - out.cutAt > 120 && in.revs > out.cutRevs + 0.04f) || now - out.cutAt > 600) out.cut = false;
        }
        const float cutK = out.cut ? 0.12f : 1.0f;
        if (out.phase < out.lastPhase) {   // new firing beat
            out.rng = out.rng * 1664525u + 1013904223u;
            out.beatAmp = 0.75f + 0.5f * ((out.rng >> 8) & 0xFFFF) / 65535.0f;
        }
        out.lastPhase = out.phase;

        float buzz = 0, load = 0;
        if (g_cfg.engineRumble) {
            float k = g_cfg.engineRumbleScale;
            float depth = 0.55f - 0.30f * in.revs;   // low revs: distinct thumps; high revs: a tighter buzz
            float pulse = out.phase < 0.35f ? out.beatAmp : out.beatAmp * (1.0f - depth);
            buzz = (0.08f * g_cfg.engineIdle + t * (0.04f + 0.16f * in.revs)) * pulse * k * cutK;
            load = (t * (0.10f * out.accEnv) + 0.30f * out.shiftEnv) * k;
        }
        float drag = 0;
        if (g_cfg.brakeGrind && b > 0) {
            float soft = 0.85f + 0.15f * std::min(out.grind, 1.0f);   // grit without the hard bites
            drag = (0.05f + 0.11f * b) * moving * soft;
        }
        float tex = 0, thump = 0;
        if (g_cfg.groundRumble) {
            tex = 0.35f * std::min(1.0f, terrGas);
            thump = 0.30f * std::min(1.0f, std::max(out.bumpEnv[0], out.bumpEnv[1])) + 0.5f * out.landEnv + b * 0.25f * terrBrk;
        }
        const float kindK = xboxGrip ? 0.85f : 1.0f;   // the triggers carry the engine and brakes as well
        feelLight = std::min(buzz + tex, 1.0f) * kindK;
        feelHeavy = std::min(load + drag + thump, 1.0f) * kindK;
        light = std::max(light, feelLight);
        heavy = std::max(heavy, feelHeavy);
    } else if (!bigKind) {
        out.accEnv = out.shiftEnv = 0;
        out.revsSlow = in.revs;
        out.cut = out.clutchWas = false;
    }
    // DualSense over Bluetooth: HD haptics (ds5_haptics.cpp) play the same feel as a waveform, plus the classic
    // grip rumble (played by the waveform as well: the actuators can't take both) and a handlebar shake that
    // follows the speed. While they run, the classic rumble stays off.
    if (kind == PadKind::DualSense && g_cfg.ds5HdHaptics) {
        Ds5HapticFeed f;
        if (riding) {
            if (g_cfg.engineRumble)
                f.engine = std::min(1.0f, (0.10f * g_cfg.engineIdle + t * (0.35f + 0.45f * in.revs) + 0.5f * t * out.accEnv) *
                                              g_cfg.engineRumbleScale * (out.cut ? 0.12f : 1.0f));
            f.revs = in.revs;
            f.gripLight = feelLight;
            f.gripHeavy = feelHeavy;
            if (in.terrainValid && !in.inAir && g_cfg.groundRumble) f.speed = std::min(1.0f, in.speed / 20.0f);
            if (g_cfg.groundRumble) {
                f.gasTex = std::min(1.0f, terrGas);
                f.brakeTex = std::min(1.0f, terrBrk);
                f.thump = std::min(1.0f, 0.5f * std::max(out.bumpEnv[0], out.bumpEnv[1]) + 0.8f * out.landEnv);
            }
            if (g_cfg.brakeGrind && b > 0) f.brakeTex = std::max(f.brakeTex, (0.15f + 0.35f * b) * moving * std::min(out.grind, 1.3f));
        }
        f.impactBig = gameHeavy;
        f.impactSmall = gameLight;
        Ds5HapticsFeed(f);
        if (Ds5HapticsLive()) heavy = light = 0;
    }
    // Xbox with impulse triggers: the grips as a DualShock's (above), the engine and brakes in the triggers too (below).
    // Body rumble: the game drives the two motors separately (PS2 DualShock actuators 1 and 0).
    // Sent at most every 12 ms so Bluetooth isn't flooded (stopping is always sent at once).
    // DualShock 4: its motors are much stronger than the others' (user, 2026-12-19: too strong).
    if (kind == PadKind::DualShock4) { heavy *= 0.65f; light *= 0.65f; }
    Uint16 low = U16(heavy), high = U16(light);
    bool changed = low != out.low || high != out.high;
    bool stopping = !low && !high && (out.low || out.high);
    if ((changed && (stopping || now - out.lastRumble >= 12)) || ((low || high) && now - out.lastRumble > 150)) {
        SDL_RumbleGamepad(pad, low, high, 250);
        out.low = low; out.high = high;
        out.lastRumble = now;
    }

    // Lightbar (DualShock 4 / DualSense); resent now and then in case another app changed it. Off = dark (the
    // settings menu switches it while playing, so the last colour mustn't stay lit).
    const unsigned led = in.lightbar ? in.ledColor : 0x000000u;
    if ((kind == PadKind::DualShock4 || kind == PadKind::DualSense) && (led != out.led || now - out.lastLed > 5000)) {
        SDL_SetGamepadLED(pad, (Uint8)(led >> 16), (Uint8)(led >> 8), (Uint8)led);
        if (kind == PadKind::DualShock4) SpeakerSetLightbar(led);
        if (led != out.led) Log(in.lightbar ? "lightbar %06X" : "lightbar off", led);
        out.led = led;
        out.lastLed = now;
    }

    if (kind == PadKind::Xbox && in.triggerMotors) {
        // Impulse triggers ([Xbox] switches):
        //  RT (gas):   engine buzz from the moment it is pressed in game: stronger with the pull and the revs,
        //              with a firing beat that speeds up with the revs; plus the ground under the rear wheel.
        //  LT (brake): grinding: rough, uneven texture with occasional bites, harder with the pull and speed;
        //              plus the ground under the front wheel.
        //  both:       landing / crash kicks, strongest on the trigger you're holding.
        // Impulse motors are barely felt below ~25 %, so a held trigger never drops under ~30 %.
        float s = g * g_cfg.triggerRumbleScale;
        float k = g_cfg.triggerRumbleScale / 0.6f;   // [Xbox] TriggerStrength, 0.6 = default
        float eng = riding && t > 0 ? (0.30f + 0.30f * t + 0.15f * in.revs) * firing * k : 0.0f;
        float brk = riding && b > 0 ? (0.28f + (0.10f + 0.32f * b) * moving * out.grind) * k : 0.0f;   // floor + grit
        if (!g_cfg.xboxEngineTriggers) eng = 0;                     // [Xbox] EngineOnTriggers
        if (!g_cfg.brakeGrind) brk = 0;                             // [Xbox] BrakeGrind
        if (!g_cfg.xboxTerrainTriggers) terrGas = terrBrk = 0;      // [Xbox] TerrainOnTriggers
        eng += t * terrGas * k;
        brk += b * terrBrk * k;
        float land = out.landEnv * 0.8f * k;
        if (!g_cfg.xboxLandingTriggers) { land = 0; s = 0; }        // [Xbox] LandingKicks
        float side[2] = {0, 0};
        if (in.gasTrigger >= 0) side[in.gasTrigger] = std::max({eng, land, s * (t > 0.1f ? 1.0f : 0.35f)});
        if (in.brakeTrigger >= 0) side[in.brakeTrigger] = std::max({side[in.brakeTrigger], brk, land, s * (b > 0.1f ? 1.0f : 0.35f)});
        if (in.gasTrigger < 0 && in.brakeTrigger < 0) side[0] = side[1] = s * 0.35f;
        side[0] = std::min(side[0], 1.0f);
        side[1] = std::min(side[1], 1.0f);
        {   // every 10 s: average trigger output while held, to check the feel against the log
            static double sum[2]; static int cnt; static Uint64 last;
            sum[0] += side[0]; sum[1] += side[1]; ++cnt;
            if (now - last > 10000) {
                if (last && (sum[0] + sum[1]) > 0)
                    Log("impulse triggers: avg L %.0f%% R %.0f%% (gas %s, revs %.2f)", 100 * sum[0] / cnt, 100 * sum[1] / cnt,
                        in.gasTrigger == 1 ? "R" : in.gasTrigger == 0 ? "L" : "-", in.revs);
                sum[0] = sum[1] = 0; cnt = 0; last = now;
            }
        }
        Uint16 tl = U16(side[0]), tr = U16(side[1]);
        bool trigChanged = tr != out.trigR || tl != out.trigL;
        if ((trigChanged && now - out.lastSend >= 12) || (!tl && !tr && (out.trigL || out.trigR)) ||
            ((tr || tl) && now - out.lastSend > 150)) {
            if (!SDL_RumbleGamepadTriggers(pad, tl, tr, 250)) {
                static int logged = 0;
                if (logged++ < 3) Log("impulse triggers: %s", SDL_GetError());
                tl = tr = 0;   // not sent: try again on the next change / refresh
            }
            out.trigR = tr; out.trigL = tl; out.lastSend = now;
        }
    }

    if (kind == PadKind::DualSense && g_cfg.adaptiveTriggers) {
        // Only in play (user 2026-12-19): paused, a menu over the game (results, options), the paddock, the main
        // menu and loading leave both triggers free. (Before, the throttle kept a light spring and the brake its
        // lever everywhere but the main menu.)
        const bool inPlay = riding && !GameMenuOpen() && !GameInPaddock();
        Uint8 eff[2][11];
        TriggerOff(eff[0]);
        TriggerOff(eff[1]);
        if (inPlay && in.gasTrigger >= 0) {
            Uint8* r = eff[in.gasTrigger];
            if (g > 0.2f) {
                // Impact / crash: the throttle trigger shakes with the hit.
                int amp = 2 + (int)(g * 6);
                int zones[10]; std::fill(zones, zones + 10, amp);
                ZoneEffect(r, 0x26, zones, (Uint8)(25 + g * 20));
            } else {
                // Riding (user, 2026-12-19): a resistance step in the first third of the pull, then past it the
                // throttle buzzes like a real bike's, stronger and faster with the revs and the pull (quantised
                // to limit traffic). The trigger can't resist and buzz at once, so it switches at the step
                // (with some overlap so it doesn't flicker). Clutch / gear change: the buzz stops until the revs
                // climb again (out.cut).
                if (t > 0.35f) out.r2Buzz = true;
                else if (t < 0.25f) out.r2Buzz = false;
                if (out.r2Buzz && !out.cut) {
                    int amp = 3 + (int)(in.revs * 3.0f + t * 2.0f);
                    int zones[10]; std::fill(zones, zones + 10, amp);
                    ZoneEffect(r, 0x26, zones, (Uint8)(30 + 6 * (int)(in.revs * 8.0f)));
                } else {
                    const int step[10] = {0, 2, 4, 6, 6, 3, 3, 3, 4, 4};
                    ZoneEffect(r, 0x21, step);
                }
            }
        }
        if (inPlay && in.brakeTrigger >= 0 && in.brakeTrigger != in.gasTrigger) {
            // Brake: soft travel, then a firm lever near the end of the pull.
            const int brake[10] = {0, 0, 1, 1, 2, 3, 5, 6, 7, 8};
            ZoneEffect(eff[in.brakeTrigger], 0x21, brake);
        }
        SendDS5Triggers(pad, out, eff[1], eff[0], now);
    } else if (kind == PadKind::DualSense && out.ds5Sent) {
        // Adaptive triggers switched off while playing: release them (sent until the pad has the 'off' effect).
        Uint8 off[11];
        TriggerOff(off);
        if (std::memcmp(off, out.ds5TriggerR, 11) || std::memcmp(off, out.ds5TriggerL, 11))
            SendDS5Triggers(pad, out, off, off, now);
    }
}
void HapticsReset(SDL_Gamepad* pad, PadKind kind, HapticOutput& out) {
    out.landEnv = 0;
    out.bumpEnv[0] = out.bumpEnv[1] = 0;
    if (out.low || out.high) { SDL_RumbleGamepad(pad, 0, 0, 0); out.low = out.high = 0; }
    if (out.trigL || out.trigR) { SDL_RumbleGamepadTriggers(pad, 0, 0, 0); out.trigL = out.trigR = 0; }
    if (kind == PadKind::DualSense && out.ds5Sent) {
        Uint8 off[11];
        TriggerOff(off);
        if (std::memcmp(off, out.ds5TriggerR, 11) || std::memcmp(off, out.ds5TriggerL, 11)) {
            out.lastSend = 0;
            SendDS5Triggers(pad, out, off, off, SDL_GetTicks() + 1000);
        }
    }
}
