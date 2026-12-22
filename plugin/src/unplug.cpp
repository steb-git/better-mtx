// Controller disconnected popup, like the console versions: when the controller a player was using goes away
// (and, with one shared player, no other controller is connected), the game pauses under its own system error box
// ("WARNING !", mtxe_controller_unplugged in qb.pre, added by Setup: tools\menu_settings.py unplug_def).
//  * Only when that controller was in use: not if the keyboard / mouse were used after its last input.
//  * Only when the game allows it (script global check_for_unplugged_controllers: on while playing and in the
//    menus after a run starts, off while a level loads): until then the popup waits, and a controller connected
//    meanwhile cancels it.
//  * Closed by any key or mouse button (play on with keyboard and mouse) or any button on a controller (after the
//    box's 1 s input delay, like the game's), or by START / Cross through the box's own handlers.
// Game thread only (UnplugPoll from the pad update hook, MTXE_ControllerPopupClosed from the script).
#include "unplug.h"
#include <windows.h>
#include <cstdint>
#include "config.h"
#include "keys.h"
#include "log.h"
#include "pads.h"
#include "photo_mode.h"

namespace {

uint32_t Crc(const char* s) {   // QB name checksum (crc32 of the lower-case name, no final xor)
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
        for (int k = 0; k < 8; ++k) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return c;
}

// Engine functions (MTX.exe): the integer value of a script global (0 if there is none), and run a script by name
// (nothing happens if the name is not a script) - the calls the engine's own unplugged check makes (0x489CBC).
using GlobalInt_t = int(__cdecl*)(uint32_t name, int assertIfMissing);
using RunScript_t = void(__cdecl*)(uint32_t name, void* params, void* object, int, int);
const GlobalInt_t GlobalInt = (GlobalInt_t)0x413740;
const RunScript_t RunScript = (RunScript_t)0x40FBF0;

const uint32_t kHavePopup = Crc("mtxe_unplug_popup");
const uint32_t kAllowed = Crc("check_for_unplugged_controllers");
const uint32_t kShow = Crc("mtxe_controller_unplugged");
const uint32_t kClose = Crc("mtxe_controller_reconnected");

unsigned g_seenSeq = 0;
bool g_pending = false;   // waiting for the game to allow it
bool g_open = false;
DWORD g_openedAt = 0;
DWORD g_lastKbm = 0;      // last key / mouse button
bool g_prevKey = false, g_prevPad = false;

bool AnyKeyDown() {
    if (!KeysFront()) return false;   // keys.cpp: the game window's own key / mouse messages
    for (int vk = 1; vk < 256; ++vk)
        if (KeyDown(vk)) return true;
    return false;
}

bool AnyPadButton() {
    for (int p = 0; p < PadsVirtualCount(); ++p) {
        PadState s = PadsGet(p);
        if (s.connected && (s.buttons || s.lt > 0.5f || s.rt > 0.5f)) return true;
    }
    return false;
}

}  // namespace

void UnplugPoll() {
    // photo mode: the popup's reconnect path unpauses the game when there is no HUD (always, behind the pause menu)
    if (PhotoBlocksInput()) return;
    DWORD now = GetTickCount();
    bool key = AnyKeyDown();
    if (key) g_lastKbm = now;
    bool pad = AnyPadButton();

    PadsLost lost = PadsLastLost();
    if (lost.seq != g_seenSeq) {
        g_seenSeq = lost.seq;
        bool inUse = lost.active && (long)(lost.active - g_lastKbm) >= 0;
        if (!g_cfg.disconnectPopup) {}
        else if (!GlobalInt(kHavePopup, 0)) Log("controller disconnected: no popup (menu scripts not installed, run Setup)");
        else if (!inUse) Log("controller disconnected: not in use (keyboard / mouse since), no popup");
        else if (!g_open) { g_pending = true; Log("controller disconnected: popup"); }
    }
    if (g_pending && PadsConnectedCount() > 0 && !g_cfg.splitPlayers) { g_pending = false; Log("controller back before the popup"); }
    if (g_pending && GlobalInt(kAllowed, 0)) {
        g_pending = false;
        g_open = true;
        g_openedAt = now;
        RunScript(kShow, nullptr, nullptr, 0, 0);
    }
    if (g_open && now - g_openedAt > 1000 && ((key && !g_prevKey) || (pad && !g_prevPad && PadsConnectedCount() > 0))) {
        Log("controller popup closed by %s", key ? "the keyboard / mouse" : "a controller");
        RunScript(kClose, nullptr, nullptr, 0, 0);   // calls MTXE_ControllerPopupClosed
        g_open = false;
    }
    g_prevKey = key;
    g_prevPad = pad;
}

bool __cdecl MTXE_ControllerPopupClosed(void*, void*) {
    g_open = false;
    return true;
}
