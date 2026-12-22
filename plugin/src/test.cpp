// Background test mode: see test.h. Measurements (perf.cpp statistics, the log) run while the user keeps working:
// the game renders into a window off the screen that never becomes the active window.
#include "test.h"

#include <cstdlib>
#include <cstring>
#include <string>

#include <cmath>

#include "config.h"
#include "log.h"
#include "terrain.h"

TestMode g_test;
decltype(&CreateWindowExA) g_realCreateWindowExA = nullptr;

namespace {

DWORD g_t0 = 0;

// The game's window off the right edge of the primary screen but for one pixel column, under every other window.
// Entirely off the screens, Windows paced its Presents at every other refresh (30 fps, 2026-12-19): one column
// on the screen keeps it on that screen's refresh like a visible window.
int OffscreenX() { return GetSystemMetrics(SM_CXSCREEN) - 1; }

HWND GameWindow() {
    struct F { DWORD pid; HWND w; } f{GetCurrentProcessId(), nullptr};
    EnumWindows([](HWND w, LPARAM l) -> BOOL {
        auto* f = (F*)l;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != f->pid || GetWindow(w, GW_OWNER)) return TRUE;
        char cls[64] = {};
        GetClassNameA(w, cls, sizeof cls);
        if (!std::strcmp(cls, "IME") || !std::strcmp(cls, "MSCTFIME UI")) return TRUE;
        f->w = w;
        return FALSE;
    }, (LPARAM)&f);
    return f.w;
}

DWORD WINAPI TestThread(LPVOID) {
    Sleep((DWORD)g_test.quitAfter * 1000);
    HWND w = GameWindow();
    Log("test: %d s over, closing the game", g_test.quitAfter);
    if (w) PostMessageA(w, WM_CLOSE, 0, 0);
    Sleep(15000);
    Log("test: the game didn't close, ending it");
    LogFlush();
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

}  // namespace

void TestRead() {
    char v[128] = {};
    if (!GetEnvironmentVariableA("BMTX_TEST", v, sizeof v)) return;
    g_test.on = true;
    for (char* p = std::strtok(v, ",;"); p; p = std::strtok(nullptr, ",;")) {
        if (!std::strncmp(p, "quit=", 5)) g_test.quitAfter = std::atoi(p + 5);
        else if (!std::strncmp(p, "start=", 6)) g_test.startFor = std::atoi(p + 6);
        else if (!std::strncmp(p, "trace=", 6)) g_test.traceAt = std::atoi(p + 6);
        else if (!std::strncmp(p, "skipintro", 9)) g_test.skipIntro = true;
        else if (!std::strncmp(p, "gas=", 4)) g_test.gasScale = (float)std::atof(p + 4);
        else if (!std::strncmp(p, "photo=", 6)) g_test.photoAt = std::atoi(p + 6);
        else if (!std::strncmp(p, "ride=", 5)) g_test.rideAt = std::atoi(p + 5);
        else if (!std::strncmp(p, "blurab", 6)) g_test.blurAB = true;
        else if (!std::strncmp(p, "blur=", 5)) g_test.speedBlur = std::atoi(p + 5);
        else if (!std::strncmp(p, "bshot=", 6)) g_test.blurShotAt = std::atoi(p + 6);
        else if (!std::strcmp(p, "keys")) g_test.keyPrompts = true;
        else if (!std::strcmp(p, "blurlite")) g_test.blurLite = true;
        else if (!std::strcmp(p, "flatcut")) g_test.flatCut = true;
        else if (!std::strcmp(p, "nomask")) g_test.noMask = true;
        else if (!std::strcmp(p, "sx")) g_test.sx = true;
        else if (!std::strcmp(p, "race")) g_test.race = true;
        else if (!std::strcmp(p, "psp")) g_test.psp = true;
        else if (!std::strncmp(p, "cam=", 4)) g_test.cam = std::atoi(p + 4);
        else if (!std::strncmp(p, "toggle=", 7)) g_test.toggleAt = std::atoi(p + 7);
        else if (!std::strncmp(p, "drawprobe=", 10)) g_test.drawProbeAt = std::atoi(p + 10);
        else if (!std::strcmp(p, "blurdebug")) g_test.blurDebug = 1;
        else if (!std::strcmp(p, "blurdebug1")) g_test.blurDebug = 2;   // pass 1 only
        else if (!std::strcmp(p, "shadowab")) g_test.shadowAB = true;
        else if (!std::strncmp(p, "aa=", 3)) g_test.smoothEdges = std::atoi(p + 3);
        else if (!std::strncmp(p, "vig=", 4)) g_test.vignette = std::atoi(p + 4);
        else if (!std::strncmp(p, "rev=", 4)) g_test.revAt = std::atoi(p + 4);
        else if (!std::strncmp(p, "lag=", 4)) g_test.lagMs = std::atoi(p + 4);
        else if (!std::strncmp(p, "shadows=", 8)) g_test.softShadows = std::atoi(p + 8);
    }
    if (g_test.quitAfter < 10) g_test.quitAfter = 10;
    if (g_test.startFor < 0) g_test.startFor = 0;
}

void TestStart() {
    if (!g_test.on) return;
    g_t0 = g_test.t0 = GetTickCount();
    Log("test: background test mode (quit after %d s, Start taps for %d s): window off-screen, no controller, "
        "speaker, haptics or Discord, sound silenced (DirectSound buffers)", g_test.quitAfter, g_test.startFor);
    HANDLE t = CreateThread(nullptr, 0, &TestThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

bool TestPad(int player, PadState& s) {
    if (!g_test.on) return false;
    s = PadState{};
    if (player != 0) return true;
    s.connected = true;
    s.kind = PadKind::Xbox;
    // Start for 100 ms every 1.5 s, from 4 s in (the window and the first video are up by then)
    const DWORD ms = GetTickCount() - g_t0;
    if (ms >= 4000 && ms < 4000 + (DWORD)g_test.startFor * 1000 && (ms - 4000) % 1500 < 100) s.buttons = 1u << VBTN_START;
    s.buttons |= g_test.extraButtons;
    if (GetTickCount() < g_test.startUntil) s.buttons |= 1u << VBTN_START;
    s.rt = g_test.holdRt;
    s.lt = g_test.holdLt;
    return true;
}

namespace { const unsigned char* volatile g_tracePadPtr = nullptr; }

// ---- input trace (trace=N, or [Debug] TracePad=N) -------------------------------------------------------------
// Hardware data breakpoints on the game thread; a vectored handler counts the game code that touches them (the
// instruction after the access). DR0 watches the pad packet's btn2 (+0x1F). The engine's input handler reads it at
// 0x4225DB (ebx = the handler's Inp::Data); the handler then moves DR1-DR3 onto that data: event[0xD] (gas, R1),
// event[0xB] (brake, Square) and the button mask (+0x1C, 4 bytes). Finds the bike code that reads throttle / brake.
// (Round 1, 2026-12-20: nothing but the converter reads the packet's pressure bytes +0x2B / +0x2D.)
namespace {
struct TraceHit { DWORD eip, caller; int dr; unsigned n; };
TraceHit g_hits[128];
int g_hitN = 0;
SRWLOCK g_hitLock = SRWLOCK_INIT;
uintptr_t g_selfLo = 0, g_selfHi = 0;
uintptr_t g_data = 0, g_handler = 0;
DWORD g_handlerWords[24];
volatile LONG g_newHandler = 0;
uintptr_t g_comp = 0;           // the rider's input object: mask of held buttons +0x28 (gas 0x2000, brake 0x800), last frame's +0x24
uintptr_t g_skPad = 0;          // the rider's pad (CSkaterPad-like): buttons of 0x20 bytes, +0 pressed, +0xC value 0-255
volatile LONG g_stage = 2, g_newPad = 0;

LONG CALLBACK TraceVeh(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = e->ContextRecord;
    const DWORD dr6 = (DWORD)c->Dr6;
    if (!(dr6 & 15)) return EXCEPTION_CONTINUE_SEARCH;
    const int dr = dr6 & 1 ? 0 : dr6 & 2 ? 1 : dr6 & 4 ? 2 : 3;
    const DWORD eip = c->Eip;
    c->Dr6 = 0;
    if (eip >= g_selfLo && eip < g_selfHi) return EXCEPTION_CONTINUE_EXECUTION;   // our own pad hook
    if (dr == 0 && eip == 0x4225DE && c->Ebx && c->Ebx != g_data) {
        g_data = c->Ebx;
        g_handler = c->Ebp;
        std::memcpy(g_handlerWords, (const void*)c->Ebp, sizeof g_handlerWords);
        c->Dr1 = g_data + 0xD;
        c->Dr2 = g_data + 0xB;
        c->Dr3 = g_data + 0x1C;
        c->Dr7 = 1 | 4 | 16 | 64 | (3u << 16) | (3u << 20) | (3u << 24) | (0xFu << 28);   // DR3: 4 bytes
        c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
        InterlockedExchange(&g_newHandler, 1);
    }
    // 0x4A5F20 reads event[0xD] into the rider pad's gas button (edi + 0xE0) through 0x4A5960, which keeps the value
    // at +0xC (flattened to 0 / 255 first). Watch who reads gas / brake button values and the gas "pressed" byte.
    // (Rides 2026-12-20: nothing reads that pad's gas / brake value or its input object's mask: not the bike.)
    // Second pad: callback 0x4EEBC0 (esi = pad) builds a mask from the events in 0x4EE770 (reads event[0xD] at
    // 0x4EE7ED) and updates its buttons: gas +0x250, brake +0x2D0. Watch who reads those.
    // The input object updates two rider pads with 0x4A5DC0: +0x2C (from 0x43990F; nothing reads its gas / brake,
    // rides 2026-12-20) and +0x2E4 (from 0x43998C, return 0x439991; only while riding). Watch the second one:
    // at 0x4A5F23 the update has pushed ebx / esi / edi, so its return address is at esp + 0xC.
    DWORD ret = 0;
    if (dr == 1 && eip == 0x4A5F23 && g_stage == 2) __try { ret = *(const DWORD*)(c->Esp + 0xC); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (ret == 0x439991 && c->Edi) {
        g_skPad = c->Edi;
        c->Dr1 = g_skPad + 0xE0;          // gas pressed (1 byte)
        c->Dr2 = g_skPad + 0xE0 + 0xC;    // gas value (4 bytes)
        c->Dr3 = g_skPad + 0x160;         // brake pressed (1 byte)
        c->Dr7 = 1 | 4 | 16 | 64 | (3u << 16) | (3u << 20) | (0xFu << 24) | (3u << 28);
        c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
        InterlockedExchange(&g_stage, 3);
        InterlockedExchange(&g_newPad, 1);
    }
    if (false && dr == 1 && eip == 0x4EE7F0 && g_stage == 2 && c->Esi) {   // (global pad 0x65A970: pause / menu pad)
        g_skPad = c->Esi;
        c->Dr1 = g_skPad + 0x250;
        c->Dr2 = g_skPad + 0x250 + 0xC;
        c->Dr3 = g_skPad + 0x2D0;
        c->Dr7 = 1 | 4 | 16 | 64 | (3u << 16) | (3u << 20) | (0xFu << 24) | (3u << 28);   // DR2 4 bytes
        c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
        InterlockedExchange(&g_stage, 3);
        InterlockedExchange(&g_newPad, 1);
    }
    // 0x439067 (button -> mask, esi = rider input object, gas button at +0x10C) reads the gas "pressed" byte; nothing
    // else does (ride 2026-12-20). Watch the mask words and the brake "pressed" byte; record the caller too.
    if (false && dr == 3 && eip == 0x43906A && g_stage == 3 && c->Esi) {
        g_comp = c->Esi;
        c->Dr1 = g_comp + 0x28;
        c->Dr2 = g_comp + 0x24;
        c->Dr3 = g_comp + 0x18C;
        c->Dr7 = 1 | 4 | 16 | 64 | (3u << 16) | (0xFu << 20) | (0xFu << 24) | (3u << 28);
        c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
        InterlockedExchange(&g_stage, 4);
        InterlockedExchange(&g_newPad, 1);
    }
    DWORD caller = 0;
    if (dr) __try { caller = *(const DWORD*)c->Esp; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    AcquireSRWLockExclusive(&g_hitLock);
    int i = 0;
    while (i < g_hitN && !(g_hits[i].eip == eip && g_hits[i].dr == dr && g_hits[i].caller == caller)) ++i;
    if (i < g_hitN) ++g_hits[i].n;
    else if (g_hitN < 128) g_hits[g_hitN++] = {eip, caller, dr, 1};
    ReleaseSRWLockExclusive(&g_hitLock);
    return EXCEPTION_CONTINUE_EXECUTION;
}

struct ArmArgs { DWORD tid; uintptr_t pad; };
DWORD WINAPI ArmThread(LPVOID p) {
    ArmArgs a = *(ArmArgs*)p;
    delete (ArmArgs*)p;
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, a.tid);
    if (!t) { Log("test trace: OpenThread failed (%lu)", GetLastError()); return 0; }
    SuspendThread(t);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    GetThreadContext(t, &c);
    c.Dr0 = a.pad + 0x1F;   // btn2 bits: finds the input handler
    c.Dr7 = 1 | (3u << 16);
    const BOOL ok = SetThreadContext(t, &c);
    ResumeThread(t);
    CloseHandle(t);
    Log("test trace: breakpoint on pad %08X +0x1F (buttons): %s", (unsigned)a.pad, ok ? "set" : "failed");
    return 0;
}
}  // namespace

void TestTracePad(unsigned char* pad) {
    // test mode trace=N, or a player's run with [Debug] TracePad=N in the ini (seconds after the first pad read)
    const int at = g_test.on && g_test.traceAt ? g_test.traceAt : g_cfg.tracePad;
    if (at <= 0) return;
    static bool armed = false;
    static DWORD lastLog = 0, t0 = GetTickCount();
    const DWORD ms = GetTickCount() - t0;
    g_tracePadPtr = pad;
    if (false && !armed && ms >= (DWORD)at * 1000) {   // input-side rounds done (2026-12-20); see the bike finder below
        armed = true;
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&TraceVeh, &self);
        auto* nt = (IMAGE_NT_HEADERS*)((BYTE*)self + ((IMAGE_DOS_HEADER*)self)->e_lfanew);
        g_selfLo = (uintptr_t)self;
        g_selfHi = g_selfLo + nt->OptionalHeader.SizeOfImage;
        AddVectoredExceptionHandler(1, &TraceVeh);
        HANDLE h = CreateThread(nullptr, 0, &ArmThread, new ArmArgs{GetCurrentThreadId(), (uintptr_t)pad}, 0, nullptr);
        if (h) CloseHandle(h);
        lastLog = ms;
    }
    if (InterlockedExchange(&g_newHandler, 0)) {
        char buf[24 * 9 + 1];
        for (int i = 0; i < 24; ++i) sprintf_s(buf + i * 9, 10, " %08X", (unsigned)g_handlerWords[i]);
        Log("test trace: input handler %08X data %08X (riding now: %s), handler words:%s", (unsigned)g_handler,
            (unsigned)g_data, PlayerRiding() ? "yes" : "no", buf);
    }
    if (InterlockedExchange(&g_newPad, 0)) Log("test trace: stage %ld: rider pad %08X, input object %08X", g_stage, (unsigned)g_skPad, (unsigned)g_comp);
    if (armed && ms - lastLog >= 5000) {
        lastLog = ms;
        AcquireSRWLockExclusive(&g_hitLock);
        TraceHit h[128];
        const int n = g_hitN;
        std::memcpy(h, g_hits, sizeof(TraceHit) * n);
        g_hitN = 0;   // per 5 s window
        ReleaseSRWLockExclusive(&g_hitLock);
        static const char* const kName2[] = {"pad", "gas", "brake", "mask"};
        static const char* const kName3[] = {"pad", "gasDown", "gasValue", "brakeDown"};
        static const char* const kName4[] = {"pad", "mask", "prevMask", "brakeDown"};
        const char* const* kName = g_stage == 4 ? kName4 : g_stage == 3 ? kName3 : kName2;
        const uint8_t* d = (const uint8_t*)g_data;
        Log("test trace: --- 5 s (riding now: %s, gas %u brake %u)", PlayerRiding() ? "yes" : "no", d ? d[0xD] : 0, d ? d[0xB] : 0);
        for (int i = 0; i < n; ++i) Log("test trace: %-10s after %08X (stack top %08X) x%u", kName[h[i].dr], (unsigned)h[i].eip, (unsigned)h[i].caller, h[i].n);
    }
}
void TestPlaceWindow(HWND w, UINT cw, UINT ch) {
    SetWindowLongA(w, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowLongA(w, GWL_EXSTYLE, WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
    SetWindowPos(w, HWND_BOTTOM, OffscreenX(), 0, (int)cw, (int)ch, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

HWND WINAPI TestCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    if (!parent && (style & WS_CHILD) == 0) {   // the game's own window: hidden until placed off-screen
        style &= ~WS_VISIBLE;
        ex |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        x = OffscreenX();
        y = 0;
    }
    return g_realCreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
}

// ---- bike state finder (same switches as the trace) ---------------------------------------------------------------
// Input side, rides 2026-12-20: downstream of the engine's input handler nothing reads gas / brake as a held state
// while riding. So look from the physics side: every physics tick of player 1's bike, compare the bike physics
// object (BP, 0xC00 bytes) and its rider (BP+0x170, 0x800 bytes) dword by dword with the gas / brake buttons in the
// pad packet (btn2 +0x1F, active low: R1 bit 3 = gas, Square bit 7 = brake). Report the fields that follow them:
//  * flags: one value whenever the button is down, another whenever it's up;
//  * edge followers: change within 3 ticks of most presses / releases, and seldom otherwise;
//  * separable floats: the range while down doesn't overlap the range while up (ramps).
namespace {
constexpr int kBpDw = 0xC00 / 4, kSkDw = 0x800 / 4, kDw = kBpDw + kSkDw;
struct FieldStat {
    uint32_t prev, onVal, offVal;
    bool onConst, offConst, onSeen, offSeen;
    float onMin, onMax, offMin, offMax;
    unsigned changes, lastChange, covered;
};
struct Finder {
    FieldStat f[kDw];
    unsigned edges = 0, edgeTick = 0, tick = 0, ticksOn = 0;
    bool prevDown = false;
};
Finder g_find[2];   // 0 gas, 1 brake
uintptr_t g_findBike = 0;
DWORD g_findLog = 0;

uint32_t FieldAt(uintptr_t bp, uintptr_t sk, int i) {
    return i < kBpDw ? *(const uint32_t*)(bp + i * 4) : *(const uint32_t*)(sk + (i - kBpDw) * 4);
}
void FindStep(Finder& F, bool down, uintptr_t bp, uintptr_t sk) {
    ++F.tick;
    if (down != F.prevDown) { ++F.edges; F.edgeTick = F.tick; F.prevDown = down; }
    if (down) ++F.ticksOn;
    const bool closeWindow = F.edges && F.tick == F.edgeTick + 3;
    for (int i = 0; i < kDw; ++i) {
        FieldStat& s = F.f[i];
        const uint32_t v = FieldAt(bp, sk, i);
        if (v != s.prev) { ++s.changes; s.lastChange = F.tick; s.prev = v; }
        if (closeWindow && s.lastChange >= F.edgeTick) ++s.covered;
        float x; std::memcpy(&x, &v, 4);
        const bool fl = std::isfinite(x) && std::fabs(x) < 1e7f;
        if (down) {
            if (!s.onSeen) { s.onSeen = true; s.onVal = v; s.onMin = s.onMax = fl ? x : NAN; }
            else { if (v != s.onVal) s.onConst = false; if (fl) { s.onMin = std::fmin(s.onMin, x); s.onMax = std::fmax(s.onMax, x); } else s.onMin = s.onMax = NAN; }
        } else {
            if (!s.offSeen) { s.offSeen = true; s.offVal = v; s.offMin = s.offMax = fl ? x : NAN; }
            else { if (v != s.offVal) s.offConst = false; if (fl) { s.offMin = std::fmin(s.offMin, x); s.offMax = std::fmax(s.offMax, x); } else s.offMin = s.offMax = NAN; }
        }
    }
}
void FindReset(uintptr_t bp, uintptr_t sk) {
    for (Finder& F : g_find) {
        F = Finder{};
        for (int i = 0; i < kDw; ++i) {
            FieldStat& s = F.f[i];
            s = FieldStat{};
            s.prev = FieldAt(bp, sk, i);
            s.onConst = s.offConst = true;
        }
    }
}
const char* FieldName(int i, char* buf) {
    if (i < kBpDw) sprintf_s(buf, 24, "BP+%03X", i * 4); else sprintf_s(buf, 24, "rider+%03X", (i - kBpDw) * 4);
    return buf;
}
void FindReport(const char* what, const Finder& F) {
    Log("bike finder %s: %u presses/releases, %u of %u ticks down", what, F.edges, F.ticksOn, F.tick);
    if (F.edges < 4 || F.ticksOn < 30 || F.tick - F.ticksOn < 30) return;
    char nb[24];
    int shown = 0;
    for (int i = 0; i < kDw && shown < 12; ++i) {   // flags
        const FieldStat& s = F.f[i];
        if (s.onConst && s.offConst && s.onSeen && s.offSeen && s.onVal != s.offVal) {
            Log("bike finder %s: FLAG %s down=%08X up=%08X (changes %u)", what, FieldName(i, nb), s.onVal, s.offVal, s.changes);
            ++shown;
        }
    }
    // edge followers: covered most edges, few other changes
    struct Cand { int i; float score; } best[12]{};
    for (int i = 0; i < kDw; ++i) {
        const FieldStat& s = F.f[i];
        if (s.covered * 10 < F.edges * 7 || !s.changes) continue;
        const float score = (float)s.covered / F.edges * std::fmin(1.0f, (float)F.edges / s.changes);
        int k = 11;
        if (score <= best[k].score) continue;
        while (k > 0 && best[k - 1].score < score) { best[k] = best[k - 1]; --k; }
        best[k] = {i, score};
    }
    for (const Cand& c : best) {
        if (c.score <= 0) break;
        const FieldStat& s = F.f[c.i];
        Log("bike finder %s: EDGE %s covered %u/%u, changes %u, down %.4g..%.4g up %.4g..%.4g", what, FieldName(c.i, nb),
            s.covered, F.edges, s.changes, s.onMin, s.onMax, s.offMin, s.offMax);
    }
    shown = 0;
    for (int i = 0; i < kDw && shown < 12; ++i) {   // separable floats (not flags)
        const FieldStat& s = F.f[i];
        if (s.onConst && s.offConst) continue;
        if (!(std::isfinite(s.onMin) && std::isfinite(s.offMin))) continue;
        if ((s.onMin > s.offMax || s.onMax < s.offMin) && s.changes > 2) {
            Log("bike finder %s: RANGE %s down %.4g..%.4g up %.4g..%.4g (changes %u)", what, FieldName(i, nb), s.onMin,
                s.onMax, s.offMin, s.offMax, s.changes);
            ++shown;
        }
    }
}
}  // namespace

void TestBikeTick(uintptr_t bp) {
    const int at = g_test.on && g_test.traceAt ? g_test.traceAt : g_cfg.tracePad;
    const unsigned char* pad = g_tracePadPtr;
    if (at <= 0 || !pad) return;
    const uintptr_t sk = *(const uint32_t*)(bp + 0x170);
    if (bp != g_findBike) {
        if (!sk || IsBadReadPtr((void*)bp, 0xC00) || IsBadReadPtr((void*)sk, 0x800)) return;
        if (g_findBike) { FindReport("gas", g_find[0]); FindReport("brake", g_find[1]); }
        g_findBike = bp;
        FindReset(bp, sk);
        Log("bike finder: bike %08X rider %08X", (unsigned)bp, (unsigned)sk);
        g_findLog = GetTickCount();
    }
    const uint8_t b2 = pad[0x1F];
    FindStep(g_find[0], !(b2 & 0x08), bp, sk);
    FindStep(g_find[1], !(b2 & 0x80), bp, sk);
    if (GetTickCount() - g_findLog >= 15000) {
        g_findLog = GetTickCount();
        FindReport("gas", g_find[0]);
        FindReport("brake", g_find[1]);
    }
}