// DualSense HD haptics over Bluetooth: HID output report 0x32 carries 64 bytes of signed 8-bit stereo samples
// at 3 kHz (32 frames, 10.67 ms) for the two grip actuators (voice coils). Layout from SAxense (egormanga,
// MPL-2.0; layout only, no code taken):
//   [0]=0x32 [1]=seq<<4
//   [2]=0x91 [3]=7 [4..10]=FE 00 00 00 00 FF <counter, +1 per report>
//   [11]=0x92 [12]=0x40 [13..76]=samples (L, R interleaved)
//   [138..141] CRC32 LE over 0xA2 + [0..137]    (142 bytes)
// The waveform is made here from what haptics.cpp feeds in: engine firing (pitch and rate follow the revs),
// ground texture (rear wheel right grip, front wheel + brake left grip), landings and the game's own rumble.
// While this runs, haptics.cpp leaves the DualSense's classic rumble off (the actuators would get both).
//
// Speaker: report 0x36 every 10.67 ms with the speaker state, one Opus frame and the haptics block (see Speaker
// and HapticsThread); silence: haptics-only 0x32. Layout and the 45 kHz playback rate from daidr/dualsense-tester
// (Xuezhou Dai, MIT; layout only, no code taken). Confirmed gap-free by the user 2026-12-19.
#include "ds5_haptics.h"

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <opus.h>

#include "audio_hook.h"
#include "config.h"
#include "precise_wait.h"
#include "log.h"

namespace {

constexpr int kRate = 3000, kFrames = 32, kReportLen = 142, kBigLen = 398, kOpusBytes = 200;
constexpr float kPi2 = 6.2831853f;

std::atomic<bool> g_run{false};
std::atomic<ULONGLONG> g_lastOk{0};
HANDLE g_thread = nullptr;
std::mutex g_feedLock;
Ds5HapticFeed g_feed;

uint32_t g_crc[256];
void InitCrc() {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc[i] = c;
    }
}
uint32_t Crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) crc = g_crc[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// A DualSense (or Edge) connected over Bluetooth (BT HID paths carry the 00001124 service GUID).
std::string FindDualSenseBluetooth() {
    GUID hid;
    HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsA(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return {};
    std::string found;
    SP_DEVICE_INTERFACE_DATA ifd{sizeof ifd};
    for (DWORD i = 0; found.empty() && SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &ifd); ++i) {
        char buf[1024];
        auto* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_A*)buf;
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!SetupDiGetDeviceInterfaceDetailA(set, &ifd, det, sizeof buf, nullptr, nullptr)) continue;
        std::string p = det->DevicePath;
        std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        bool bt = p.find("00001124-0000-1000-8000-00805f9b34fb") != std::string::npos;
        bool ds5 = p.find("vid&0002054c_pid&0ce6") != std::string::npos || p.find("vid&0002054c_pid&0df2") != std::string::npos;
        if (bt && ds5) found = det->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

struct Link {
    HANDLE h = nullptr, ev = nullptr;
    USHORT outLen = 0;
    int failures = 0;
    std::vector<uint8_t> buf;

    bool Open() {
        std::string path = FindDualSenseBluetooth();
        if (path.empty()) return false;
        h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) { h = nullptr; Log("hd haptics: open DualSense failed (%lu)", GetLastError()); return false; }
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps{};
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
        outLen = caps.OutputReportByteLength;
        Log("hd haptics: DualSense (Bluetooth) opened, output report length %u", outLen);
        if (outLen && outLen < kReportLen) { Log("hd haptics: report length too small"); Close(); return false; }
        ev = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        buf.assign(std::max<size_t>(kBigLen, outLen), 0);
        failures = 0;
        return true;
    }
    void Close() {
        if (h) { CancelIoEx(h, nullptr); CloseHandle(h); h = nullptr; }
        if (ev) { CloseHandle(ev); ev = nullptr; }
    }
    bool Write(const uint8_t* r, size_t len) {
        std::fill(buf.begin(), buf.end(), (uint8_t)0);
        std::memcpy(buf.data(), r, len);
        OVERLAPPED ov{};
        ov.hEvent = ev;
        ResetEvent(ev);
        DWORD n = 0;
        BOOL ok = WriteFile(h, buf.data(), (DWORD)buf.size(), &n, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ev, 50) != WAIT_OBJECT_0) { CancelIoEx(h, &ov); GetOverlappedResult(h, &ov, &n, TRUE); ok = FALSE; }
            else ok = GetOverlappedResult(h, &ov, &n, FALSE);
        }
        if (!ok) {
            DWORD e = GetLastError();
            if (failures++ < 5) Log("hd haptics: write failed (%lu)", e);
            if (e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_INVALID_HANDLE || failures > 200) Close();
            return false;
        }
        failures = 0;
        return true;
    }
};

// Waveform state (haptics thread only).
struct Synth {
    Ds5HapticFeed p;            // smoothed parameters
    float fire = 0, carrier = 0, lowPh = 0, impPh[2] = {}, motPh[2] = {}, barPh = 0, beat = 1;
    float lpR = 0, lpL = 0, hpL = 0, hpLprev = 0;
    unsigned rng = 0x2545F491u;
    float Noise() { rng = rng * 1664525u + 1013904223u; return ((rng >> 8) & 0xFFFF) / 32767.5f - 1.0f; }

    void Render(const Ds5HapticFeed& want, int8_t* out) {
        const float dt = 1.0f / kRate, k = std::clamp(g_cfg.ds5HapticStrength, 0.0f, 2.0f);
        for (int i = 0; i < kFrames; ++i) {
            auto glide = [](float& v, float w) { v += (w - v) * 0.02f; };   // ~15 ms, no clicks
            glide(p.engine, want.engine); glide(p.revs, want.revs); glide(p.gasTex, want.gasTex);
            glide(p.brakeTex, want.brakeTex); glide(p.impactBig, want.impactBig); glide(p.impactSmall, want.impactSmall);
            glide(p.gripLight, want.gripLight); glide(p.gripHeavy, want.gripHeavy); glide(p.speed, want.speed);
            p.thump = std::max(p.thump * 0.995f, want.thump);   // keeps the attack, decays ~70 ms
            // Engine: a single-cylinder beat (12..55 Hz with the revs), each beat a decaying burst at a pitch
            // that rises with the revs (70..190 Hz), slightly different every beat.
            fire += (12.0f + 43.0f * p.revs) * dt;
            if (fire >= 1) { fire -= 1; beat = 0.8f + 0.4f * (Noise() * 0.5f + 0.5f); }
            carrier += (70.0f + 120.0f * p.revs) * dt; carrier -= std::floor(carrier);
            float eng = p.engine * beat * std::sin(kPi2 * carrier) * (0.35f + 0.65f * std::exp(-fire * 5.0f));
            // Ground: rumbly noise (low-passed ~250 Hz) per wheel; brake side a bit grittier.
            float n1 = Noise(), n2 = Noise();
            lpR += (n1 - lpR) * 0.40f;
            lpL += (n2 - lpL) * 0.55f;
            // Landings / bumps: 45 Hz thud. Game rumble: heavy 55 Hz, light 160 Hz.
            lowPh += 45.0f * dt; lowPh -= std::floor(lowPh);
            impPh[0] += 55.0f * dt; impPh[0] -= std::floor(impPh[0]);
            impPh[1] += 160.0f * dt; impPh[1] -= std::floor(impPh[1]);
            float both = p.thump * std::sin(kPi2 * lowPh) + p.impactBig * std::sin(kPi2 * impPh[0]) +
                         0.6f * p.impactSmall * std::sin(kPi2 * impPh[1]);
            // Grip rumble as the classic motors would play it (heavy ~50 Hz, light ~150 Hz, a little uneven), and
            // the handlebar of a moving bike: a fine shake that rises in strength and pitch with the speed.
            motPh[0] += 50.0f * dt; motPh[0] -= std::floor(motPh[0]);
            motPh[1] += 150.0f * dt; motPh[1] -= std::floor(motPh[1]);
            barPh += (80.0f + 70.0f * p.speed) * dt; barPh -= std::floor(barPh);
            // 2.5 / 2 times what they were (user 2026-12-21: "for the dualsense, its the same as the xbox, the hd rumble and
            // triggers are just doing the heavy lifting"): the voice coils move far less than a DualShock 4's motors at
            // the same level, so the body shake got lost under the engine and the ground texture
            float grip = 2.5f * p.gripHeavy * std::sin(kPi2 * motPh[0]) * (0.85f + 0.15f * lpR) +
                         2.0f * p.gripLight * std::sin(kPi2 * motPh[1]);
            float bar = p.speed * (0.18f * std::sin(kPi2 * barPh) + 0.12f * lpL);
            both += grip + bar;
            float r = (0.9f * eng + 1.4f * p.gasTex * lpR + both) * k;
            float l = (0.6f * eng + 1.4f * p.brakeTex * lpL + both) * k;
            out[i * 2] = (int8_t)std::lround(std::tanh(l) * 127.0f);
            out[i * 2 + 1] = (int8_t)std::lround(std::tanh(r) * 127.0f);
        }
    }
};

// DualSense speaker: the routed game sounds (as the DualShock 4 speaker gets them), 32 kHz mono -> one Opus frame
// per report. The pad plays its speaker at about 45 kHz (daidr/dualsense-tester), so a 480-sample frame lasts
// 10.67 ms, the same as one haptics block: each report carries 341.3 ms/32 of game sound, stretched to 480
// samples. Sent every 10 ms (as 48 kHz) the pad got 7 % too much and its buffer kept overflowing: a gap every
// ~0.4 s (user tests 2026-12-19). Volume as for the DualShock 4 ([DualShock4] SpeakerVolume and routing), on the
// sound; the pad's own speaker volume is set to its top (0x64) in every report.
struct Speaker {
    OpusEncoder* enc = nullptr;
    uint8_t frame[kOpusBytes];
    float pcm[400];
    double srcAcc = 0;                      // fractional 32 kHz samples owed to the next frame
    float hp = 0, hpPrev = 0, volGain = -1;
    DWORD lastSound = 0;
    int rate = -1;

    bool Ready() const { return enc != nullptr; }
    void Init() {
        int err = 0;
        enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
        if (!enc || err != OPUS_OK) { Log("ds5 speaker: Opus encoder failed (%d)", err); enc = nullptr; return; }
        opus_encoder_ctl(enc, OPUS_SET_VBR(0));
        opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
        Log("ds5 speaker: ready (Opus, %d bytes per frame)", kOpusBytes);
    }
    ~Speaker() { if (enc) opus_encoder_destroy(enc); }

    // One frame (10.67 ms of sound), or nullptr when nothing has played for 0.3 s (then only haptics are sent).
    const uint8_t* Frame() {
        if (!enc) return nullptr;
        srcAcc += 32000.0 * kFrames / kRate;   // 341.33
        int n = (int)srcAcc;
        srcAcc -= n;
        SpeakerRouting routing{g_cfg.speakerVoice, g_cfg.speakerUI, g_cfg.speakerEngine};   // live (settings menu)
        int playing = AudioMixSpeaker(pcm, n, routing);
        DWORD now = GetTickCount();
        if (playing > 0) lastSound = now;
        if (!lastSound || now - lastSound > 300) { hp = hpPrev = 0; return nullptr; }
        float volPct = std::clamp(g_cfg.speakerVolume, 0, 79) / 79.0f, volWant = volPct * volPct;
        // The DualSense speaker is quieter than the DualShock 4's at the same level: its preamp (SpeakerPreGain, 4)
        // makes up for it; extra gain here distorted with it (user 2026-12-19). [DualSense] SpeakerBoost (hidden).
        const float boost = std::clamp(g_cfg.ds5SpeakerBoost, 0.0f, 8.0f);
        if (volGain < 0) volGain = volWant;
        float volFrom = volGain;
        volGain = volWant;
        int16_t s16[960];
        for (int j = 0; j < 480; ++j) {
            float pos = j * ((float)n / 480.0f);
            int i = (int)pos;
            float fr = pos - i, s0 = pcm[i], s1 = pcm[std::min(i + 1, n - 1)];
            float x = (s0 + (s1 - s0) * fr) * g_cfg.speakerGain * boost * (volFrom + (volWant - volFrom) * (j + 1) / 480.0f);
            hp = 0.972f * (hp + x - hpPrev);   // ~200 Hz high-pass: the little speaker can't do bass
            hpPrev = x;
            int16_t v = (int16_t)std::lround(std::tanh(hp * 1.2f) * 32000.0f);
            s16[j * 2] = s16[j * 2 + 1] = v;
        }
        int kbps = std::clamp(g_cfg.ds5SpeakerKbps, 32, 160);   // [DualSense] SpeakerKbps (the frame holds 200 bytes)
        if (kbps != rate) { opus_encoder_ctl(enc, OPUS_SET_BITRATE(kbps * 1000)); rate = kbps; }
        int len = opus_encode(enc, s16, 480, frame, kOpusBytes);
        if (len < 0) {
            static int warned = 0;
            if (warned++ < 3) Log("ds5 speaker: Opus encode failed (%d)", len);
            return nullptr;
        }
        // The report holds exactly 200 bytes. A shorter frame is padded the Opus way (inside the packet): zeros after
        // it would be read as part of the frame (Opus reads from both ends).
        if (len < kOpusBytes && opus_packet_pad(frame, len, kOpusBytes) != OPUS_OK) std::memset(frame + len, 0, kOpusBytes - len);
        return frame;
    }
};

DWORD WINAPI HapticsThread(void*) {
    timeBeginPeriod(1);
    InitCrc();
    Link link;
    Synth syn;
    Speaker spk;
    uint8_t rep[kBigLen];
    int8_t hap[64];
    uint8_t seq = 0, counter = 0;
    DWORD lastScan = 0, lastStats = 0;
    int sent = 0, busy = 0, withSound = 0;
    LARGE_INTEGER freq, t0, t;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    long long tick = 0;
    const double period = (double)kFrames / kRate;   // 10.67 ms: one haptics block, one speaker frame

    auto send = [&](size_t len) {
        uint8_t a2 = 0xA2;
        uint32_t crc = Crc32(Crc32(0, &a2, 1), rep, len - 4);
        std::memcpy(rep + len - 4, &crc, 4);
        if (link.Write(rep, len)) { ++sent; if (g_cfg.ds5HdHaptics) g_lastOk = GetTickCount64(); }
    };

    while (g_run) {
        DWORD now = GetTickCount();
        if (!link.h) {
            g_lastOk = 0;
            if (now - lastScan < 3000) { Sleep(50); continue; }
            lastScan = now;
            if (!link.Open()) continue;
            if (g_cfg.speakerEnable && !spk.Ready() && link.outLen >= kBigLen) spk.Init();
            QueryPerformanceCounter(&t0);
            tick = 0;
        }
        const bool haptics = g_cfg.ds5HdHaptics;
        std::memset(hap, 0, sizeof hap);
        if (haptics) {
            Ds5HapticFeed want;
            { std::lock_guard<std::mutex> lk(g_feedLock); want = g_feed; }
            syn.Render(want, hap);
            for (int8_t s : hap) if (s) { ++busy; break; }
        }
        const uint8_t* opus = g_cfg.speakerEnable && spk.Ready() ? spk.Frame() : nullptr;

        if (opus) {
            // Report 0x36 (398 bytes), layout as daidr/dualsense-tester (MIT):
            //   [2] 0x90 0x3F + 63 bytes of state: [4] 0xA0 (audio control + speaker volume allowed), [9] speaker
            //       volume 0x64, [11] 0x09 (audio control), [41] speaker preamp
            //   [67] 0x91 0x07: FE 40 40 40 40 40 <counter>
            //   [76] 0x93 0xC8 (speaker, 200 bytes) + Opus frame   [278] 0x92 0x40 + haptics   CRC in the last 4
            std::memset(rep, 0, kBigLen);
            rep[0] = 0x36;
            rep[1] = (uint8_t)(seq << 4); seq = (seq + 1) & 15;
            rep[2] = 0x90; rep[3] = 0x3F;
            rep[4] = 0xA0; rep[9] = 0x64; rep[11] = 0x09;
            // Speaker preamp (AudioControl2 bits 0-2, allowed by flags1 bit 7; DualSense SetStateData byte 37).
            if (g_cfg.ds5SpeakerPreGain > 0) { rep[5] |= 0x80; rep[41] = (uint8_t)std::min(g_cfg.ds5SpeakerPreGain, 7); }
            rep[67] = 0x91; rep[68] = 0x07; rep[69] = 0xFE;
            std::memset(rep + 70, 0x40, 5);
            rep[75] = counter++;
            rep[76] = 0x93; rep[77] = kOpusBytes;
            std::memcpy(rep + 78, opus, kOpusBytes);
            rep[278] = 0x92; rep[279] = 0x40;
            std::memcpy(rep + 280, hap, 64);
            send(kBigLen);
            ++withSound;
        } else if (haptics) {
            // Haptics alone: report 0x32 (142 bytes), SAxense layout:
            //   [2] 0x91 0x07: FE 00 00 00 00 FF <counter>   [11] 0x92 0x40 + haptics   CRC in the last 4
            std::memset(rep, 0, kReportLen);
            rep[0] = 0x32;
            rep[1] = (uint8_t)(seq << 4); seq = (seq + 1) & 15;
            rep[2] = 0x91; rep[3] = 7;
            rep[4] = 0xFE; rep[9] = 0xFF; rep[10] = counter++;
            rep[11] = 0x92; rep[12] = 0x40;
            std::memcpy(rep + 13, hap, 64);
            send(kReportLen);
        }

        if (now - lastStats > 10000) {
            if (lastStats && sent) Log("ds5: %d reports sent, %d with a haptics waveform, %d with sound", sent, busy, withSound);
            lastStats = now; sent = busy = withSound = 0;
        }
        ++tick;
        for (;;) {
            QueryPerformanceCounter(&t);
            double el = (double)(t.QuadPart - t0.QuadPart) / freq.QuadPart, due = tick * period;
            if (el >= due) { if (el - due > 0.1) { t0 = t; tick = 0; } break; }
            PreciseWaitUntil(t0.QuadPart + (int64_t)(due * freq.QuadPart));
        }
    }
    if (sent) Log("ds5 (last %u ms): %d reports sent, %d with a haptics waveform, %d with sound", GetTickCount() - lastStats, sent, busy, withSound);
    link.Close();
    g_lastOk = 0;
    timeEndPeriod(1);
    return 0;
}

}  // namespace
void Ds5HapticsFeed(const Ds5HapticFeed& f) { std::lock_guard<std::mutex> lk(g_feedLock); g_feed = f; }

bool Ds5HapticsLive() {
    ULONGLONG ok = g_lastOk;
    return ok && GetTickCount64() - ok < 1000;
}

void Ds5HapticsStart() {
    if ((!g_cfg.ds5HdHaptics && !g_cfg.speakerEnable) || g_run.exchange(true)) return;
    g_thread = CreateThread(nullptr, 0, &HapticsThread, nullptr, 0, nullptr);
    if (g_thread) SetThreadPriority(g_thread, THREAD_PRIORITY_TIME_CRITICAL);
    Log("hd haptics: started (strength %.2f)", g_cfg.ds5HapticStrength);
}

void Ds5HapticsStop() {
    if (!g_run.exchange(false)) return;
    if (g_thread) { WaitForSingleObject(g_thread, 1000); CloseHandle(g_thread); g_thread = nullptr; }
}
