// DirectInput 8 (ANSI) wrapper: real keyboard/mouse pass through, physical game controllers are
// hidden, and one virtual gamepad per player is served from SDL3 state.
#include "dinput_wrap.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "log.h"
#include "names.h"
#include "pads.h"
#include "patches.h"

// Real keyboard and mouse devices: the game asks for exclusive access (DISCL_EXCLUSIVE). For a mouse that makes
// Windows stop sending ordinary mouse input while the game is in front: in a window no pointer, no click on the
// title bar, no click on any other program (user 2026-12-19). The game never reads the mouse and Better MTX hides
// the pointer itself where it should be hidden, so the mouse is always shared (DISCL_NONEXCLUSIVE); so is the keyboard
// (exclusive keyboard input also stops ordinary key messages; the game reads it through DirectInput either way). Patched in the devices' shared vtable
// (IDirectInputDevice8A::SetCooperativeLevel, slot 13); the device type comes from GetCapabilities (slot 3).
using SetCoop_t = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, HWND, DWORD);
static SetCoop_t g_realSetCoop = nullptr;
static HRESULT STDMETHODCALLTYPE SetCoopHook(IDirectInputDevice8A* dev, HWND w, DWORD flags) {
    DIDEVCAPS caps{sizeof caps};
    const DWORD type = SUCCEEDED(dev->GetCapabilities(&caps)) ? GET_DIDEVICE_TYPE(caps.dwDevType) : 0;
    const bool mouse = type == DI8DEVTYPE_MOUSE, keyboard = type == DI8DEVTYPE_KEYBOARD;
    DWORD want = flags;
    if ((mouse || keyboard) && (flags & DISCL_EXCLUSIVE)) want = (flags & ~(DWORD)DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
    Log("DirectInput %s: cooperative level 0x%lX%s", mouse ? "mouse" : keyboard ? "keyboard" : "device", flags,
        want != flags ? ", made shared" : "");
    return g_realSetCoop(dev, w, want);
}
static void HookRealDevice(IDirectInputDevice8A* dev) {
    if (!dev || g_realSetCoop) return;
    void** vt = *(void***)dev;
    DWORD old;
    if (!VirtualProtect(&vt[13], sizeof(void*), PAGE_READWRITE, &old)) return;
    g_realSetCoop = (SetCoop_t)vt[13];
    vt[13] = (void*)&SetCoopHook;
    VirtualProtect(&vt[13], sizeof(void*), old, &old);
}
static DirectInput8Create_t g_real = nullptr;
void DInputSetReal(DirectInput8Create_t real) { g_real = real; }

static const GUID kPadGuids[kMaxPlayers] = {
    {0x4D545845, 0x5041, 0x4431, {0x80, 0x01, 0x4D, 0x54, 0x58, 0x45, 0x00, 0x01}},
    {0x4D545845, 0x5041, 0x4431, {0x80, 0x01, 0x4D, 0x54, 0x58, 0x45, 0x00, 0x02}},
};
// Product GUID in DirectInput's PIDVID form, with a made-up VID/PID.
static const GUID kProductGuid = {0x4D450ACE, 0x0000, 0x0000, {0x00, 0x00, 0x50, 0x49, 0x44, 0x56, 0x49, 0x44}};
const GUID& VirtualPadGuid(int p) { return kPadGuids[p]; }

static int PlayerForGuid(REFGUID g) {
    for (int p = 0; p < kMaxPlayers; ++p)
        if (IsEqualGUID(g, kPadGuids[p])) return p;
    return -1;
}

static bool IsGameController(DWORD devType) {
    BYTE t = GET_DIDEVICE_TYPE(devType);
    return t >= DI8DEVTYPE_JOYSTICK && t <= DI8DEVTYPE_SUPPLEMENTAL;
}

// ---------------------------------------------------------------------------------------------
// Effect: the game creates one GUID_ConstantForce effect per pad.
class VirtualEffect final : public IDirectInputEffect {
public:
    VirtualEffect(int player, REFGUID type) : player_(player), type_(type) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IDirectInputEffect)) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs_;
        if (!r) { PadsSetGameRumble(player_, 0, 0); delete this; }
        return r;
    }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetEffectGuid(LPGUID g) override { *g = type_; return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetParameters(LPDIEFFECT e, DWORD) override {
        if (e) { e->dwDuration = duration_; e->dwGain = gain_; }
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetParameters(LPCDIEFFECT e, DWORD flags) override {
        if (!e) return DIERR_INVALIDPARAM;
        if (flags & DIEP_DURATION) duration_ = e->dwDuration;
        if (flags & DIEP_GAIN) gain_ = std::min<DWORD>(e->dwGain, DI_FFNOMINALMAX);
        if ((flags & DIEP_TYPESPECIFICPARAMS) && e->lpvTypeSpecificParams) {
            if (e->cbTypeSpecificParams >= sizeof(DICONSTANTFORCE))
                magnitude_ = std::labs(((const DICONSTANTFORCE*)e->lpvTypeSpecificParams)->lMagnitude);
        }
        // MTX puts the two motor levels in the cartesian direction (scaled by the axes' force
        // resolution, which we report as 10000): dir[0] = actuator 0 (light), dir[1] = actuator 1 (heavy).
        if ((flags & DIEP_DIRECTION) && e->rglDirection && e->cAxes >= 2) {
            dir_[0] = std::labs(e->rglDirection[0]);
            dir_[1] = std::labs(e->rglDirection[1]);
            hasDir_ = true;
        }
        if (logCount_ < 60 && (magnitude_ || logCount_ < 5)) {
            ++logCount_;
            Log("P%d effect flags=%#lx mag=%ld dir=(%ld,%ld) gain=%lu", player_ + 1, flags, magnitude_, dir_[0], dir_[1], gain_);
        }
        if (flags & DIEP_START) Start(1, 0);
        else Push();
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Start(DWORD, DWORD) override {
        running_ = true; startTick_ = GetTickCount(); Push(); return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override { running_ = false; Push(); return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetEffectStatus(LPDWORD s) override {
        *s = Active() ? DIEGES_PLAYING : 0; return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Download() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Unload() override { return Stop(); }
    HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { return DIERR_UNSUPPORTED; }

    // Called from the device's poll path so finite-duration effects expire.
    void Tick() { if (running_ && !Active()) { running_ = false; Push(); } }

private:
    bool Active() const {
        if (!running_) return false;
        if (duration_ == INFINITE) return true;
        return (GetTickCount() - startTick_) * 1000ull < duration_;
    }
    void Push() {
        if (!Active() || !magnitude_) { PadsSetGameRumble(player_, 0, 0); return; }
        float gain = gain_ / 10000.0f;
        if (hasDir_) {
            PadsSetGameRumble(player_, dir_[1] / 10000.0f * gain, dir_[0] / 10000.0f * gain);
        } else {
            float s = magnitude_ / 10000.0f * gain;
            PadsSetGameRumble(player_, s, s * 0.6f);
        }
    }

    std::atomic<ULONG> refs_{1};
    int player_;
    GUID type_;
    LONG magnitude_ = 0;
    LONG dir_[2] = {};
    bool hasDir_ = false;
    DWORD gain_ = DI_FFNOMINALMAX, duration_ = INFINITE, startTick_ = 0;
    bool running_ = false;
    int logCount_ = 0;
};

// ---------------------------------------------------------------------------------------------
struct AxisDef { const GUID* type; DWORD ofs; const char* name; };
static const AxisDef kAxes[] = {
    {&GUID_XAxis, DIJOFS_X, "Left X"},  {&GUID_YAxis, DIJOFS_Y, "Left Y"},  {&GUID_ZAxis, DIJOFS_Z, "LT"},
    {&GUID_RxAxis, DIJOFS_RX, "Right X"}, {&GUID_RyAxis, DIJOFS_RY, "Right Y"}, {&GUID_RzAxis, DIJOFS_RZ, "RT"},
};
constexpr int kNumAxes = 6;

class VirtualDevice final : public IDirectInputDevice8A {
public:
    explicit VirtualDevice(int player) : player_(player) {
        for (auto& r : range_) { r[0] = 0; r[1] = 65535; }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IDirectInputDevice8A)) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs_;
        if (!r) { if (effect_) effect_->Release(); delete this; }
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS c) override {
        if (!c) return DIERR_INVALIDPARAM;
        DWORD size = c->dwSize;
        std::memset(c, 0, size);
        c->dwSize = size;
        c->dwFlags = DIDC_ATTACHED | DIDC_FORCEFEEDBACK;
        c->dwDevType = DevType();
        c->dwAxes = kNumAxes;
        c->dwButtons = VBTN_COUNT;
        c->dwPOVs = 1;
        return DI_OK;
    }

    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA cb, LPVOID ref, DWORD flags) override {
        auto emit = [&](const GUID& type, DWORD ofs, DWORD dwType, DWORD objFlags, const char* name) {
            DIDEVICEOBJECTINSTANCEA o{};
            o.dwSize = sizeof o;
            o.guidType = type;
            o.dwOfs = ofs;
            o.dwType = dwType;
            o.dwFlags = objFlags;
            if (objFlags & DIDOI_FFACTUATOR) {
                // MTX multiplies every vibration request by this resolution; 0 silences the game's rumble.
                o.dwFFMaxForce = DI_FFNOMINALMAX;
                o.dwFFForceResolution = DI_FFNOMINALMAX;
            }
            std::snprintf(o.tszName, sizeof o.tszName, "%s", name);
            return cb(&o, ref) == DIENUM_CONTINUE;
        };
        bool all = flags == DIDFT_ALL;
        if (all || (flags & DIDFT_AXIS)) {
            for (int i = 0; i < kNumAxes; ++i) {
                bool ff = i < 2;   // left stick axes carry the game's 2-axis constant force
                if ((flags & DIDFT_FFACTUATOR) && !ff) continue;
                if (!emit(*kAxes[i].type, kAxes[i].ofs,
                          DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(i) | (ff ? DIDFT_FFACTUATOR : 0),
                          ff ? DIDOI_FFACTUATOR : 0, kAxes[i].name))
                    return DI_OK;
            }
        }
        if (all || (flags & DIDFT_BUTTON)) {
            for (int b = 0; b < VBTN_COUNT; ++b)
                if (!emit(GUID_Button, DIJOFS_BUTTON(b), DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(b), 0, VirtualButtonName(b)))
                    return DI_OK;
        }
        if (all || (flags & DIDFT_POV))
            emit(GUID_POV, DIJOFS_POV(0), DIDFT_POV | DIDFT_MAKEINSTANCE(0), 0, "D-pad");
        return DI_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID prop, LPDIPROPHEADER h) override {
        if (&prop == &DIPROP_RANGE) {
            int a = AxisFor(h);
            auto* r = (LPDIPROPRANGE)h;
            r->lMin = range_[a < 0 ? 0 : a][0]; r->lMax = range_[a < 0 ? 0 : a][1];
            return DI_OK;
        }
        if (&prop == &DIPROP_FFGAIN || &prop == &DIPROP_DEADZONE || &prop == &DIPROP_SATURATION || &prop == &DIPROP_AUTOCENTER) {
            ((LPDIPROPDWORD)h)->dwData = &prop == &DIPROP_FFGAIN ? DI_FFNOMINALMAX : 0;
            return DI_OK;
        }
        return DIERR_UNSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID prop, LPCDIPROPHEADER h) override {
        if (&prop == &DIPROP_RANGE) {
            auto* r = (LPCDIPROPRANGE)h;
            int a = AxisFor(h);
            for (int i = 0; i < kNumAxes; ++i)
                if (a < 0 || a == i) { range_[i][0] = r->lMin; range_[i][1] = r->lMax; }
        }
        return DI_OK;   // deadzone/saturation/autocenter/gain: accepted, handled by us
    }

    HRESULT STDMETHODCALLTYPE Acquire() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return DI_OK; }

    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD size, LPVOID data) override {
        if (!data) return DIERR_INVALIDPARAM;
        if (effect_) effect_->Tick();
        // With the PS2 packet hook active all input goes in there; this device only carries rumble.
        PadState s = PS2PadHookActive() ? PadState{} : PadsGet(player_);
        DIJOYSTATE2 st{};
        st.lX = Scale(0, s.lx);  st.lY = Scale(1, s.ly);
        st.lZ = Scale(2, s.lt * 2 - 1);
        st.lRx = Scale(3, s.rx); st.lRy = Scale(4, s.ry);
        st.lRz = Scale(5, s.rt * 2 - 1);
        for (int b = 0; b < VBTN_COUNT; ++b)
            st.rgbButtons[b] = (s.buttons >> b & 1) ? 0x80 : 0;
        st.rgdwPOV[0] = Pov(s.buttons);
        st.rgdwPOV[1] = st.rgdwPOV[2] = st.rgdwPOV[3] = (DWORD)-1;
        std::memset(data, 0, size);
        std::memcpy(data, &st, std::min<DWORD>(size, sizeof st));
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD n, DWORD) override {
        if (n) *n = 0;
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT f) override {
        if (f) Log("P%d SetDataFormat datasize=%lu objs=%lu", player_ + 1, f->dwDataSize, f->dwNumObjs);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA d) override {
        if (!d) return DIERR_INVALIDPARAM;
        FillInstance(player_, d);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }

    HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID type, LPCDIEFFECT e, LPDIRECTINPUTEFFECT* out, LPUNKNOWN) override {
        auto* fx = new VirtualEffect(player_, type);
        if (e) fx->SetParameters(e, DIEP_ALLPARAMS);
        if (effect_) effect_->Release();
        effect_ = fx;
        fx->AddRef();
        *out = fx;
        Log("P%d CreateEffect", player_ + 1);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKA cb, LPVOID ref, DWORD type) override {
        if (type == DIEFT_ALL || DIEFT_GETTYPE(type) == DIEFT_CONSTANTFORCE) {
            DIEFFECTINFOA i{};
            i.dwSize = sizeof i;
            i.guid = GUID_ConstantForce;
            i.dwEffType = DIEFT_CONSTANTFORCE;
            i.dwStaticParams = i.dwDynamicParams = DIEP_ALLPARAMS;
            std::strcpy(i.tszName, "Constant Force");
            cb(&i, ref);
        }
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEffectInfo(LPDIEFFECTINFOA, REFGUID) override { return DIERR_DEVICENOTREG; }
    HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD s) override { *s = DIGFFS_POWERON; return DI_OK; }
    HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD cmd) override {
        if ((cmd & (DISFFC_STOPALL | DISFFC_RESET)) && effect_) effect_->Stop();
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK cb, LPVOID ref, DWORD) override {
        if (effect_) cb(effect_, ref);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE Poll() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, LPCDIDEVICEOBJECTDATA, LPDWORD, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCSTR, DWORD, LPDIFILEEFFECT, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE BuildActionMap(LPDIACTIONFORMATA, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetActionMap(LPDIACTIONFORMATA, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetImageInfo(LPDIDEVICEIMAGEINFOHEADERA) override { return DIERR_UNSUPPORTED; }

    static DWORD DevType() { return DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD << 8) | DIDEVTYPE_HID; }
    static void FillInstance(int player, LPDIDEVICEINSTANCEA d) {
        DWORD size = d->dwSize ? d->dwSize : sizeof(DIDEVICEINSTANCEA);
        std::memset(d, 0, size);
        d->dwSize = size;
        d->guidInstance = kPadGuids[player];
        d->guidProduct = kProductGuid;
        d->dwDevType = DevType();
        std::snprintf(d->tszInstanceName, sizeof d->tszInstanceName, BMTX_NAME " Pad %d", player + 1);
        std::snprintf(d->tszProductName, sizeof d->tszProductName, BMTX_NAME " Pad");
        d->guidFFDriver = kProductGuid;
        d->wUsagePage = 0x01;
        d->wUsage = 0x05;
    }

private:
    int AxisFor(LPCDIPROPHEADER h) const {
        if (h->dwHow == DIPH_BYOFFSET)
            for (int i = 0; i < kNumAxes; ++i) if (kAxes[i].ofs == h->dwObj) return i;
        if (h->dwHow == DIPH_BYID) {
            int inst = DIDFT_GETINSTANCE(h->dwObj);
            if (inst < kNumAxes) return inst;
        }
        return -1;   // DIPH_DEVICE: all axes
    }
    LONG Scale(int axis, float v) const {
        v = std::clamp(v, -1.0f, 1.0f);
        double lo = range_[axis][0], hi = range_[axis][1];
        return (LONG)std::lround(lo + (v + 1.0) * 0.5 * (hi - lo));
    }
    static DWORD Pov(uint32_t b) {
        bool u = b >> VBTN_DUP & 1, d = b >> VBTN_DDOWN & 1, l = b >> VBTN_DLEFT & 1, r = b >> VBTN_DRIGHT & 1;
        if (u && r) return 4500;   if (r && d) return 13500;
        if (d && l) return 22500;  if (l && u) return 31500;
        if (u) return 0; if (r) return 9000; if (d) return 18000; if (l) return 27000;
        return (DWORD)-1;
    }

    std::atomic<ULONG> refs_{1};
    int player_;
    LONG range_[kNumAxes][2];
    VirtualEffect* effect_ = nullptr;
};

// ---------------------------------------------------------------------------------------------
class WrappedDirectInput final : public IDirectInput8A {
public:
    explicit WrappedDirectInput(IDirectInput8A* real) : real_(real) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IDirectInput8A)) { *out = this; AddRef(); return S_OK; }
        return real_->QueryInterface(iid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs_;
        if (!r) {
            real_->Release();
            delete this;
            PadsStop();
            Log("DirectInput released, SDL stopped");
        }
        return r;
    }

    HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID g, LPDIRECTINPUTDEVICE8A* out, LPUNKNOWN outer) override {
        int p = PlayerForGuid(g);
        if (p >= 0) {
            *out = new VirtualDevice(p);
            Log("CreateDevice: virtual pad %d", p + 1);
            return DI_OK;
        }
        HRESULT hr = real_->CreateDevice(g, out, outer);
        if (SUCCEEDED(hr) && out) HookRealDevice(*out);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE EnumDevices(DWORD devType, LPDIENUMDEVICESCALLBACKA cb, LPVOID ref, DWORD flags) override {
        struct Ctx { LPDIENUMDEVICESCALLBACKA cb; LPVOID ref; bool stopped; };
        Ctx ctx{cb, ref, false};
        HRESULT hr = real_->EnumDevices(devType, [](LPCDIDEVICEINSTANCEA d, LPVOID r) -> BOOL {
            auto* c = (Ctx*)r;
            if (IsGameController(d->dwDevType)) {   // hidden: SDL owns these
                Log("hiding DirectInput controller: %s", d->tszInstanceName);
                return DIENUM_CONTINUE;
            }
            if (c->cb(d, c->ref) == DIENUM_STOP) { c->stopped = true; return DIENUM_STOP; }
            return DIENUM_CONTINUE;
        }, &ctx, flags);
        if (FAILED(hr) || ctx.stopped) return hr;

        bool wantPads = devType == DI8DEVCLASS_ALL || devType == DI8DEVCLASS_GAMECTRL ||
                        devType == DI8DEVTYPE_GAMEPAD;
        if (!wantPads) return hr;
        PadsStart();
        for (int p = 0; p < PadsVirtualCount(); ++p) {
            DIDEVICEINSTANCEA d{};
            d.dwSize = sizeof d;
            VirtualDevice::FillInstance(p, &d);
            if (cb(&d, ref) == DIENUM_STOP) break;
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID g) override {
        return PlayerForGuid(g) >= 0 ? DI_OK : real_->GetDeviceStatus(g);
    }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND w, DWORD f) override { return real_->RunControlPanel(w, f); }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE i, DWORD v) override { return real_->Initialize(i, v); }
    HRESULT STDMETHODCALLTYPE FindDevice(REFGUID g, LPCSTR n, LPGUID o) override { return real_->FindDevice(g, n, o); }
    HRESULT STDMETHODCALLTYPE EnumDevicesBySemantics(LPCSTR u, LPDIACTIONFORMATA a, LPDIENUMDEVICESBYSEMANTICSCBA cb, LPVOID r, DWORD f) override {
        return real_->EnumDevicesBySemantics(u, a, cb, r, f);
    }
    HRESULT STDMETHODCALLTYPE ConfigureDevices(LPDICONFIGUREDEVICESCALLBACK cb, LPDICONFIGUREDEVICESPARAMSA p, DWORD f, LPVOID r) override {
        return real_->ConfigureDevices(cb, p, f, r);
    }

private:
    std::atomic<ULONG> refs_{1};
    IDirectInput8A* real_;
};

HRESULT WINAPI HookedDirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID* out, LPUNKNOWN outer) {
    HRESULT hr = g_real(inst, ver, iid, out, outer);
    if (FAILED(hr) || !IsEqualIID(iid, IID_IDirectInput8A)) {
        Log("DirectInput8Create passthrough (hr=%#lx, ansi=%d)", hr, IsEqualIID(iid, IID_IDirectInput8A));
        return hr;
    }
    *out = new WrappedDirectInput((IDirectInput8A*)*out);
    Log("DirectInput8Create wrapped");
    PadsStart();
    return hr;
}
