// DualShock 4 speaker over Bluetooth: routed game sounds -> 32 kHz SBC -> HID output report 0x15.
//
// Report 0x15 (334 bytes). Layout from DS4AudioStreamer (Alberto Simon, GPL-2.0, https://github.com/asimonf/DS4AudioStreamer;
// layout only, no code taken) and "Playing sound on DualShock4 from a computer" (a1ien_n3t, https://habr.com/ru/articles/302356/):
//   [0]=0x15 [1]=0xC4 (HID+CRC, poll 4) [2]=0xA0 (audio) [3]=valid flags [4]=0x04
//   [6..12] rumble/LED (ignored: we don't set those flag bits, SDL owns them)
//   [21] headphone L vol [22] headphone R vol [23] mic vol [24] speaker vol [25]=0x85
//   [78..79] frame counter LE (+1 per SBC frame) [80]=0x02 speaker  [81..304] 2 SBC frames
//   [330..333] CRC32 LE over 0xA2 + [0..329]
// SBC: 32 kHz, 16 blocks, dual channel, loudness, 8 subbands, bitpool 25 -> 112-byte frames, 4 ms each.
#include "ds4_speaker.h"

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "sbc.h"
}

#include "audio_hook.h"
#include "config.h"
#include "precise_wait.h"
#include "log.h"

namespace {

constexpr int kRate = 32000;
constexpr int kFrameSamples = 128;           // 16 blocks x 8 subbands
constexpr int kFramesPerReport = 2;          // 8 ms per report
constexpr int kReportLen = 334;
constexpr int kFrameBytes = 112;

std::atomic<bool> g_run{false};
std::atomic<unsigned> g_led{0xFFFFFFFFu};   // unknown until the haptics code sets it
HANDLE g_thread = nullptr;

uint32_t g_crcTable[256];
void InitCrc() {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crcTable[i] = c;
    }
}
uint32_t Crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) crc = g_crcTable[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}
void SealReport(uint8_t* r, size_t len) {
    uint8_t a2 = 0xA2;
    uint32_t crc = Crc32(0, &a2, 1);
    crc = Crc32(crc, r, len - 4);
    std::memcpy(r + len - 4, &crc, 4);
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

// Finds a DS4 connected over Bluetooth (BT HID paths carry the 00001124 service GUID).
std::string FindDS4Bluetooth() {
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
        std::string p = Lower(det->DevicePath);
        bool bt = p.find("00001124-0000-1000-8000-00805f9b34fb") != std::string::npos;
        bool sony = p.find("vid&0002054c") != std::string::npos;
        bool ds4 = p.find("pid&05c4") != std::string::npos || p.find("pid&09cc") != std::string::npos;
        if (bt && sony && ds4) found = det->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

class Link {
public:
    bool Open() {
        std::string path = FindDS4Bluetooth();
        if (path.empty()) return false;
        h_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) { h_ = nullptr; Log("speaker: open DS4 failed (%lu)", GetLastError()); return false; }
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps{};
        if (HidD_GetPreparsedData(h_, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
        outLen_ = caps.OutputReportByteLength;
        ev_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        Log("speaker: DS4 (Bluetooth) opened, output report length %u", outLen_);
        if (outLen_ && outLen_ < kReportLen) { Log("speaker: report length too small for audio"); Close(); return false; }
        failures_ = 0;
        return true;
    }
    void Close() {
        if (h_) { CancelIoEx(h_, nullptr); CloseHandle(h_); h_ = nullptr; }
        if (ev_) { CloseHandle(ev_); ev_ = nullptr; }
    }
    bool IsOpen() const { return h_ != nullptr; }

    bool Write(const uint8_t* r, size_t len) {
        std::vector<uint8_t> buf(std::max<size_t>(len, outLen_), 0);
        std::memcpy(buf.data(), r, len);
        OVERLAPPED ov{};
        ov.hEvent = ev_;
        ResetEvent(ev_);
        DWORD n = 0;
        BOOL ok = WriteFile(h_, buf.data(), (DWORD)buf.size(), &n, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ev_, 50) != WAIT_OBJECT_0) { CancelIoEx(h_, &ov); GetOverlappedResult(h_, &ov, &n, TRUE); ok = FALSE; }
            else ok = GetOverlappedResult(h_, &ov, &n, FALSE);
        }
        if (!ok) {
            DWORD e = GetLastError();
            if (failures_++ < 5) Log("speaker: write failed (%lu)", e);
            if (e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_INVALID_HANDLE || failures_ > 200) Close();
            return false;
        }
        failures_ = 0;
        return true;
    }

    // Same report over the HID control channel (SET_REPORT). While audio fills the interrupt channel the
    // DS4 doesn't apply lightbar changes sent there, but it does through this path.
    bool SetReport(const uint8_t* r, size_t len) {
        std::vector<uint8_t> buf(std::max<size_t>(len, outLen_), 0);
        std::memcpy(buf.data(), r, len);
        BOOL ok = HidD_SetOutputReport(h_, buf.data(), (ULONG)buf.size());
        if (!ok && failures_++ < 5) Log("speaker: set report failed (%lu)", GetLastError());
        return ok != FALSE;
    }

private:
    HANDLE h_ = nullptr, ev_ = nullptr;
    USHORT outLen_ = 0;
    int failures_ = 0;
};

constexpr uint8_t kHardwareVolume = 0x40;

void FillControl(uint8_t* r, uint8_t id) {
    r[0] = id;
    r[1] = 0xC4;
    r[2] = 0xA0;
    // Volume fields valid; rumble is left to SDL. The DS4 applies the lightbar bytes of these reports,
    // so carry the current colour (otherwise 125 reports/s would blank what SDL set).
    unsigned led = g_led;
    r[3] = led != 0xFFFFFFFFu ? 0xF2 : 0xF0;
    r[4] = 0x04;
    if (led != 0xFFFFFFFFu) { r[8] = (uint8_t)(led >> 16); r[9] = (uint8_t)(led >> 8); r[10] = (uint8_t)led; }
    // Speaker volume byte: fixed. The pad hardly changes loudness with it (user: Speaker Volume made no
    // difference), and near its top (0x4F) the little speaker distorts; [DualShock4] SpeakerVolume is applied
    // to the sound itself instead (SpeakerThread).
    r[21] = 0x38; r[22] = 0x38; r[23] = 0x00; r[24] = kHardwareVolume;
    r[25] = 0x85;
}

DWORD WINAPI SpeakerThread(void*) {
    timeBeginPeriod(1);
    InitCrc();
    sbc_t sbc{};
    sbc_frame fr{};
    fr.freq = SBC_FREQ_32K; fr.mode = SBC_MODE_DUAL_CHANNEL; fr.bam = SBC_BAM_LOUDNESS;
    fr.nblocks = 16; fr.nsubbands = 8; fr.bitpool = 25;
    unsigned fsz = sbc_get_frame_size(&fr);
    if (fsz != kFrameBytes) Log("speaker: unexpected SBC frame size %u", fsz);
    sbc_reset(&sbc);

    Link link;
    float hp = 0, hpPrev = 0;                  // one-pole high-pass (the speaker can't do bass)
    const float hpA = 0.96f;                   // ~200 Hz at 32 kHz
    uint16_t counter = 0;
    DWORD lastScan = 0, lastArm = 0, lastStats = 0;
    unsigned ledSent = 0xFFFFFFFFu;            // colour last pushed to the pad
    int ledBurst = 0;                          // extra control reports still to send for a colour change
    int reports = 0, active = 0;
    float pcm[kFrameSamples * kFramesPerReport];
    int16_t s16[kFrameSamples * kFramesPerReport];
    uint8_t rep[kReportLen];

    LARGE_INTEGER freq, t0, t;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    long long tick = 0;
    const double period = kFrameSamples * kFramesPerReport / (double)kRate;   // 8 ms

    while (g_run) {
        DWORD now = GetTickCount();
        if (!link.IsOpen()) {
            if (now - lastScan < 3000) { Sleep(50); continue; }
            lastScan = now;
            if (!link.Open()) continue;
            lastArm = 0;
            ledSent = 0xFFFFFFFFu;   // re-send the colour over the control channel after a reconnect
            ledBurst = 0;
            QueryPerformanceCounter(&t0);
            tick = 0;
        }
        // A new lightbar colour goes out at once, repeated 3x 50 ms apart so it isn't lost among the
        // audio reports; otherwise (re)arm audio routing + volume + colour every 2 s.
        if (g_led != ledSent) { ledSent = g_led; ledBurst = 3; lastArm = 0; }
        if (now - lastArm > 2000 || (ledBurst > 0 && now - lastArm >= 50)) {
            uint8_t arm[78] = {};
            FillControl(arm, 0x11);
            SealReport(arm, sizeof arm);
            link.Write(arm, sizeof arm);
            if (ledBurst > 0) { --ledBurst; link.SetReport(arm, sizeof arm); }
            lastArm = now;
        }

        int n = kFrameSamples * kFramesPerReport;
        SpeakerRouting routing{g_cfg.speakerVoice, g_cfg.speakerUI, g_cfg.speakerEngine};   // live (settings menu)
        if (AudioMixSpeaker(pcm, n, routing) > 0) ++active;
        // Speaker Volume (0..79, the menu's 0..100 %) on the sound: squared, so each step is clearly heard
        // (50 % = -12 dB, 10 % = -40 dB). Volume changes ramp over the report to avoid a click.
        static float volGain = -1.0f;
        float volPct = std::clamp(g_cfg.speakerVolume, 0, 79) / 79.0f;
        float volWant = volPct * volPct;
        if (volGain < 0) volGain = volWant;
        float volFrom = volGain;
        volGain = volWant;
        for (int i = 0; i < n; ++i) {
            float x = pcm[i] * g_cfg.speakerGain * (volFrom + (volWant - volFrom) * (i + 1) / n);
            hp = hpA * (hp + x - hpPrev);
            hpPrev = x;
            float y = std::tanh(hp * 1.2f);                 // soft limiter
            s16[i] = (int16_t)std::lround(y * 32000.0f);
        }

        std::memset(rep, 0, sizeof rep);
        FillControl(rep, 0x15);
        rep[78] = (uint8_t)counter; rep[79] = (uint8_t)(counter >> 8);
        rep[80] = 0x02;
        for (int f = 0; f < kFramesPerReport; ++f) {
            const int16_t* p = s16 + f * kFrameSamples;
            sbc_encode(&sbc, p, 1, p, 1, &fr, rep + 81 + f * kFrameBytes, kFrameBytes);
        }
        counter = (uint16_t)(counter + kFramesPerReport);
        SealReport(rep, sizeof rep);
        if (link.Write(rep, sizeof rep)) ++reports;

        if (now - lastStats > 10000) {
            if (lastStats) Log("speaker: %d reports sent, %d with sound", reports, active);
            lastStats = now; reports = active = 0;
        }

        // pace to real time
        ++tick;
        for (;;) {
            QueryPerformanceCounter(&t);
            double el = (double)(t.QuadPart - t0.QuadPart) / freq.QuadPart;
            double due = tick * period;
            if (el >= due) { if (el - due > 0.1) { t0 = t; tick = 0; } break; }
            PreciseWaitUntil(t0.QuadPart + (int64_t)(due * freq.QuadPart));
        }
    }
    link.Close();
    timeEndPeriod(1);
    return 0;
}

}  // namespace

void SpeakerSetLightbar(unsigned rgb) { g_led = rgb & 0xFFFFFF; }

void SpeakerStart() {
    if (!g_cfg.speakerEnable || g_run.exchange(true)) return;
    g_thread = CreateThread(nullptr, 0, &SpeakerThread, nullptr, 0, nullptr);
    if (g_thread) SetThreadPriority(g_thread, THREAD_PRIORITY_TIME_CRITICAL);
    Log("speaker: started (voice %.1f, ui %.1f, engine %.1f, volume %d)", g_cfg.speakerVoice, g_cfg.speakerUI,
        g_cfg.speakerEngine, g_cfg.speakerVolume);
}

void SpeakerStop() {
    if (!g_run.exchange(false)) return;
    if (g_thread) { WaitForSingleObject(g_thread, 1000); CloseHandle(g_thread); g_thread = nullptr; }
}
