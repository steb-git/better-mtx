// Discord Rich Presence over Discord's local IPC pipe (\\.\pipe\discord-ipc-N), no SDK needed.
//  * Game thread (DiscordPoll, from the pad hook ~60/s, sampled every second): what the player is doing, read from
//    the game: game mode (skate_mod [0x6D2C28] +0xD0 -> 0x47A620 = mode name checksum), level structure
//    (+0x408, a script global struct with name = "Everglades"), demo state (front end / DemoModeState).
//  * Own thread: connects to Discord when it is running, sends SET_ACTIVITY when the text changes (Discord allows
//    about 5 updates per 20 s, so at most one every 4 s), reconnects if Discord restarts.
// [Discord] Enable, ApplicationID (from the Discord developer portal; the app's name is what Discord shows as
// "Playing ..."), ShowTrack.
#include "discord.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>

#include "config.h"
#include "test.h"
#include "log.h"
#include "names.h"
#include "patches.h"
#include "settings_menu.h"

bool PhotoActive();   // photo_mode.h (not included: its headers define small)

namespace {

uint32_t Crc(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= (uint8_t)tolower((unsigned char)*s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c;
}

// icon = Discord small image key (tools\discord_icons.py builds them), iconText = its tooltip
struct ModeText { const char* mode; const char* text; bool track; const char* icon; const char* iconText; };
const ModeText kModes[] = {
    {"MotoxPaddock", "In the paddock", false, "paddock", "Paddock"},
    {"NetLobby", "Online lobby", false, "online", "Online"},
    {"MotoxQuikView", "Watching a replay", true, "replay", "Replay"},
    {"TrackEditorRace", "Racing a custom track", false, "race", "Racing"},
    {"TrackEditorRaceEdit", "Building a track", false, "trackeditor", "Track editor"},
    {"TrackEditorRaceSeries", "Custom track series", false, "series", "Race series"},
    {"MotoxExhibitionRace", "Exhibition race", true, "race", "Racing"},
    {"MotoxExhibitionModdedRace", "Modded track race", true, "race", "Racing"},
    {"MotoxExhibitionFreeRide", "Free ride", true, "freeride", "Free ride"},
    {"MotoxExhibitionFreeRideRace", "Free ride race", true, "race", "Racing"},
    {"MotoxExhibitionFreestyle", "Freestyle", true, "freestyle", "Freestyle"},
    {"MotoxExhibitionGhostModeRace", "Ghost race", true, "race", "Racing"},
    {"MotoxPracticeCourse", "Practice course", true, "practice", "Practice"},
    {"MotoxCareerRace", "Career race", true, "race", "Racing"},
    {"MotoxCareerFreeRide", "Career free ride", true, "freeride", "Free ride"},
    {"MotoxCareerFreeRideRace", "Career free ride race", true, "race", "Racing"},
    {"MotoxCareerFreestyle", "Career freestyle", true, "freestyle", "Freestyle"},
    {"Motox2PlayerSingleRace", "2-player race", true, "multiplayer", "2-player"},
    {"Motox2PlayerRaceSeries", "2-player race series", true, "multiplayer", "2-player"},
    {"Motox2PlayerRaceSeriesPodium", "2-player series podium", false, "multiplayer", "2-player"},
    {"Motox2PlayerTrackEditor", "2-player custom track", false, "multiplayer", "2-player"},
    {"MotoxNet", "Online", true, "online", "Online"},
    {"MotoxNetSingleRace", "Online race", true, "online", "Online race"},
    {"netking", "Online", true, "online", "Online"},
    {"netfreebattle", "Online", true, "online", "Online"},
};
uint32_t g_modeCrc[sizeof kModes / sizeof kModes[0]];

// Shared between the game thread (writer) and the Discord thread (reader).
std::mutex g_mx;
std::string g_details, g_state, g_tooltip, g_icon, g_iconText;
long long g_since = 0;            // unix seconds, start of the current activity
std::atomic<bool> g_run{false};
std::atomic<bool> g_enabled{true};

// Script global lookup (see patches.cpp ScriptGlobal): entry with type byte at +1, value at +0xC.
uint8_t* GlobalEntry(uint32_t name) {
    uint8_t* tab = *(uint8_t**)0x66BCE4;
    if (!tab) return nullptr;
    uint8_t* e = tab + (name & 0xFFF) * 20;
    if (*(uint32_t*)(e + 4) != name) {
        e = *(uint8_t**)(e + 0x10);
        while (e && *(uint32_t*)(e + 4) != name) e = *(uint8_t**)(e + 0x10);
    }
    return e;
}

// level_X structure or its Load_X script (in races skate_mod+0x408 holds the load script, e.g. Load_Miami).
bool IsLevel(uint32_t crc, const char* level) {
    if (Crc(level) == crc) return true;
    char buf[64] = "Load_";
    strncat_s(buf, level + 6, _TRUNCATE);   // "level_" -> "Load_"
    return Crc(buf) == crc;
}

// The tracks' names as MotoXLevels.qb gives them, for when the level structure can't be read.
struct LevelText { const char* level; const char* name; };
const LevelText kLevelNames[] = {
    {"level_Miami", "Los Angeles"}, {"level_Phoenix", "Phoenix"}, {"level_Portland", "San Francisco"},
    {"level_Denver", "Denver"}, {"level_Minneapolis", "Minneapolis"}, {"level_Atlanta", "Atlanta"},
    {"level_SaintLouis", "St. Louis"}, {"level_Daytona", "Daytona"}, {"level_BuddsCreek", "Paradise Valley"},
    {"level_Broome", "Pacific Hills"}, {"level_Southwick", "McKenna Rock"}, {"level_Washougal", "Devils Gate"},
    {"level_Bayou", "Boggstown"}, {"level_europe", "Woodbridge"}, {"level_Hawaii", "Hawaii"},
    {"level_Australia", "Australia"}, {"level_Compound", "Travis Compound"}, {"level_Everglades", "Everglades"},
    {"level_RockQuarry", "Rock Quarry"}, {"level_Redwoods", "Redwoods"}, {"level_GhostTown", "Ghost Town"},
    {"level_Freestyle_1", "Butterfinger"}, {"level_Freestyle_2", "Nixon"}, {"level_Freestyle_3", "Puma"},
    {"level_Freestyle_4", "Freestyle 4"}, {"level_Freestyle_5", "X Games IX"},
};

// The current level's name (skate_mod+0x408 = the level structure's checksum, as GetCurrentLevel reads it):
// level_X.name, else the built-in table, else "".
std::string LevelName(uint8_t* skate) {
    uint32_t level = *(uint32_t*)(skate + 0x408);
    if (!level) return {};
    uint8_t* e = GlobalEntry(level);
    if (e && e[1] == 0x0A)   // 0x0A = structure
        if (void* cs = *(void**)(e + 0xC)) {
            using GetText_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, const char** out, int required);
            static const uint32_t kName = Crc("name");
            const char* s = nullptr;
            if (((GetText_t)0x4113E0)(cs, nullptr, kName, &s, 0) && s && *s) return std::string(s).substr(0, 60);
        }
    for (const LevelText& t : kLevelNames)
        if (IsLevel(level, t.level)) return t.name;
    static uint32_t logged = 0;
    if (logged != level) {
        logged = level;
        Log("discord: level %08X has no name (global type %d)", level, e ? e[1] : -1);
    }
    return {};
}

long long Now() { return (long long)time(nullptr); }

// ---- Discord IPC ---------------------------------------------------------------------------------
HANDLE g_pipe = INVALID_HANDLE_VALUE;

bool Send(int op, const std::string& json) {
    std::string f(8, '\0');
    uint32_t hdr[2] = {(uint32_t)op, (uint32_t)json.size()};
    std::memcpy(&f[0], hdr, 8);
    f += json;
    DWORD n = 0;
    return WriteFile(g_pipe, f.data(), (DWORD)f.size(), &n, nullptr) && n == f.size();
}

// Reads whatever Discord sent (replies, events), without blocking; logs a refused status (an ERROR event: it
// was silently dropped before) and the first accepted one. False = pipe gone.
bool g_ackLogged = false;
bool Drain(std::string* first = nullptr) {
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(g_pipe, nullptr, 0, nullptr, &avail, nullptr)) return false;
        if (avail < 8) return true;
        uint32_t hdr[2];
        DWORD n = 0;
        if (!ReadFile(g_pipe, hdr, 8, &n, nullptr) || n != 8) return false;
        std::string body(hdr[1], '\0');
        DWORD got = 0;
        while (got < hdr[1]) {
            if (!ReadFile(g_pipe, &body[got], hdr[1] - got, &n, nullptr) || !n) return false;
            got += n;
        }
        if (first && first->empty()) *first = body.substr(0, 200);
        if (body.find("\"evt\":\"ERROR\"") != std::string::npos) {
            Log("discord: Discord refused the status: %s", body.substr(0, 300).c_str());
        } else if (!g_ackLogged && body.find("\"cmd\":\"SET_ACTIVITY\"") != std::string::npos) {
            g_ackLogged = true;
            Log("discord: Discord accepted the status (if friends don't see it: Discord's Activity Privacy settings)");
        }
        if (hdr[0] == 2) return false;   // CLOSE (e.g. unknown application ID): the reason is in the body
    }
}

void Disconnect() {
    if (g_pipe != INVALID_HANDLE_VALUE) CloseHandle(g_pipe);
    g_pipe = INVALID_HANDLE_VALUE;
}

bool Connect(const std::string& appId) {
    for (int i = 0; i < 10; ++i) {
        char name[64];
        std::snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", i);
        g_pipe = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (g_pipe == INVALID_HANDLE_VALUE) continue;
        if (Send(0, "{\"v\":1,\"client_id\":\"" + appId + "\"}")) {
            std::string reply;
            for (int w = 0; w < 30 && reply.empty(); ++w) {   // up to 3 s for READY
                Sleep(100);
                if (!Drain(&reply)) { Log("discord: refused: %s", reply.c_str()); Disconnect(); return false; }
            }
            if (reply.find("READY") != std::string::npos) { Log("discord: connected (pipe %d)", i); return true; }
            Log("discord: no answer from Discord on pipe %d", i);
        }
        Disconnect();
    }
    return false;
}

std::string Esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}

DWORD WINAPI DiscordThread(void*) {
    std::string appId;
    for (char c : g_cfg.discordAppId)
        if (c >= '0' && c <= '9') appId += c;
    std::string sent;
    DWORD lastSend = 0, lastTry = 0;
    int nonce = 0;
    while (g_run) {
        Sleep(500);
        DWORD now = GetTickCount();
        if (g_pipe == INVALID_HANDLE_VALUE) {
            if (now - lastTry < 15000 && lastTry) continue;   // Discord not running: try again every 15 s
            lastTry = now;
            if (!Connect(appId)) continue;
            sent.clear();
        }
        if (!Drain()) { Log("discord: disconnected"); Disconnect(); continue; }
        std::string details, state, tooltip, icon, iconText;
        long long since;
        {
            std::lock_guard<std::mutex> lk(g_mx);
            details = g_details; state = g_state; tooltip = g_tooltip; since = g_since;
            icon = g_icon; iconText = g_iconText;
        }
        std::string activity;
        if (g_enabled && !details.empty()) {
            activity = "{\"details\":\"" + Esc(details) + "\"";
            if (!state.empty()) activity += ",\"state\":\"" + Esc(state) + "\"";
            if (since) activity += ",\"timestamps\":{\"start\":" + std::to_string(since) + "}";
            // hover text: the logo has rider and bike ("James Stewart · Kawasaki 450cc"), the small icon the mod's
            // name and version ("Better MTX v1.5.0")
            const bool small = g_cfg.discordSmallIcons && !icon.empty();
            activity += ",\"assets\":{\"large_image\":\"logo\",\"large_text\":\"" +
                        Esc(tooltip.empty() ? std::string("MTX Mototrax") : tooltip) + "\"";
            if (small) activity += ",\"small_image\":\"" + Esc(icon) + "\",\"small_text\":\"" BMTX_NAME " v" MTXE_VERSION "\"";
            activity += "}}";
        } else {
            activity = "null";
        }
        if (activity == sent) continue;
        if (now - lastSend < 4000 && lastSend) continue;   // Discord's rate limit
        std::string msg = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId()) +
                          ",\"activity\":" + activity + "},\"nonce\":\"" + std::to_string(++nonce) + "\"}";
        if (!Send(1, msg)) { Log("discord: send failed, reconnecting"); Disconnect(); continue; }
        Log("discord: %s%s%s  [icon %s, hover \"%s\"]", details.empty() ? "(cleared)" : details.c_str(),
            state.empty() ? "" : " - ", state.c_str(), icon.empty() ? "-" : icon.c_str(),
            (tooltip.empty() ? iconText : tooltip).c_str());
        sent = activity;
        lastSend = now;
    }
    Disconnect();
    return 0;
}

}  // namespace

void DiscordStart() {
    if (!g_cfg.discordEnable) { Log("discord: off ([Discord] Enable=0)"); return; }
    std::string id;
    for (char c : g_cfg.discordAppId)
        if (c >= '0' && c <= '9') id += c;
    if (id.size() < 15) { Log("discord: no ApplicationID set in [Discord], Rich Presence off"); return; }
    for (size_t i = 0; i < sizeof kModes / sizeof kModes[0]; ++i) g_modeCrc[i] = Crc(kModes[i].mode);
    g_enabled = true;
    if (g_run.exchange(true)) return;
    if (HANDLE t = CreateThread(nullptr, 0, DiscordThread, nullptr, 0, nullptr)) CloseHandle(t);
}

void DiscordSetEnabled(bool on) { g_enabled = on; }

namespace {

// ---- what the player is doing (game thread) ------------------------------------------------------
// Rider profile (see bikecolor.cpp): skater module [[0x6D2C28]+0xDC], current profile index +0x34, profile
// *(module+0x14+i*4), info CStruct at profile+0xE4 with display_name, bike_display_name, bike_category.
// Race (static analysis, UpdateHUDRacePositions 0x5932B0): race manager [skate_mod+0x4B0], byte +4 = running,
// +0xC = riders, +0x2C = rider ids in race order (0x4EC760). Player 1 = [skate_mod+0x4D8] (vtable 0x61E720,
// byte +0x288 = local), id = [[skater+0x34C]+0x558] (0x4AD8A0). Lap component at skater+0x39C (vtable 0x61E4AC,
// type 0xFE32D46B, IncLapNumber 0x4D42C0): +0x24 state (2 = finished), +0x2C lap, +0x30 laps (0x4D4040).
struct ProfileRaw { char rider[64]; char bike[64]; uint32_t category, make; };
const uint32_t kDisplay = Crc("display_name"), kBike = Crc("bike_display_name"), kCat = Crc("bike_category"),
               kMake = Crc("bike_manufacturer");
struct RaceRaw { int pos, riders, lap, laps; bool finished, lapsKnown; };

bool ReadProfileRaw(ProfileRaw* p) {
    using GetText_t = bool(__fastcall*)(void*, void*, uint32_t, const char**, int);
    using GetChecksum_t = bool(__fastcall*)(void*, void*, uint32_t, uint32_t*, int);
    p->rider[0] = p->bike[0] = 0;
    p->category = p->make = 0;
    __try {
        uint8_t* game = *(uint8_t**)0x6D2C28;
        uint8_t* mod = game ? *(uint8_t**)(game + 0xDC) : nullptr;
        if (!mod) return false;
        int idx = *(int*)(mod + 0x34);
        if (idx < 0 || idx >= 64) return false;
        uint8_t* profile = *(uint8_t**)(mod + 0x14 + idx * 4);
        if (!profile) return false;
        void* cs = profile + 0xE4;
        const char* s = nullptr;
        if (((GetText_t)0x4113E0)(cs, nullptr, kDisplay, &s, 0) && s) strncpy_s(p->rider, s, _TRUNCATE);
        s = nullptr;
        if (((GetText_t)0x4113E0)(cs, nullptr, kBike, &s, 0) && s) strncpy_s(p->bike, s, _TRUNCATE);
        ((GetChecksum_t)0x411100)(cs, nullptr, kCat, &p->category, 0);
        ((GetChecksum_t)0x411100)(cs, nullptr, kMake, &p->make, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadRaceRaw(uint8_t* skate, RaceRaw* r) {
    *r = RaceRaw{0, 0, 0, 0, false, false};
    __try {
        uint8_t* rm = *(uint8_t**)(skate + 0x4B0);
        if (!rm || !rm[4]) return false;
        uint8_t* sk = *(uint8_t**)(skate + 0x4D8);
        if (!sk || *(uint32_t*)sk != 0x61E720 || !sk[0x288]) return false;
        uint8_t* sub = *(uint8_t**)(sk + 0x34C);
        if (!sub) return false;
        uint32_t id = *(uint32_t*)(sub + 0x558);
        int n = *(int*)(rm + 0xC);
        if (n <= 0 || n > 16) return false;
        for (int i = 0; i < n; ++i)
            if (*(uint32_t*)(rm + 0x2C + 4 * i) == id) r->pos = i + 1;
        r->riders = n;
        uint8_t* lc = *(uint8_t**)(sk + 0x39C);
        if (lc && *(uint32_t*)lc == 0x61E4AC && *(uint32_t*)(lc + 4) == 0xFE32D46B) {
            r->lap = *(int*)(lc + 0x2C);
            r->laps = *(int*)(lc + 0x30);
            r->finished = *(int*)(lc + 0x24) >= 2;
            r->lapsKnown = r->laps >= 1 && r->laps <= 8;
        }
        return r->pos > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Track type from the level structure (MotoXLevels.qb: the stadium cities are the Supercross rounds, the
// outdoor tracks Motocross, track_career_stats freestyle_stats = Freestyle).
const char* TrackType(uint32_t level) {
    static const char* kSx[] = {"level_Miami", "level_Phoenix", "level_Portland", "level_Denver", "level_Minneapolis",
                                "level_Atlanta", "level_SaintLouis", "level_Daytona"};
    static const char* kMx[] = {"level_BuddsCreek", "level_Broome", "level_Southwick", "level_Washougal", "level_Bayou",
                                "level_europe", "level_Hawaii", "level_Australia"};
    static const char* kFs[] = {"level_Freestyle_1", "level_Freestyle_2", "level_Freestyle_3", "level_Freestyle_4",
                                "level_Freestyle_5"};
    for (const char* n : kSx) if (IsLevel(level, n)) return "Supercross";
    for (const char* n : kMx) if (IsLevel(level, n)) return "Motocross";
    for (const char* n : kFs) if (IsLevel(level, n)) return "Freestyle";
    static const char* kFr[] = {"level_Compound", "level_Everglades", "level_RockQuarry", "level_Redwoods", "level_GhostTown"};
    for (const char* n : kFr) if (IsLevel(level, n)) return "Free ride";
    return nullptr;
}

// bike_manufacturer (MotoxSponsor.qb master_manufacturer_list)
const char* BikeMake(uint32_t make) {
    static const char* kMakes[][2] = {{"BikeHonda", "Honda"}, {"BikeKawasaki", "Kawasaki"}, {"BikeKTM", "KTM"},
                                      {"BikeSuzuki", "Suzuki"}, {"BikeYamaha", "Yamaha"}, {"BikeAdams", "Adams"}};
    for (auto& m : kMakes) if (Crc(m[0]) == make) return m[1];
    return nullptr;
}

const char* BikeClass(uint32_t category) {
    if (category == Crc("cc125")) return "125cc";
    if (category == Crc("cc250")) return "250cc";
    if (category == Crc("cc250f")) return "250cc";   // four-stroke classes, shown in cc like the rest (user)
    if (category == Crc("cc450f")) return "450cc";
    return nullptr;
}

// The class a bike races in (motox_career_bike_categories: category_class): the four-strokes ride with the
// two-strokes of the class below, 250F in the 125 class, 450F in the 250 class (the bike shop: "RMZ450 ·
// 250 Class").
const char* RaceClass(uint32_t category) {
    if (category == Crc("cc125") || category == Crc("cc250f")) return "125cc";
    if (category == Crc("cc250") || category == Crc("cc450f")) return "250cc";
    return nullptr;
}

std::string Ordinal(int n) {
    const char* suf = (n % 100 >= 11 && n % 100 <= 13) ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th";
    return std::to_string(n) + suf;
}

}  // namespace

// Menu the player is in, from MTXE_MenuTitle (game thread only, like DiscordPoll).
static std::string g_menuTitle;
static std::atomic<bool> g_menuOpen{false};   // for the speaker mixer thread

// Script CFunction, called from the menu scripts (hooks added by Setup, tools\menu_settings.py HOOKS):
//   MTXE_MenuTitle <...>                     in motox_create_julie_vmenu: title_text = the menu's title
//   MTXE_MenuTitle title_text = "Career PDA"   when the Career PDA opens
//   MTXE_MenuTitle mtxe_menu_closed          when a menu / the PDA is left
bool __cdecl MTXE_MenuTitle(void* params, void* /*script*/) {
    using GetText_t = bool(__fastcall*)(void*, void*, uint32_t, const char**, int);
    static const uint32_t kTitle = Crc("title_text");
    const char* s = nullptr;
    if (params && ((GetText_t)0x4113E0)(params, nullptr, kTitle, &s, 0) && s && *s) g_menuTitle.assign(s, strnlen(s, 60));
    else g_menuTitle.clear();
    g_menuOpen = !g_menuTitle.empty();
    SettingsMenuTitle(g_menuTitle);   // settings changes left behind with Start: apply them
    return true;
}
bool GameMenuOpen() { return g_menuOpen; }

// Game thread.
// Discord shows: MTX Mototrax / details / state, the logo's tooltip = rider and bike.
//   racing:  "Phoenix · Supercross 250cc"  /  "Career race · 3rd of 8 · Lap 2/3"
//   riding:  "Compound · Free ride"       /  "Free ride"
//   menus:   "In the menus"           /  the menu's title ("Game Options", "Career PDA" ...)
//   paddock: "Paddock"                /  the open menu, or "Getting ready"
// The paddock (the bike-and-rider scene between events): read here on the game thread, for the speaker mixer
// (its idling show bike is not the bike being ridden). Updated even with Discord off.
static std::atomic<bool> g_inPaddock{false};
bool GameInPaddock() { return g_inPaddock; }

void DiscordPoll() {
    SettingsPoll();
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last < 1000) return;
    last = now;
    {
        static const uint32_t kPaddock = Crc("MotoxPaddock");
        uint8_t* sk = *(uint8_t**)0x6D2C28;
        void* md = sk ? *(void**)(sk + 0xD0) : nullptr;
        g_inPaddock = md && ((uint32_t(__fastcall*)(void*, void*))0x47A620)(md, nullptr) == kPaddock;
    }
    if (!g_run) return;

    std::string details, state, tooltip;
    uint8_t* skate = *(uint8_t**)0x6D2C28;
    void* mode = skate ? *(void**)(skate + 0xD0) : nullptr;
    uint32_t modeName = mode ? ((uint32_t(__fastcall*)(void*, void*))0x47A620)(mode, nullptr) : 0;
    const ModeText* m = nullptr;
    for (size_t i = 0; i < sizeof kModes / sizeof kModes[0]; ++i)
        if (g_modeCrc[i] == modeName) m = &kModes[i];
    const bool paddock = m && modeName == g_modeCrc[0];
    const bool menus = GameInFrontEnd() && !paddock;

    // Rider and bike (logo tooltip): "Travis Pastrana · Honda CR250F (250cc)"
    ProfileRaw pr{};
    if (skate && ReadProfileRaw(&pr)) {
        tooltip = pr.rider;
        // "Honda CR125 (125cc)" with a model name, else "Kawasaki 450cc"; the make is not repeated
        std::string model = pr.bike, bike = model;
        const char* make = BikeMake(pr.make);
        if (make && model.compare(0, strlen(make), make) != 0) bike = model.empty() ? make : make + (" " + model);
        if (const char* c = BikeClass(pr.category))
            bike += bike.empty() ? std::string(c) : model.empty() ? std::string(" ") + c : std::string(" (") + c + ")";
        if (!bike.empty()) tooltip += (tooltip.empty() ? "" : " \xC2\xB7 ") + bike;
    }

    // Small icon: what the player is doing; a menu over the game (pause, results) shows as paused.
    auto TitleHas = [](const char* w) { return g_menuTitle.find(w) != std::string::npos; };
    std::string icon, iconText;
    const bool photo = m && !menus && PhotoActive();   // photo mode (from the pause menu): its own icon and line
    if (photo) { icon = "photo"; iconText = "Photo Mode"; }
    else if (TitleHas("PDA")) { icon = "pda"; iconText = "Career PDA"; }
    else if (menus || (paddock && !g_menuTitle.empty())) {
        if (TitleHas("Option") || TitleHas(BMTX_NAME) || TitleHas("MTX Enhanced")) { icon = "options"; iconText = "Options"; }
        else if (TitleHas("CAREER") || TitleHas("Career")) { icon = "career"; iconText = "Career"; }
        else { icon = "menu"; iconText = "In the menus"; }
    } else if (m && !g_menuTitle.empty()) { icon = "paused"; iconText = "Paused"; }
    else if (m) {
        icon = m->icon;
        iconText = m->iconText;
        // riding (racing, free ride, freestyle) on a known track: the track type's icon instead
        const std::string mi = m->icon;
        if (skate && (mi == "race" || mi == "freeride" || mi == "freestyle"))
            if (const char* type = TrackType(*(uint32_t*)(skate + 0x408))) {
                icon = !strcmp(type, "Supercross") ? "supercross" : !strcmp(type, "Motocross") ? "motocross"
                     : !strcmp(type, "Freestyle") ? "freestyle" : "freeride";
                iconText = type;
                if (mi == "race" && strcmp(type, "Supercross") && strcmp(type, "Motocross")) iconText += " race";
            }
    }

    RaceRaw rr{};
    bool racing = false;
    if (!skate || !mode) {
        details = "Starting up";
    } else if (menus) {
        details = "In the menus";
        state = g_menuTitle;
    } else if (paddock) {
        details = "Paddock";
        state = g_menuTitle.empty() ? "Getting ready" : g_menuTitle;
    } else {
        const char* activity = m ? m->text : "Riding";
        // place, lap and class only in races: the game keeps a race running in free ride and freestyle too
        // (career free ride reported "1st of 5 · Lap 1/3")
        const std::string mi = m ? m->icon : "";
        const bool raceMode = mi == "race" || mi == "series" || mi == "multiplayer" || mi == "online";
        // Line 2: where, what kind of track and, in a race, its class (the race class of the player's bike):
        // "Minneapolis · Supercross 250cc"
        std::string track = m && m->track && g_cfg.discordShowTrack ? LevelName(skate) : std::string();
        if (!track.empty()) {
            details = track;
            const char* type = TrackType(*(uint32_t*)(skate + 0x408));
            if (type) details += std::string(" \xC2\xB7 ") + type;
            if (const char* cls = raceMode ? RaceClass(pr.category) : nullptr)
                details += (type ? std::string(" ") : std::string(" \xC2\xB7 ")) + cls;
        } else {
            details = activity;
        }
        // Line 3: the activity, and in a race the place and lap: "Career race · 3rd of 8 · Lap 2/3"
        state = track.empty() ? std::string() : activity;
        racing = raceMode && ReadRaceRaw(skate, &rr);
        if (racing) {
            std::string pos = (rr.finished ? "Finished " : "") + Ordinal(rr.pos) + " of " + std::to_string(rr.riders);
            if (rr.lapsKnown && !rr.finished)
                pos += " \xC2\xB7 Lap " + std::to_string(std::clamp(rr.lap, 1, rr.laps)) + "/" + std::to_string(rr.laps);
            state += (state.empty() ? "" : " \xC2\xB7 ") + pos;
        }
        const std::string over = photo ? std::string("Photo Mode") : g_menuTitle;   // "Paused", results ...
        if (!over.empty()) state += (state.empty() ? "" : " \xC2\xB7 ") + over;
    }

    // Timer: restarts with a new place (menus, paddock, a track) and when a race starts (race time).
    static std::string lastDetails;
    static bool wasRacing = false;
    std::lock_guard<std::mutex> lk(g_mx);
    if (details != lastDetails || (racing && !wasRacing)) g_since = Now();
    lastDetails = details;
    wasRacing = racing;
    g_details = details;
    g_state = state;
    g_tooltip = tooltip;
    static std::string testSeen;
    if (g_test.on && testSeen != details + "|" + state + "|" + icon) {   // background tests send nothing
        testSeen = details + "|" + state + "|" + icon;
        Log("discord (test, not sent): %s | %s | icon %s", details.c_str(), state.c_str(), icon.c_str());
    }
    g_icon = icon;
    g_iconText = iconText;
}
void DiscordStop() { g_run = false; }
