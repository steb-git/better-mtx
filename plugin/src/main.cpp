// Better MTX (until 1.2.0 "MTX Enhanced"): loaded by Ultimate ASI Loader into MTX.exe.
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "config.h"
#include "discord.h"
#include "dinput_wrap.h"
#include "log.h"
#include "settings_menu.h"
#include "names.h"
#include "pads.h"
#include "patches.h"
#include "ds4_speaker.h"
#include "ds5_haptics.h"
#include "watchdog.h"
#include "test.h"

#ifndef MTXE_VERSION
#define MTXE_VERSION "dev"
#endif

static const char* kSettingsKey = "Software\\Aspyr Media\\MTX: MotoTrax\\Settings";

static std::string GuidString(const GUID& g) {
    char s[40];
    std::snprintf(s, sizeof s, "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", g.Data1, g.Data2, g.Data3,
                  g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return s;
}

// Keep a copy of the user's original pad settings the first time we take them over.
static void BackupPadSettings(HKEY k) {
    std::string path = g_cfg.gameDir + "\\" BMTX_FILE ".regbackup.txt";
    if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "Original values of HKCU\\%s before " BMTX_NAME "\n", kSettingsKey);
    for (int p = 0; p < 2; ++p) {
        char name[16], buf[64];
        DWORD sz = sizeof buf, type;
        std::snprintf(name, sizeof name, "pad%d", p);
        if (RegQueryValueExA(k, name, nullptr, &type, (BYTE*)buf, &sz) == ERROR_SUCCESS && type == REG_SZ)
            std::fprintf(f, "%s=%s\n", name, buf);
        for (int a = 0; a < ActionCount; ++a) {
            DWORD v, vs = sizeof v;
            std::snprintf(name, sizeof name, "gp%d_%d", p, a);
            if (RegQueryValueExA(k, name, nullptr, &type, (BYTE*)&v, &vs) == ERROR_SUCCESS && type == REG_DWORD)
                std::fprintf(f, "%s=%lu\n", name, v);
        }
    }
    std::fclose(f);
}

// The game binds pads by instance GUID (pad0/pad1) and reads action codes from gpN_M.
static void WritePadSettings() {
    HKEY k;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) {
        Log("cannot open settings key");
        return;
    }
    BackupPadSettings(k);
    for (int p = 0; p < 2; ++p) {
        char name[16];
        std::snprintf(name, sizeof name, "pad%d", p);
        std::string g = p < PadsVirtualCount() ? GuidString(VirtualPadGuid(p)) : "";
        RegSetValueExA(k, name, 0, REG_SZ, (const BYTE*)g.c_str(), (DWORD)g.size() + 1);
        for (int a = 0; a < ActionCount; ++a) {
            DWORD v = (DWORD)g_cfg.codes[a];
            std::snprintf(name, sizeof name, "gp%d_%d", p, a);
            RegSetValueExA(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v);
        }
    }
    RegCloseKey(k);
    std::string m;
    for (int a = 0; a < ActionCount; ++a) m += std::string(ActionName(a)) + "=" + std::to_string(g_cfg.codes[a]) + " ";
    Log("pad settings written: %s", m.c_str());
}

static bool HookImport(HMODULE mod, const char* dll, const char* func, void* hook, void** original) {
    auto* base = (BYTE*)mod;
    auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((char*)(base + imp->Name), dll)) continue;
        auto* names = (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk);
        auto* iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* byName = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (std::strcmp((char*)byName->Name, func)) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            *original = (void*)iat->u1.Function;
            iat->u1.Function = (DWORD_PTR)hook;
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

static HRESULT WINAPI DI8ThunkHook(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID* out, LPUNKNOWN outer) {
    DInputSetReal(*(DirectInput8Create_t*)0x61601C);   // bound by the time the game calls it
    return HookedDirectInput8Create(inst, ver, iid, out, outer);
}

// The game's last call when it quits. Logged (a freeze after Quit then shows whether the game got this far), and
// the controller threads are stopped first (none is left in the middle of a HID write). Then the process ends at
// once (TerminateProcess) instead of going through ExitProcess: ExitProcess has every loaded DLL clean up first
// (sound, graphics driver, controller DLLs), and one of them sometimes deadlocks there. Seen 2026-12-19 16:16:
// the log reached "handing over to Windows" and the game stayed on a black screen, 30 threads, until killed.
// By this point the game has saved and shut down everything it cares about, so the cleanup isn't needed.
using ExitProcess_t = void(WINAPI*)(UINT);
static ExitProcess_t g_realExitProcess = nullptr;
static void WINAPI ExitProcessHook(UINT code) {
    Log("game exiting (ExitProcess %u)", code);
    SpeakerStop();
    Ds5HapticsStop();
    Log("plugin threads stopped, ending the process");
    LogFlush();
    TerminateProcess(GetCurrentProcess(), code);
    g_realExitProcess(code);   // only if TerminateProcess failed
}

// One game at a time (user 2026-12-19: starting it from the Start menu sometimes opened two or more). A second
// MTX.exe that loads Better MTX while one is already running brings that one's window to the front and ends at
// once, before it opens a window or touches the log. The name alone isn't trusted: a crashed game can leave a
// process behind with no threads (can't be ended, gone after a reboot); only a live one counts.
static bool AnotherGameRunning() {
    static HANDLE name = CreateMutexA(nullptr, FALSE, "Local\\BetterMTX.OneGame");
    if (!name || GetLastError() != ERROR_ALREADY_EXISTS) return false;
    char me[MAX_PATH];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    const char* base = std::strrchr(me, '\\');
    base = base ? base + 1 : me;
    DWORD self = GetCurrentProcessId(), other = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32 pe{sizeof pe};
    for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
        if (pe.th32ProcessID != self && pe.cntThreads > 0 && !_stricmp(pe.szExeFile, base)) other = pe.th32ProcessID;
    CloseHandle(snap);
    if (!other) return false;
    struct Find { DWORD pid; HWND w; } f{other, nullptr};
    EnumWindows([](HWND w, LPARAM l) -> BOOL {
        auto* f = (Find*)l;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != f->pid || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
        f->w = w;
        return FALSE;
    }, (LPARAM)&f);
    if (f.w && !g_test.on) {   // a background test leaves the player's game alone
        if (IsIconic(f.w)) ShowWindowAsync(f.w, SW_RESTORE);
        SetForegroundWindow(f.w);
    }
    return true;
}

static void Init(HMODULE self) {
    TestRead();
    if ((uintptr_t)GetModuleHandleA(nullptr) == 0x400000 && AnotherGameRunning()) TerminateProcess(GetCurrentProcess(), 0);
    char path[MAX_PATH];
    GetModuleFileNameA(self, path, MAX_PATH);
    std::string dir = path;
    dir.resize(dir.find_last_of("\\/"));
    std::string data = SettingsDir(dir);
    LogInit(data + "\\" BMTX_FILE + (g_test.on ? "-test.log" : ".log"));
    Log(BMTX_NAME " %s loaded from %s", MTXE_VERSION, path);
    if (data != dir) Log("settings and log folder: %s", data.c_str());
    LoadConfig(data);
    if (g_test.on && g_test.keyPrompts) g_cfg.buttonPrompts = "keyboard";   // background test: key names (not saved)
    WritePadSettings();
    ApplyGamePatches();
    if (!g_test.on) {
        SpeakerStart();
        Ds5HapticsStart();
        DiscordStart();
    }
    WatchdogStart();
    TestStart();

    void* orig = nullptr;
    // Preferred: the game's import thunk (0x5F8E00: jmp [0x61601C]); independent of the import's DLL name and of
    // when the IAT gets bound. Fallback: the IAT entry by name.
    bool isGame = (uintptr_t)GetModuleHandleA(nullptr) == 0x400000;
    if (isGame && HookImportThunk(0x5F8E00, 0x61601C, (void*)&DI8ThunkHook)) {
        Log("hooked DirectInput8Create (thunk)");
    } else if (HookImport(GetModuleHandleA(nullptr), "DINPUT8.dll", "DirectInput8Create", (void*)&HookedDirectInput8Create, &orig)) {
        DInputSetReal((DirectInput8Create_t)orig);
        Log("hooked DirectInput8Create");
    } else {
        Log("ERROR: DirectInput8Create import not found");
    }
    void* cwOrig = nullptr;
    if (isGame && g_test.on) {
        if (HookImport(GetModuleHandleA(nullptr), "USER32.dll", "CreateWindowExA", (void*)&TestCreateWindowExA, &cwOrig))
            g_realCreateWindowExA = (decltype(&CreateWindowExA))cwOrig;
        else
            Log("test: CreateWindowExA import not found (the window may show briefly)");
    }
    void* exitOrig = nullptr;
    if (isGame && HookImport(GetModuleHandleA(nullptr), "KERNEL32.dll", "ExitProcess", (void*)&ExitProcessHook, &exitOrig))
        g_realExitProcess = (ExitProcess_t)exitOrig;
    else
        Log("ExitProcess import not hooked (quit is not logged)");
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(mod);
        Init(mod);
    }
    // No teardown on DLL_PROCESS_DETACH: joining the SDL thread under the loader lock would deadlock. Only the log's
    // last lines are written, if no (killed) thread holds its locks.
    if (reason == DLL_PROCESS_DETACH) {
        SettingsExit();   // the game's own Quit with settings still pending: saved (a file write only, no threads)
        LogFlush(true);
    }
    return TRUE;
}
