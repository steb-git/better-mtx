// Lightbar diagnostic for a Bluetooth DS4: 2 s RED (Linux hid-sony style 0x11), 2 s BLUE (Better MTX style 0x11).
#include <windows.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

static uint32_t Crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) { crc ^= *p++; for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1))); }
    return ~crc;
}
static void Seal(uint8_t* r, size_t len) {
    uint8_t a2 = 0xA2;
    uint32_t c = Crc32(Crc32(0, &a2, 1), r, len - 4);
    std::memcpy(r + len - 4, &c, 4);
}

static std::string FindDS4() {
    GUID hid; HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsA(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    std::string found;
    SP_DEVICE_INTERFACE_DATA ifd{sizeof ifd};
    for (DWORD i = 0; found.empty() && SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &ifd); ++i) {
        char buf[1024]; auto* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_A*)buf; det->cbSize = sizeof *det;
        if (!SetupDiGetDeviceInterfaceDetailA(set, &ifd, det, sizeof buf, nullptr, nullptr)) continue;
        std::string p = det->DevicePath;
        std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (p.find("00001124-0000-1000-8000-00805f9b34fb") != std::string::npos && p.find("vid&0002054c") != std::string::npos &&
            (p.find("pid&05c4") != std::string::npos || p.find("pid&09cc") != std::string::npos)) found = det->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

static HANDLE h;
static USHORT outLen;
static bool Send(const char* what, uint8_t b1, uint8_t b2, uint8_t flags, uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> rep(std::max<size_t>(78, outLen), 0);
    rep[0] = 0x11; rep[1] = b1; rep[2] = b2; rep[3] = flags; rep[4] = 0x04;
    rep[8] = r; rep[9] = g; rep[10] = b;
    Seal(rep.data(), 78);
    DWORD n = 0;
    BOOL ok = WriteFile(h, rep.data(), (DWORD)rep.size(), &n, nullptr);
    DWORD e = ok ? 0 : GetLastError();
    BOOL ok2 = HidD_SetOutputReport(h, rep.data(), (ULONG)rep.size());
    std::printf("%-34s WriteFile %s (%lu), SetOutputReport %s (%lu)\n", what, ok ? "ok" : "FAILED", e, ok2 ? "ok" : "FAILED",
                ok2 ? 0 : GetLastError());
    return ok || ok2;
}

int main() {
    std::string path = FindDS4();
    if (path.empty()) { std::puts("no Bluetooth DS4 found"); return 1; }
    h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { std::printf("open failed %lu\n", GetLastError()); return 1; }
    PHIDP_PREPARSED_DATA pp; HIDP_CAPS caps{};
    if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
    outLen = caps.OutputReportByteLength;
    std::printf("output report length %u\n", outLen);
    for (int i = 0; i < 4; ++i) { Send(i ? "  repeat" : "RED  (C0 00 07, Linux style)", 0xC0, 0x00, 0x07, 255, 0, 0); Sleep(500); }
    for (int i = 0; i < 4; ++i) { Send(i ? "  repeat" : "BLUE (C4 A0 F2, Better MTX style)", 0xC4, 0xA0, 0xF2, 0, 0, 255); Sleep(500); }
    CloseHandle(h);
    return 0;
}
