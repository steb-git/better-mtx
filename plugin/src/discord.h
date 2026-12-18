#pragma once
// Discord Rich Presence ([Discord] in BetterMTX.ini), see discord.cpp.
void DiscordStart();              // after the settings are loaded
void DiscordStop();
bool GameInPaddock();             // the paddock scene (show bike idling), from DiscordPoll on the game thread
void DiscordPoll();               // game thread, every frame (samples once a second)
void DiscordSetEnabled(bool on);  // settings menu: live on/off
bool __cdecl MTXE_MenuTitle(void* params, void* script);   // script CFunction: the menu the player is in
bool GameMenuOpen();              // a titled game menu (pause, options, results ...) is open; any thread
