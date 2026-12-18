// Loads BetterMTX.asi into a 32-bit process that imports DirectInput8Create like MTX.exe,
// then exercises enumeration, the virtual device, its data format and a constant-force effect.
#include <windows.h>
#include <dinput.h>

#include <cstdio>

static BOOL CALLBACK OnDevice(LPCDIDEVICEINSTANCEA d, LPVOID ref) {
    std::printf("  device: type=%#04x  %s\n", GET_DIDEVICE_TYPE(d->dwDevType), d->tszInstanceName);
    GUID* out = (GUID*)ref;
    if (GET_DIDEVICE_TYPE(d->dwDevType) == DI8DEVTYPE_GAMEPAD && IsEqualGUID(*out, GUID_NULL)) *out = d->guidInstance;
    return DIENUM_CONTINUE;
}

int main(int argc, char** argv) {
    int seconds = argc > 2 ? atoi(argv[2]) : 3;
    if (!LoadLibraryA(argv[1])) { std::printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    IDirectInput8A* di = nullptr;
    HRESULT hr = DirectInput8Create(GetModuleHandleA(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, (void**)&di, nullptr);
    std::printf("DirectInput8Create hr=%#lx\n", hr);
    Sleep(1500);   // let SDL discover controllers
    GUID pad{};
    di->EnumDevices(DI8DEVCLASS_ALL, OnDevice, &pad, DIEDFL_ATTACHEDONLY);
    IDirectInputDevice8A* dev = nullptr;
    hr = di->CreateDevice(pad, &dev, nullptr);
    std::printf("CreateDevice hr=%#lx\n", hr);
    if (FAILED(hr)) return 1;
    dev->SetDataFormat(&c_dfDIJoystick2);
    DIPROPRANGE r{{sizeof r, sizeof(DIPROPHEADER), 0, DIPH_DEVICE}, -1000, 1000};
    dev->SetProperty(DIPROP_RANGE, &r.diph);
    DWORD axes[2] = {DIJOFS_X, DIJOFS_Y};
    LONG dir[2] = {0, 0};
    DICONSTANTFORCE cf{6000};
    DIEFFECT e{sizeof e, DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS, 300000, 0, 10000, DIEB_NOTRIGGER, 0, 2, axes, dir, nullptr,
               sizeof cf, &cf, 0};
    IDirectInputEffect* fx = nullptr;
    dev->CreateEffect(GUID_ConstantForce, &e, &fx, nullptr);
    fx->Start(1, 0);   // 0.3 s pulse on the active controller
    DIJOYSTATE2 s{}, prev{};
    for (int i = 0; i < seconds * 50; ++i) {
        dev->GetDeviceState(sizeof s, &s);
        if (i == 0 || memcmp(s.rgbButtons, prev.rgbButtons, 32) || s.rgdwPOV[0] != prev.rgdwPOV[0] ||
            labs(s.lX - prev.lX) > 200 || labs(s.lY - prev.lY) > 200 || labs(s.lZ - prev.lZ) > 200 || labs(s.lRz - prev.lRz) > 200) {
            std::printf("  X=%5ld Y=%5ld Z=%5ld Rx=%5ld Ry=%5ld Rz=%5ld POV=%ld btn=", s.lX, s.lY, s.lZ, s.lRx, s.lRy, s.lRz, (long)s.rgdwPOV[0]);
            for (int b = 0; b < 18; ++b) std::putchar(s.rgbButtons[b] ? '1' : '.');
            std::putchar('\n');
            prev = s;
        }
        Sleep(20);
    }
    fx->Release();
    dev->Release();
    di->Release();
    std::printf("done\n");
    return 0;
}
