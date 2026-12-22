#pragma once
// In-game settings page (Options > Better MTX, added to the menu scripts by Setup; see tools\menu_settings.py).
// Every item uses the game's own left/right option handler with these two script CFunctions:
//   MTXE_GetOption / MTXE_SetOption, generic param mtxe_opt = <option name>, value = index into the item's list.
// Changes are kept aside while a page is open and applied + saved to BetterMTX.ini by MTXE_ApplySettings,
// which mtxe_create_menu runs when a page is left (Done or Back).

void SettingsInit();   // after the settings file is loaded
void SettingsSave();   // write BetterMTX.ini from the current settings (game thread)

// Other ways off a page (Start jumps straight to the pause menu, unpausing): pending changes are also applied
// when a menu that isn't a Better MTX page opens, and 1 s after the menus close. Game thread.
#include <string>
void SettingsMenuTitle(const std::string& title);   // from MTXE_MenuTitle: "" = a menu was left
void SettingsExit();   // the game is closing: save changes still pending on a settings page
void SettingsPoll();                                 // every frame
// The player resized the window by its edges (size = "WxH"): kept as the window size and saved. Game thread.
void SettingsWindowResized(const std::string& size);

bool __cdecl MTXE_GetOption(void* params, void* script);
bool __cdecl MTXE_SetOption(void* params, void* script);
bool __cdecl MTXE_ApplySettings(void* params, void* script);
