// Better MTX setup (until 1.2.0 "MTX Enhanced"): installs the plugin files and patches the player's own
// MTX Mototrax copy. Replaces an MTX Enhanced install (MTXEnhanced.asi; its settings are taken over).
//   BetterMTX-Setup.exe [install|uninstall] [game folder] [/quiet] [/disc:<iso> ...] [/noreg /noshortcuts (testing)]
//   /disc:<iso>: add the console extras from this disc image of MTX Mototrax for PS2, Xbox or PSP (psp_import.h)
// Patches (each verified by SHA-256, original kept as *.mtxe-backup):
//   MTX.exe  -> Large Address Aware flag (+ PE checksum)                 (any build; flag is generic)
//   qb.pre   -> brighter menu palette (MotoxGenericVmenu.qb colours x1.33, only if that script is the 2004 one)
//               + Game/UI Brightness sliders in Display Options. Known files are verified by full hash; modded
//               builds (e.g. MTX PRO) are patched by content and the result's hash kept in qb.pre.mtxe-patched.
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <commdlg.h>
#include <opus.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "menu_block.h"
#include "settings_block.h"
#include "../src/config.h"   // the plugin's own settings code: Setup writes the same file the game reads
#include "../src/names.h"
#include "../src/pad_backup.h"

// The settings code logs through the plugin's Log(); Setup reports results itself.
void Log(const char*, ...) {}

namespace {

const char* kVersion = "1.6.0";
const char* kExeOrig = "01fe3db57a64097185fb8991954ef8021971a8d74bd2e259e35869dd126abd21";
const char* kExeLaa = "36dafab235753363b4746626e42cbda0402ddca3977cb2ccd97482af8c29bf20";
const char* kQbOrig = "a8700d598a024f792a72c5b004684cd2189eea20f25304b17e83478f556ea3be";
const char* kQbBright = "8c764866158f01276da1d28f9828df5565d69a54e9ec64ef42944a4135cd8de9";   // 1.0 menus only
const char* kQbFull = "b8a1474b9b131625a53a5c6ca2963b0f527c80322af090b4c4eb1580002d0d44";     // + brightness sliders (1.1)
// The retail 2004 data (compressed archive; the v0.1 community data above is a rebuilt copy).
const char* kQbRetail = "a4b258867eb4ff6950d3b3a4156388c519828996e0ba7a795370cfca6e15c189";
const char* kQbRetailFull = "3cd6129d8f028990e296fa911cedb6ff7b16ab94a0bfd6d2d169b9553d9b8be2";   // retail + all, native FPS Limit / VSync
const char* kQbRetailBeforeFps = "e3cca16c6a717e8a316151dc27128f45ce106a5086d8156fed8fe6de8966d1e7";
const char* kQbFull2 = "3d6d2c29b0d9b959bba309220de36d369423b5b8f398872b177d19a2d0d3ee20";    // legacy known result before native FPS rows
// 1.7 test builds: before Steering > Mouse, and the team's 1.7.0-pre1 (without Supersampling and Sharpening)
const char* const kQb17Tests[] = {"42a4ab92245cfbd16784ede71bd4b4c0333d3e122be55bf61760fb426f86a34d", "7cb2b8286a7002ed8b92a584862a4d0bd7a68d7a7fc20c2a7c222460bd57148c",
                                  "51d3b1f8a8784992dfff2b005d059651255ea5a4aa8ff1378ea7170f6b8fa081", "058c883817e8700d19cc3fb4410af65db18a27264c9d107d38fbfc31d950b672"};
// 1.6.0 results (uninstall knows them as ours; install updates the page)
const char* kQbFull2V160 = "da05fbddcad31de32238b4abe232f5d34c2a161c309f16215465c61664640477";
const char* kQbRetailFullV160 = "1b40868670db33e5fc5b7e6b6c0a386a6961933daf137612a77afddb908cd009";
// 1.5.0 / 1.5.1 results (uninstall knows them as ours; install updates the page)
const char* kQbFull2V150 = "b48d99760acd285e04745e44cb5f7d06c10d50905a6f85442db456cf192a0caf";
const char* kQbRetailFullV150 = "3df85d606797eedf41da7bec2e05b16002a38b505e7566342ae34dcdd51a2be9";
// 1.4.1 / 1.5.0 test build results (Steering, Gyro Sensitivity; uninstall knows them as ours; install updates the page)
const char* kQbFull2V141 = "641a603c4dd39e834d33ef6c19be99a4e37645cd66cdec6efdcfe8301df0001f";
const char* kQbRetailFullV141 = "7ea0317906a9ce0ce94fd7c86e0fc5c68eef0e5b7eae42ad3b82e5f41d79c265";
// 1.5.0 test build with the first photo mode (pause menu item only)
const char* kQbFull2V150t = "fbd1e0e850cc0b61905a891fd11c29e91163efa97acc0444dfb682e540f79c72";
const char* kQbRetailFullV150t = "a6d47add60eeb76fb4b1d7cf56a3af78ba48a95ada71a48b18782bd4066d65a1";
const char* kQbFull2V150t2 = "4b2ab4061d820b9d58f1e6109d61781463861e27b7640df7c28a70bee89f39cf";   // 1.5 test build 2
const char* kQbRetailFullV150t2 = "28f8437f715af57b2cf4a6ba9fa501c8f931825ed326c7be3e09f9d934a7cdb8";
const char* kQbFull2V150t3 = "ed6d8332017bf7c5f8fc5b20f39e719da408b4f91c63cbe97adba3c0d45a8241";   // 1.5 test build 3
const char* kQbRetailFullV150t3 = "257e3bb1df8bd7f9ceb8aa3ca10f56d887c5f1c644ea019226ea9d4e3f2d903a";
// 1.3.2 / 1.4.0 results (uninstall knows them as ours; install updates the page)
const char* kQbFull2V14 = "a1d3235f8eccad4744c8114e532195d0bb75c122c13d8927cda149fbe862ec6d";
const char* kQbRetailFullV14 = "f662254d89670311365a2ae106ae2289a2a34d480ef4e22d895836b0e0c4f6d0";
// 1.3.0 / 1.3.1 results (uninstall knows them as ours; install updates the page)
const char* kQbFull2V13 = "974ccf6c90e026c1a772b6a50a8dae08731ae3b799fab2f3ef9ced8154889cc9";
const char* kQbRetailFullV13 = "b2221f149313a26c5a0d21d4c262774baaee77be67823604a7a43c9c91a2ffec";
// The same two results from 1.2 (no Window Size): still ours when uninstalling; an install updates them.
const char* kQbFull2V12 = "d0e7850d462f1fd6b52b4597ac37267f7e590ba79eb92bee30a3182340e4e2c9";
const char* kQbRetailFullV12 = "89bbe9c8836a59e7c5127f9904662a62f61fc65b2a549d1f97a161ba2855941b";
// The same two results from before the rename (menu item "MTX Enhanced"): still ours when uninstalling.
const char* kQbFull2Old = "68708a406ec55e30413cbb1ea5413b3f0896cb9ab5b81c69978630292fba6904";
const char* kQbRetailFullOld = "1d8bdd53e2d3062eee3c80aced97b2aaea7016ff8436d929c20522422af2a909";
// scripts\MotoX\MotoxGenericVmenu.qb (decompressed) as shipped in 2004; also unchanged in MTX PRO 1.0's qb.pre.
const char* kGenericVmenuOrig = "c7c04ba4d26bfc65f3a3555b8d30e41eb7ad78e2267e77458bdec2b4b75a7a8e";
// AlphaYellow's MTX Mototrax Widescreen Fix v1.2 (MIT, github.com/alphayellow1/AlphaYellowWidescreenFixes, release
// "mtxmototrax"): renders at the screen's resolution and widens the field of view. Shipped in the zip since 1.3.0. Its
// settings file is not in the zip, so extracting never overwrites a player's own: setup writes the release's default
// (Width/Height 0 = the desktop resolution) when there is none, and the fix stays when Better MTX is uninstalled.
#define kWsFix "MTXMototraxWidescreenFix"
const char* kWsFixIni = "[WidescreenFix]\r\nEnabled=true\r\n\r\n[Settings]\r\nWidth=0\r\nHeight=0\r\nFOVFactor=1.0\r\n";
const char* kPayload[] = {BMTX_FILE ".asi", "SDL3.dll", "winmm.dll", kWsFix ".asi"};
const char* kSettingsKey = "Software\\Aspyr Media\\MTX: MotoTrax\\Settings";

bool g_quiet = false;
bool g_noReg = false;   // /noreg: leave the registry alone (testing)
bool g_elevated = false; // /elevated: this is the relaunched administrator copy; never relaunch again
int g_errors = 0;

// ---- console output ----------------------------------------------------------------------------------------------
// In a console window: colours, a banner and aligned status rows ("  label: text" lines become icon + label column +
// text). Redirected (pipes, tests) or on a console without VT support: plain text as before.
bool g_fancy = false;
UINT g_oldCp = 0;
DWORD g_oldMode = 0;
HANDLE g_out = nullptr;
std::string g_lastLabel;

#define C_RESET "\x1b[0m"
#define C_BOLD "\x1b[1m"
#define C_DIM "\x1b[38;5;245m"
#define C_BRAND "\x1b[38;2;255;200;0m"   // the DualShock 4 lightbar yellow
#define C_OK "\x1b[38;2;80;220;120m"
#define C_WARN "\x1b[38;2;255;170;40m"
#define C_ERR "\x1b[38;2;255;85;85m"
#define C_INFO "\x1b[38;2;110;190;255m"

void ConsoleRestore() {
    if (g_oldCp) SetConsoleOutputCP(g_oldCp);
    if (g_out && g_oldMode) SetConsoleMode(g_out, g_oldMode);
}
void ConsoleInit(const char* title) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    char force[4] = {};
    if (GetEnvironmentVariableA("BMTX_SETUP_COLOR", force, sizeof force) && force[0] == '1') {   // previews (piped)
        g_fancy = true;
        return;
    }
    DWORD mode = 0;
    if (g_out && GetConsoleMode(g_out, &mode)) {   // a real console (not redirected)
        SetConsoleTitleA(title);
        if (SetConsoleMode(g_out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
            g_oldMode = mode;
            g_oldCp = GetConsoleOutputCP();
            SetConsoleOutputCP(CP_UTF8);
            g_fancy = true;
            std::atexit(ConsoleRestore);
        }
    }
}
// Visible width of a UTF-8 string without escape sequences.
size_t Width(const std::string& s) {
    size_t w = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\x1b') { while (i < s.size() && s[i] != 'm') ++i; continue; }
        if (((unsigned char)s[i] & 0xC0) != 0x80) ++w;
    }
    return w;
}
bool Has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }
std::string Rule(int n, const char* piece = "\u2500") { std::string s; for (int i = 0; i < n; ++i) s += piece; return s; }

constexpr int kBoxInner = 58;   // width inside the banner and the closing box
bool g_section = false;        // a step tree is open (closed by the next heading or the end)

// A rounded box: optional title in the top edge, then lines (may hold colour codes).
void Box(const char* colour, const std::string& title, const std::vector<std::string>& lines) {
    std::string top = title.empty() ? Rule(kBoxInner) : "\u2500 " + title + " " + Rule(kBoxInner - 3 - (int)Width(title));
    std::printf("   %s\u256D%s\u256E" C_RESET "\n", colour, top.c_str());
    for (const std::string& l : lines) {
        const int pad = kBoxInner - 2 - (int)Width(l);
        std::printf("   %s\u2502" C_RESET "  %s%*s%s\u2502" C_RESET "\n", colour, l.c_str(), pad > 0 ? pad : 0, "", colour);
    }
    std::printf("   %s\u2570%s\u256F" C_RESET "\n", colour, Rule(kBoxInner).c_str());
}

void Banner(const char* mode) {
    if (!g_fancy) { std::printf(BMTX_NAME " %s setup, by steb-git (https://github.com/steb-git/better-mtx)\n\n", kVersion); return; }
    const std::string title = C_BRAND C_BOLD "B E T T E R   M T X" C_RESET, ver = C_DIM "v" + std::string(kVersion) + C_RESET;
    std::printf("\n");
    Box(C_BRAND, "", {title + std::string(kBoxInner - 4 - Width(title) - Width(ver), ' ') + ver,
                      std::string("for MTX Mototrax PC  " C_DIM "\u00B7" C_RESET "  ") + mode, "",
                      C_DIM "by " C_RESET "steb-git" C_DIM "  \u00B7  https://github.com/steb-git/better-mtx" C_RESET});
    std::printf("\n");
}

// A few seconds before any file is touched, so the player can still close the window to cancel.
void Countdown(const std::string& mode, const std::string& game) {
    const char* what = mode == "install" ? "Installing into" : "Removing from";
    for (int s = 3; s > 0; --s) {
        if (g_fancy)
            std::printf("\r\x1b[2K   " C_DIM "%s " C_RESET "%s" C_DIM " in " C_RESET C_BOLD "%d" C_RESET C_DIM "  (close this window to cancel)" C_RESET,
                        what, game.c_str(), s);
        else
            std::printf("\r%s %s in %d (close this window to cancel)  ", what, game.c_str(), s);
        std::fflush(stdout);
        Sleep(1000);
    }
    std::printf(g_fancy ? "\r\x1b[2K" : "\n");
    std::fflush(stdout);
}
void CloseSection() {
    if (g_fancy && g_section) std::printf("   " C_DIM "\u2570\u2500" C_RESET "\n");
    g_section = false;
}

// One step: "├─ word  label           text". word = done / ok / note / warn / fail.
void Row(const char* colour, const char* word, const std::string& label, const std::string& text) {
    if (!g_section) { std::printf("   " C_DIM "\u2502" C_RESET "\n"); g_section = true; }
    std::printf("   " C_DIM "\u251C\u2500" C_RESET " %s%-4s" C_RESET "  ", colour, word);
    if (!label.empty()) std::printf(C_BOLD "%-14s" C_RESET "  ", label.c_str());
    std::printf("%s\n", text.c_str());
}

void Print(bool error, std::string t) {
    if (!g_fancy) { std::printf(error ? "  ERROR: %s\n" : "%s\n", t.c_str()); return; }
    if (error) {
        if (!t.empty()) t[0] = (char)toupper((unsigned char)t[0]);
        Row(C_ERR, "fail", "", C_ERR + t + C_RESET);
        g_lastLabel.clear();
        return;
    }
    if (t.rfind("    ", 0) == 0) {   // continuation of the row above, under its text
        std::printf("   " C_DIM "\u2502" C_RESET "        %*s" C_DIM "%s" C_RESET "\n", g_lastLabel.empty() ? 0 : 16, "", t.c_str() + 4);
        return;
    }
    if (t.rfind("  ", 0) != 0) {   // a heading: "Installing X into <folder>" -> heading + folder
        if (g_section) { CloseSection(); std::printf("\n"); }
        size_t at = t.find(" into ");
        if (at == std::string::npos) at = t.find(" from ");
        if (at != std::string::npos && t.find(":\\", at) != std::string::npos)
            std::printf("   " C_BOLD "%s" C_RESET "\n   " C_DIM "%s" C_RESET "\n", t.substr(0, at).c_str(),
                        t.substr(t.find(' ', at + 1) + 1).c_str());
        else
            std::printf("   " C_BOLD "%s" C_RESET "\n", t.c_str());
        g_lastLabel.clear();
        return;
    }
    t = t.substr(2);
    // what happened: a problem, nothing to do, a hint, or a change
    const char* colour = C_OK;
    const char* word = "done";
    if (Has(t, "not recognised") || Has(t, "skipped") || Has(t, "could not") || Has(t, "unrecognised") ||
        Has(t, "not the known") || Has(t, "changed after") || Has(t, "older settings page")) {
        colour = C_WARN; word = "warn";
    } else if (Has(t, "already") || Has(t, " kept") || Has(t, "present") || Has(t, "left in place") || Has(t, "original 2004")) {
        colour = C_DIM; word = "ok";
    } else if (t.rfind("window mode:", 0) == 0 || Has(t, "only on the PSP disc")) {
        colour = C_INFO; word = "note";
    }
    std::string label, text = t;
    for (const char* l : {"MTX.exe", "qb.pre", "widescreen fix", "settings", "window mode", "shortcuts", "disc", "race tracks", "songs", "console extras"})
        if (t.rfind(std::string(l) + ": ", 0) == 0) { label = l; text = t.substr(label.size() + 2); }
    if (!label.empty()) {
        const bool same = label == g_lastLabel;
        g_lastLabel = label;
        Row(colour, word, same ? std::string(14, ' ') : label, text);
    } else {
        g_lastLabel.clear();
        Row(colour, word, "", text);
    }
}
void Say(const char* fmt, ...) {
    char buf[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    Print(false, buf);
}
void Fail(const char* fmt, ...) {
    ++g_errors;
    char buf[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    Print(true, buf);
}

// The closing lines and "Press Enter to close".
void Finish(const std::string& mode) {
    if (!g_fancy) {
        std::printf("\n%s\n", g_errors ? "Finished with errors (see above)." :
                    mode != "install" ? BMTX_NAME " removed." :
                    "Done. Start the game normally. Change the settings in the game under Options > " BMTX_NAME "\n"
                    "(they are saved to " BMTX_FILE ".ini, shown above). See README.txt for details.");
        if (!g_quiet) { std::printf("Press Enter to close."); std::getchar(); }
        return;
    }
    CloseSection();
    std::printf("\n");
    if (g_errors) {
        Box(C_ERR, std::to_string(g_errors) + (g_errors == 1 ? " problem" : " problems"),
            {"Setup could not finish: see the " C_ERR "fail" C_RESET " lines above.",
             "Fix that, then run setup again."});
    } else if (mode != "install") {
        Box(C_OK, BMTX_NAME " removed", {"The game files it changed are restored (see above)."});
    } else {
        Box(C_OK, "All done", {"Play from the " C_BOLD "Better MTX Mototrax" C_RESET " shortcut, or MTX.exe",
                               "Settings are in the game: " C_BOLD "Options > " BMTX_NAME C_RESET,
                               "More help in " C_BOLD "README.txt" C_RESET});
    }
    if (!g_quiet) { std::printf("\n   " C_DIM "Press Enter to close..." C_RESET); std::getchar(); }
    std::printf("\n");
}

using Bytes = std::vector<uint8_t>;

bool Exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool ReadFileAll(const std::string& p, Bytes& out) {
    HANDLE h = CreateFileA(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    GetFileSizeEx(h, &sz);
    out.resize((size_t)sz.QuadPart);
    DWORD n = 0;
    bool ok = !out.size() || (ReadFile(h, out.data(), (DWORD)out.size(), &n, nullptr) && n == out.size());
    CloseHandle(h);
    return ok;
}

std::string ErrText(DWORD e) {
    char buf[256] = {};
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, buf, sizeof buf, nullptr);
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '.')) s.pop_back();
    return s + " (" + std::to_string(e) + ")";
}

// Files copied off a CD are often read-only, which stops them being replaced.
void ClearReadOnly(const std::string& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesA(p.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
}

DWORD g_lastErr = 0;

// Write via a temp file + rename so a failure never leaves a half-written game file.
bool WriteFileAll(const std::string& p, const Bytes& data) {
    std::string tmp = p + ".mtxe-tmp";
    HANDLE h = CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { g_lastErr = GetLastError(); return false; }
    DWORD n = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
    ok = FlushFileBuffers(h) && ok;
    if (!ok) g_lastErr = GetLastError();
    CloseHandle(h);
    if (ok) {
        ClearReadOnly(p);
        ok = MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!ok) g_lastErr = GetLastError();
    }
    if (!ok) DeleteFileA(tmp.c_str());
    return ok;
}

std::string Sha256(const Bytes& d) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    uint8_t out[32] = {};
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    BCryptHashData(h, (PUCHAR)d.data(), (ULONG)d.size(), 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(alg, 0);
    char s[65];
    for (int i = 0; i < 32; ++i) std::snprintf(s + 2 * i, 3, "%02x", out[i]);
    return s;
}

std::string Dir(const std::string& path) { return path.substr(0, path.find_last_of("\\/")); }

// ---- MTX.exe: Large Address Aware -------------------------------------------------------------
uint32_t PeChecksum(Bytes& b, size_t sumOff) {
    std::memset(&b[sumOff], 0, 4);
    uint64_t s = 0;
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        s += (uint16_t)(b[i] | b[i + 1] << 8);
        s = (s & 0xFFFF) + (s >> 16);
    }
    if (b.size() & 1) { s += b.back(); s = (s & 0xFFFF) + (s >> 16); }
    s = (s & 0xFFFF) + (s >> 16);
    return (uint32_t)(s + b.size());
}

// Called only right before patching an unpatched file, so the current file is the one to keep. An older
// backup (from an earlier install, before the player swapped the file) is replaced.
bool Backup(const std::string& path, const Bytes& data) {
    std::string bak = path + ".mtxe-backup";
    Bytes old;
    if (Exists(bak) && ReadFileAll(bak, old) && old == data) return true;
    if (!WriteFileAll(bak, data)) { Fail("could not back up %s: %s", path.c_str(), ErrText(g_lastErr).c_str()); return false; }
    return true;
}

void PatchExe(const std::string& game) {
    std::string path = game + "\\MTX.exe";
    Bytes b;
    if (!ReadFileAll(path, b)) { Fail("cannot read MTX.exe"); return; }
    std::string h = Sha256(b);
    if (b.size() < 0x200 || b[0] != 'M' || b[1] != 'Z') { Fail("MTX.exe is not a valid program"); return; }
    size_t pe = *(uint32_t*)&b[0x3C];
    if (pe > b.size() || b.size() - pe < 0x60 || std::memcmp(&b[pe], "PE\0\0", 4)) { Fail("MTX.exe has no PE header"); return; }
    uint16_t& ch = *(uint16_t*)&b[pe + 22];
    if (ch & IMAGE_FILE_LARGE_ADDRESS_AWARE) { Say("  MTX.exe: 4 GB memory patch already applied"); return; }
    if (h != kExeOrig) Say("  MTX.exe: not the known 2004 Aspyr build; applying the generic 4 GB flag anyway");
    if (!Backup(path, b)) return;
    ch |= IMAGE_FILE_LARGE_ADDRESS_AWARE;
    size_t sumOff = pe + 24 + 64;
    uint32_t sum = PeChecksum(b, sumOff);
    std::memcpy(&b[sumOff], &sum, 4);
    if (!WriteFileAll(path, b)) { Fail("cannot write MTX.exe: %s", ErrText(g_lastErr).c_str()); return; }
    if (h == kExeOrig && Sha256(b) != kExeLaa) Fail("MTX.exe result does not match the expected patch");
    else Say("  MTX.exe: 4 GB memory patch applied (backup: MTX.exe.mtxe-backup)");
}

// ---- qb.pre: menu brightness --------------------------------------------------------------------
struct PreEntry { uint32_t size, csize, crc; std::string name; Bytes raw; };

Bytes Lzss(const uint8_t* src, size_t n, size_t outSize) {
    const int N = 4096, F = 18, TH = 2;
    std::vector<uint8_t> ring(N, 0);
    int r = N - F;
    Bytes out;
    out.reserve(std::min(outSize, n * 9 + 18));   // two bytes give 18 at most, whatever size the file claims
    size_t i = 0;
    unsigned flags = 0;
    while (out.size() < outSize && i < n) {
        flags >>= 1;
        if (!(flags & 0x100)) { flags = src[i++] | 0xFF00; }
        if (flags & 1) {
            if (i >= n) break;
            uint8_t c = src[i++];
            out.push_back(c); ring[r] = c; r = (r + 1) & (N - 1);
        } else {
            if (i + 1 >= n) break;
            int lo = src[i], hi = src[i + 1];
            i += 2;
            int pos = lo | ((hi & 0xF0) << 4), len = (hi & 0x0F) + TH + 1;
            for (int k = 0; k < len; ++k) {
                uint8_t c = ring[(pos + k) & (N - 1)];
                out.push_back(c); ring[r] = c; r = (r + 1) & (N - 1);
            }
        }
    }
    out.resize(std::min(out.size(), outSize));
    return out;
}

bool ParsePre(const Bytes& b, uint16_t& ver, std::vector<PreEntry>& es) {
    if (b.size() < 12 || *(uint16_t*)&b[6] != 0xABCD) return false;
    ver = *(uint16_t*)&b[4];
    uint32_t count = *(uint32_t*)&b[8];
    size_t off = 12;
    for (uint32_t i = 0; i < count; ++i) {
        if (off + 16 > b.size()) return false;
        PreEntry e;
        e.size = *(uint32_t*)&b[off]; e.csize = *(uint32_t*)&b[off + 4];
        uint32_t nlen = *(uint32_t*)&b[off + 8];
        e.crc = *(uint32_t*)&b[off + 12];
        off += 16;
        if (nlen > b.size() - off) return false;   // (not off + nlen: that can go round past 4 GB)
        e.name.assign((const char*)&b[off], strnlen((const char*)&b[off], nlen));
        off += nlen;
        uint32_t stored = e.csize ? e.csize : e.size;
        if (stored > b.size() - off) return false;
        e.raw.assign(b.begin() + off, b.begin() + off + stored);
        off += (stored + 3) & ~3u;
        es.push_back(std::move(e));
    }
    return true;
}

Bytes BuildPre(uint16_t ver, const std::vector<PreEntry>& es) {
    Bytes body;
    auto put32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) body.push_back((uint8_t)(v >> (8 * k))); };
    for (auto& e : es) {
        Bytes nm(e.name.begin(), e.name.end());
        nm.push_back(0);
        while (nm.size() % 4) nm.push_back(0);
        put32(e.size); put32(e.csize); put32((uint32_t)nm.size()); put32(e.crc);
        body.insert(body.end(), nm.begin(), nm.end());
        body.insert(body.end(), e.raw.begin(), e.raw.end());
        while (body.size() % 4) body.push_back(0);
    }
    Bytes out(12);
    *(uint32_t*)&out[0] = (uint32_t)(12 + body.size());
    *(uint16_t*)&out[4] = ver;
    *(uint16_t*)&out[6] = 0xABCD;
    *(uint32_t*)&out[8] = (uint32_t)es.size();
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Scale <motox_menu_*> = [ r g b a ] palette entries (PS2 scale: 128 = full) by 1.33, in place.
int BrightenQb(Bytes& b) {
    std::map<uint32_t, std::string> names;   // 0x2B name-table entries: 2B <crc> <name>\0
    for (size_t j = 0; j + 6 <= b.size(); ++j) {
        if (b[j] != 0x2B) continue;
        size_t k = j + 5;
        while (k < b.size() && b[k]) ++k;
        if (k >= b.size() || k == j + 5) continue;
        bool printable = true;
        for (size_t q = j + 5; q < k; ++q) printable &= b[q] >= 32 && b[q] < 127;
        if (printable) names[*(uint32_t*)&b[j + 1]] = std::string((const char*)&b[j + 5], k - (j + 5));
    }
    int n = 0;
    size_t i = 0;
    for (;;) {
        auto it = std::search(b.begin() + i, b.end(), "\x07\x05\x17", "\x07\x05\x17" + 3);
        if (it == b.end()) break;
        i = it - b.begin();
        size_t crcAt = i - 4;
        if (i < 5 || b[crcAt - 1] != 0x16) { ++i; continue; }
        auto nm = names.find(*(uint32_t*)&b[crcAt]);
        size_t p = i + 2;
        std::vector<size_t> offs;
        while (p + 5 <= b.size() && b[p] == 0x17 && offs.size() < 5) { offs.push_back(p + 1); p += 5; }
        if (nm != names.end() && nm->second.rfind("motox_menu_", 0) == 0 && offs.size() == 4 && p < b.size() && b[p] == 0x06) {
            for (int c = 0; c < 3; ++c) {
                int32_t v = *(int32_t*)&b[offs[c]];
                v = std::min<int32_t>(128, (int32_t)std::lround(v * 1.33));   // matches the original tool's output (verified by hash below)
                *(int32_t*)&b[offs[c]] = v;
            }
            ++n;
        }
        i = p;
    }
    return n;
}

// The menu item block that ends the Split Screen item and starts the next one ('Done'):
// 28 01 = end of the Split Screen block + EOL, then motox_add_item_to_julie_vmenu. Found by content, so it works on
// rebuilt qb.pre files (e.g. MTX PRO, where the script moved: 0x42F3 in the 2004 file, 0x43BE in PRO 1.0).
size_t FindSliderAnchor(const Bytes& qb) {
    static const uint8_t kSplit[] = {'S', 'p', 'l', 'i', 't', ' ', 'S', 'c', 'r', 'e', 'e', 'n', 0};
    static const uint8_t kAnchor[] = {0x28, 0x01, 0x16, 0x7F, 0x81, 0xCF, 0xB3};   // ... motox_add_item_to_julie_vmenu
    static const uint8_t kDone[] = {'D', 'o', 'n', 'e', 0};
    auto hud = std::search(qb.begin(), qb.end(), std::begin(kSplit), std::end(kSplit));
    if (hud == qb.end() || std::search(hud + 1, qb.end(), std::begin(kSplit), std::end(kSplit)) != qb.end()) return 0;
    auto a = std::search(hud, qb.end(), std::begin(kAnchor), std::end(kAnchor));
    if (a == qb.end() || a - hud > 0x200) return 0;
    auto done = std::search(a, qb.end(), std::begin(kDone), std::end(kDone));   // the next item is 'Done'
    if (done == qb.end() || done - a > 0x40) return 0;
    return (size_t)(a - qb.begin()) + 2;
}

// Add the Game/UI Brightness items to motox_create_hud_options_menu (see tools\menu_sliders.py).
bool AddMenuSliders(Bytes& qb) {
    if (qb.empty() || qb.back() != 0) return false;
    if (std::search(qb.begin(), qb.end(), kMenuBlock, kMenuBlock + sizeof kMenuBlock) != qb.end()) return false;
    const size_t at = FindSliderAnchor(qb);
    if (!at) return false;
    Bytes out(qb.begin(), qb.begin() + at);
    out.insert(out.end(), kMenuBlock, kMenuBlock + sizeof kMenuBlock);
    out.insert(out.end(), qb.begin() + at, qb.end() - 1);
    out.insert(out.end(), kMenuNames, kMenuNames + sizeof kMenuNames);
    out.push_back(0);
    qb.swap(out);
    return true;
}

// Add Options > Better MTX (see tools\menu_settings.py): the Options item right after Sound Options, and the
// pages themselves (lists, items, help bar, create scripts) at the end of MotoxMenusMain.qb. Found by content.
bool HasSettingsPage(const Bytes& qb);
bool AddSettingsPage(Bytes& qb) {
    if (qb.empty() || qb.back() != 0) return false;
    if (HasSettingsPage(qb)) return false;
    auto a = std::search(qb.begin(), qb.end(), kSettingsAnchor, kSettingsAnchor + sizeof kSettingsAnchor);
    if (a == qb.end()) return false;
    if (std::search(a + 1, qb.end(), kSettingsAnchor, kSettingsAnchor + sizeof kSettingsAnchor) != qb.end()) return false;
    const size_t at = (size_t)(a - qb.begin()) + sizeof kSettingsAnchor;
    Bytes out(qb.begin(), qb.begin() + at);
    out.insert(out.end(), kSettingsItem, kSettingsItem + sizeof kSettingsItem);
    out.insert(out.end(), qb.begin() + at, qb.end() - 1);
    out.insert(out.end(), kSettingsDefs, kSettingsDefs + sizeof kSettingsDefs);
    out.insert(out.end(), kSettingsNames, kSettingsNames + sizeof kSettingsNames);
    out.push_back(0);
    qb.swap(out);
    return true;
}
// The Options item: this version's, or one from before the renames ("MTX Enhanced" until 1.2.0, "Better MTX" until 1.5).
bool HasSettingsPage(const Bytes& qb) {
    return std::search(qb.begin(), qb.end(), kSettingsItem, kSettingsItem + sizeof kSettingsItem) != qb.end() ||
           std::search(qb.begin(), qb.end(), kSettingsItemOld, kSettingsItemOld + sizeof kSettingsItemOld) != qb.end() ||
           std::search(qb.begin(), qb.end(), kSettingsItemOld2, kSettingsItemOld2 + sizeof kSettingsItemOld2) != qb.end();
}

// An older version's pages in a script that comes without its original: MTX PRO ships its data with 1.6's in it (2026-12-29). They are one block from the
// first of our lists to the names at the file's end; this version's take its place. Only when every script in it is ours: else nothing is touched.
bool ReplaceSettingsPage(Bytes& qb) {
    constexpr size_t kHead = 12;   // the first list's name, the same in every version
    auto a = std::search(qb.begin(), qb.end(), kSettingsDefs, kSettingsDefs + kHead);
    if (a == qb.end() || std::search(a + 1, qb.end(), kSettingsDefs, kSettingsDefs + kHead) != qb.end()) return false;
    const size_t from = (size_t)(a - qb.begin());
    std::vector<uint32_t> scripts;
    size_t i = from;
    while (i < qb.size() && qb[i] != 0x2B) {   // token by token up to the names
        const uint8_t t = qb[i];
        size_t len = 1;
        if (t == 0x02 || t == 0x16 || t == 0x17 || t == 0x1A) len = 5;
        else if (t == 0x1B || t == 0x1C) { if (i + 5 > qb.size()) return false; len = 5 + (size_t)*(const uint32_t*)&qb[i + 1]; }
        else if (t == 0x1E) len = 13;
        else if (t == 0x1F) len = 9;
        else if (t == 0x47 || t == 0x48 || t == 0x49) len = 3;
        else if (t == 0x00 || t == 0x2E || t == 0x40 || t == 0x41 || t > 0x49) return false;   // nothing our pages have
        if (len > qb.size() - i) return false;
        if (t == 0x23) { if (i + 6 > qb.size() || qb[i + 1] != 0x16) return false; scripts.push_back(*(const uint32_t*)&qb[i + 2]); }
        i += len;
    }
    const size_t to = i;
    std::map<uint32_t, std::string> names;
    while (i + 6 <= qb.size() && qb[i] == 0x2B) {
        const size_t end = (size_t)(std::find(qb.begin() + i + 5, qb.end(), 0) - qb.begin());
        if (end >= qb.size()) return false;
        names[*(const uint32_t*)&qb[i + 1]] = std::string((const char*)&qb[i + 5], end - (i + 5));
        i = end + 1;
    }
    if (i + 1 != qb.size() || qb[i] != 0 || scripts.empty()) return false;
    for (uint32_t s : scripts) if (auto n = names.find(s); n == names.end() || n->second.rfind("mtxe_", 0) != 0) return false;
    Bytes out(qb.begin(), qb.begin() + from);
    out.insert(out.end(), kSettingsDefs, kSettingsDefs + sizeof kSettingsDefs);
    out.insert(out.end(), qb.begin() + to, qb.end() - 1);
    for (size_t k = 0; k + 6 <= sizeof kSettingsNames;) {   // the names it doesn't have yet
        const size_t len = 5 + std::strlen((const char*)kSettingsNames + k + 5) + 1;
        if (!names.count(*(const uint32_t*)(kSettingsNames + k + 1))) out.insert(out.end(), kSettingsNames + k, kSettingsNames + k + len);
        k += len;
    }
    out.push_back(0);
    qb.swap(out);
    return true;
}

bool EndsWith(const std::string& name, const char* tail) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)tolower(c); });
    size_t n = std::strlen(tail);
    return lower.size() >= n && !lower.compare(lower.size() - n, n, tail);
}

// SHA-256 of our result for a qb.pre that is not one of the known files (modded builds such as MTX PRO). Lets a
// reinstall see "already applied" and uninstall recognise the file as ours.
std::string PatchedMarker(const std::string& path) { return path + ".mtxe-patched"; }
std::string ReadMarker(const std::string& path) {
    Bytes m;
    if (!ReadFileAll(PatchedMarker(path), m)) return {};
    std::string s(m.begin(), m.end());
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// Menu location hooks for the Discord status (MTXE_MenuTitle calls in the menu scripts, see kMenuHooks).
// Returns how many were added; 0 when already there or when a script isn't the one we know (anchor not unique).
int ApplyMenuHooks(const std::string& name, Bytes& data, bool dryRun = false) {
    int added = 0;
    for (const MenuHook& k : kMenuHooks) {
        if (!EndsWith(name, k.file)) continue;
        auto first = std::search(data.begin(), data.end(), k.anchor, k.anchor + k.anchorLen);
        if (first == data.end()) continue;
        if (std::search(first + 1, data.end(), k.anchor, k.anchor + k.anchorLen) != data.end()) continue;
        size_t pos = first - data.begin(), at = pos + (k.after ? k.anchorLen : 0);
        // already there: right after the anchor, or right before it for a hook that goes in front
        bool there = k.after ? data.size() - at >= k.insertLen && std::equal(k.insert, k.insert + k.insertLen, data.begin() + at)
                             : pos >= k.insertLen && std::equal(k.insert, k.insert + k.insertLen, data.begin() + (pos - k.insertLen));
        if (there) continue;
        if (!dryRun) data.insert(data.begin() + at, k.insert, k.insert + k.insertLen);
        ++added;
    }
    return added;
}

// The file has the Options item (either name) but not this version's page scripts or menu hooks: an earlier 1.2 patch.
bool HasOldSettingsPage(const Bytes& pre) {
    uint16_t ver;
    std::vector<PreEntry> es;
    if (!ParsePre(pre, ver, es)) return false;
    bool page = false, old = false;
    for (auto& e : es) {
        bool main = EndsWith(e.name, "\\motoxmenusmain.qb");
        bool hooked = false;
        for (const MenuHook& k : kMenuHooks) hooked |= EndsWith(e.name, k.file);
        if (!main && !hooked) continue;
        Bytes data = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
        if (main) {
            page = HasSettingsPage(data);
            old |= std::search(data.begin(), data.end(), kSettingsDefs, kSettingsDefs + sizeof kSettingsDefs) == data.end();
        }
        if (hooked) old |= ApplyMenuHooks(e.name, data, true) > 0;
    }
    return page && old;
}

// The logo on the Better MTX options page (1.6): one of the game's loose menu textures, loaded by our menu scripts.
#include "logo_texture.h"
std::string MenuLogoPath(const std::string& game) {
    return game + "\\data\\images\\TPPMXSprites\\NewShell\\MainMenu\\BetterMTXLogoZimg";
}
void WriteMenuLogo(const std::string& game) {
    const std::string p = MenuLogoPath(game);
    Bytes want(kMenuLogo, kMenuLogo + sizeof kMenuLogo), have;
    if (ReadFileAll(p, have) && have == want) return;
    SHCreateDirectoryExA(nullptr, Dir(p).c_str(), nullptr);
    ClearReadOnly(p);
    if (WriteFileAll(p, want)) Say("  menu logo added");
    else Fail("could not write the menu logo: %s", ErrText(g_lastErr).c_str());
}

#include "psp_import.h"

bool IsOurQb(const std::string& path, const std::string& hash);

// ReplaceSettingsPage on a whole qb.pre.
bool ReplacePageIn(Bytes& pre) {
    uint16_t ver;
    std::vector<PreEntry> es;
    if (!ParsePre(pre, ver, es)) return false;
    int done = 0;
    for (auto& e : es) {
        if (!EndsWith(e.name, "\\motoxmenusmain.qb")) continue;
        Bytes data = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
        if (std::search(data.begin(), data.end(), kSettingsItem, kSettingsItem + sizeof kSettingsItem) == data.end() || !ReplaceSettingsPage(data)) return false;
        e.raw = data; e.size = (uint32_t)data.size(); e.csize = 0;
        ++done;
    }
    if (done != 1) return false;
    pre = BuildPre(ver, es);
    return true;
}

// Updating patches the original again, so what another mod put into qb.pre after our install would go: take over the
// files it changed or added (textures, bikes, riders...). Not the few we patch ourselves: those are ours in the player's file.
int KeepModFiles(const Bytes& cur, Bytes& orig) {
    uint16_t v, v2;
    std::vector<PreEntry> now, es;
    if (!ParsePre(cur, v, now) || !ParsePre(orig, v2, es)) return 0;
    auto lower = [](std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; };
    auto data = [](const PreEntry& e) { return e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw; };
    int kept = 0;
    for (const PreEntry& e : now) {
        bool ours = false;
        for (const char* f : {"\\motoxgenericvmenu.qb", "\\motoxmenusmain.qb", "\\trackeditor.qb", "\\skater_sfx.qb"}) ours |= EndsWith(e.name, f);
        for (const MenuHook& k : kMenuHooks) ours |= EndsWith(e.name, k.file);
        if (ours) continue;
        auto it = std::find_if(es.begin(), es.end(), [&](const PreEntry& o) { return lower(o.name) == lower(e.name); });
        if (it == es.end()) { es.push_back(e); ++kept; }
        else if (data(*it) != data(e)) { *it = e; ++kept; }
    }
    if (kept) orig = BuildPre(v2, es);
    return kept;
}

// Independently validate a known pre-FPS community-built archive without guessing its new hash.
// First reconstruct the old generated definitions using ONLY the exact unique additions, then replace
// the complete new definitions/names in a copy of the one changed script. All other bytes must yield
// the already trusted SHA of the preceding Setup result. The original candidate is never modified.
template<size_t N>
bool ReplaceUnique(Bytes& b, const uint8_t (&from)[N], const Bytes& to = {}) {
    auto first = std::search(b.begin(), b.end(), from, from + N);
    if (first == b.end() || std::search(first + 1, b.end(), from, from + N) != b.end()) return false;
    const size_t at = first - b.begin();
    b.erase(first, first + N);
    b.insert(b.begin() + at, to.begin(), to.end());
    return true;
}

bool VerifyBeforeFps(uint16_t ver, std::vector<PreEntry> es, const char* expected) {
    Bytes defs(kSettingsDefs, kSettingsDefs + sizeof kSettingsDefs), names(kSettingsNames, kSettingsNames + sizeof kSettingsNames);
    if (!ReplaceUnique(defs, kFpsLimitList) || !ReplaceUnique(defs, kFpsVSyncList) ||
        !ReplaceUnique(defs, kFpsLimitRow) || !ReplaceUnique(defs, kFpsVSyncRow) ||
        !ReplaceUnique(names, kFpsLimitListName) || !ReplaceUnique(names, kFpsVSyncListName) ||
        !ReplaceUnique(names, kFpsLimitName) || !ReplaceUnique(names, kFpsVSyncName)) return false;
    int menus = 0;
    for (auto& e : es) {
        if (!EndsWith(e.name, "\\motoxmenusmain.qb")) continue;
        if (++menus != 1 || e.csize || e.size != e.raw.size() ||
            !ReplaceUnique(e.raw, kSettingsDefs, defs) || !ReplaceUnique(e.raw, kSettingsNames, names)) return false;
        e.size = (uint32_t)e.raw.size();
    }
    return menus == 1 && Sha256(BuildPre(ver, es)) == expected;
}

void PatchQb(const std::string& game) {
    std::string path = game + "\\data\\pre\\qb.pre";
    Bytes b;
    if (!ReadFileAll(path, b)) { Fail("cannot read data\\pre\\qb.pre"); return; }
    std::string h = Sha256(b);
    if (h == kQbRetailFull) { Say("  qb.pre: menu changes already applied"); return; }
    {   // this version's patch with the PSP layer on top (ApplyPspLayer re-checks the layer itself)
        Bytes m;
        if (ReadFileAll(PspMarker(path), m) && std::string(m.begin(), m.end()) == h && !HasOldSettingsPage(b)) {
            Say("  qb.pre: menu changes already applied");
            return;
        }
    }
    bool upgrade = false;
    int modFiles = 0;   // the original then becomes the original with the mod
    if (HasOldSettingsPage(b)) {   // update the page: patch the original again (the backup stays as it is)
        Bytes orig;
        const bool backup = ReadFileAll(path + ".mtxe-backup", orig);
        if (!backup) orig = b;
        if (!backup || HasOldSettingsPage(orig)) {   // no original: the pages came with the data (MTX PRO)
            if (!ReplacePageIn(orig)) {
                Say("  qb.pre: has an older settings page and no original backup; run uninstall, then install");
                return;
            }
            if (!backup && !Backup(path, b)) return;   // uninstall goes back to the file as it came
            Say("  qb.pre: came with an older " BMTX_NAME " in it (as MTX PRO's does), its pages replaced");
        }
        b.swap(orig);
        if (backup && !IsOurQb(path, h)) {   // changed since we patched it: another mod
            const std::string copy = path + ".before-update";
            if (!WriteFileAll(copy, orig)) { Fail("could not write %s: %s", copy.c_str(), ErrText(g_lastErr).c_str()); return; }
            modFiles = KeepModFiles(orig, b);
            Say("  qb.pre: changed by another mod since the last install; %d of its files kept", modFiles);
            Say("    (changes to the menu scripts " BMTX_NAME " patches are not; your file is saved as qb.pre.before-update)");
        }
        h = Sha256(b);
        upgrade = true;
    }
    const std::string marker0 = ReadMarker(path);
    const bool known = h == kQbOrig || h == kQbBright || h == kQbFull || h == kQbRetail;
    const bool knownRetail = h == kQbRetail;
    const bool knownLegacy = known && !knownRetail;
    const bool ourOld = upgrade || h == kQbBright || h == kQbFull || (!marker0.empty() && h == marker0);   // earlier install
    uint16_t ver;
    std::vector<PreEntry> es;
    if (!ParsePre(b, ver, es)) {
        if (known) Fail("qb.pre could not be read");
        else Say("  qb.pre: unrecognised format, menu changes skipped (everything else still works)");
        return;
    }
    int colours = 0, menus = 0, hooks = 0;
    bool sliders = false, coloursCustom = false, settings = false, settingsThere = false;
    for (auto& e : es) {
        if (EndsWith(e.name, "\\motoxgenericvmenu.qb")) {   // brighter menu palette, only on the untouched 2004 script
            Bytes data = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
            if (Sha256(data) == kGenericVmenuOrig) {
                colours = BrightenQb(data);
                e.raw = data; e.size = (uint32_t)data.size(); e.csize = 0;
            } else {
                coloursCustom = true;   // already brightened (1.0 install) or changed by a mod: leave it
            }
        }
        if (EndsWith(e.name, "\\motoxmenusmain.qb")) {                    // brightness sliders
            ++menus;
            Bytes data = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
            bool changed = AddMenuSliders(data);
            sliders = changed;
            if (HasSettingsPage(data)) settingsThere = true;
            else if (AddSettingsPage(data)) changed = settings = true;
            if (changed) { e.raw = data; e.size = (uint32_t)data.size(); e.csize = 0; }
        }
        bool hookFile = false;
        for (const MenuHook& k : kMenuHooks) hookFile |= EndsWith(e.name, k.file);
        if (hookFile) {   // menu names for the Discord status
            Bytes data = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
            if (int n = ApplyMenuHooks(e.name, data)) {
                hooks += n;
                e.raw = data; e.size = (uint32_t)data.size(); e.csize = 0;
            }
        }
    }
    if ((h == kQbOrig || h == kQbRetail) && !colours) { Fail("menu scripts not found in qb.pre"); return; }
    if (!colours && !sliders && !settings && !hooks) {   // nothing to add
        if (settingsThere || ourOld) { Say("  qb.pre: menu changes already applied"); return; }
        if (known) { Fail("menu scripts not found in qb.pre"); return; }
        Say("  qb.pre: this version's menus were not recognised, menu changes skipped");
        Say("    (all settings, brightness included, are still in " BMTX_FILE ".ini)");
        return;
    }
    if (menus != 1 || (!settings && !settingsThere)) {
        if (known) { Fail("menu scripts not found in qb.pre"); return; }
        Say("  qb.pre: this version's Options menu was not recognised, the in-game " BMTX_NAME " page is skipped");
        Say("    (all settings are still in " BMTX_FILE ".ini)");
    }
    if (menus != 1 || (!sliders && !ourOld)) {
        if (known) { Fail("menu scripts not found in qb.pre"); return; }
        Say("  qb.pre: this version's Display Options menu was not recognised, brightness sliders skipped");
        Say("    (Game/UI brightness is still on the " BMTX_NAME " page and in " BMTX_FILE ".ini)");
    }
    Bytes out = BuildPre(ver, es);
    if ((knownRetail && Sha256(out) != kQbRetailFull) || (knownLegacy && !VerifyBeforeFps(ver, es, kQbFull2))) {
        Fail("qb.pre result does not match the expected patch (%s); left unchanged", Sha256(out).c_str()); return;
    }
    {   // the archive we built must read back with the same entries
        uint16_t v2;
        std::vector<PreEntry> chk;
        if (!ParsePre(out, v2, chk) || chk.size() != es.size()) { Fail("qb.pre result failed verification; left unchanged"); return; }
    }
    // From an earlier install the current file is already ours: keep the original backup.
    if (!(ourOld && !modFiles && Exists(path + ".mtxe-backup")) && !Backup(path, b)) return;
    if (!WriteFileAll(path, out)) { Fail("cannot write qb.pre: %s", ErrText(g_lastErr).c_str()); return; }
    std::string marker = PatchedMarker(path);
    if (knownRetail) DeleteFileA(marker.c_str()); // exact precomputed hash; legacy verified by reversing rows, record its new hash
    else {
        std::string hs = Sha256(out);
        if (!WriteFileAll(marker, Bytes(hs.begin(), hs.end()))) Fail("could not write %s", marker.c_str());
    }
    if (!known && !ourOld) Say("  qb.pre: a modded version (not a file Setup knows); patched by content");
    if (h == kQbRetail) Say("  qb.pre: original 2004 retail data");
    if (colours) Say("  qb.pre: brighter menus applied, %d colours", colours);
    else if (coloursCustom && !known && !ourOld) Say("  qb.pre: menu colours already changed in this version, left as they are");
    if (sliders) Say("  qb.pre: Game/UI Brightness added to Display Options (backup: qb.pre.mtxe-backup)");
    if (hooks) Say("  qb.pre: pause menu Help and menu names for the Discord status added (%d hooks)", hooks);
    if (settings) Say(upgrade ? "  qb.pre: Options > " BMTX_NAME " settings page and controller disconnect warning updated"
                              : "  qb.pre: Options > " BMTX_NAME " settings page and controller disconnect warning added");
}
// ---- uninstall ---------------------------------------------------------------------------------
// MTX.exe: the current file must be our patch of the backup (same bytes apart from the LAA flag and the
// PE checksum). qb.pre: the current file must be exactly our patched result.
bool IsOurExe(const Bytes& cur, const Bytes& bak) {
    if (cur.size() != bak.size() || cur.size() < 0x40) return false;
    size_t pe = *(const uint32_t*)&cur[0x3C];
    if (pe > cur.size() || cur.size() - pe < 0x60) return false;
    size_t chOff = pe + 22, sumOff = pe + 24 + 64;
    for (size_t i = 0; i < cur.size(); ++i) {
        if (i >= chOff && i < chOff + 2) continue;
        if (i >= sumOff && i < sumOff + 4) continue;
        if (cur[i] != bak[i]) return false;
    }
    return (*(const uint16_t*)&cur[chOff] & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
}

// A result of ours, this version's or an earlier one's, by its hash (or the marker of a modded / PSP patched file).
bool IsOurQb(const std::string& path, const std::string& hc) {
    const std::string mk = ReadMarker(path);
    Bytes pm;
    if (ReadFileAll(PspMarker(path), pm) && std::string(pm.begin(), pm.end()) == hc) return true;
    for (const char* t : kQb17Tests) if (hc == t) return true;
    if (hc == kQbBright || hc == kQbFull || hc == kQbFull2 || hc == kQbRetailFull || hc == kQbRetailBeforeFps || hc == kQbFull2Old ||
           hc == kQbRetailFullOld || hc == kQbFull2V12 || hc == kQbRetailFullV12 || hc == kQbFull2V13 || hc == kQbRetailFullV13 ||
           hc == kQbFull2V14 || hc == kQbRetailFullV14 || hc == kQbFull2V141 || hc == kQbRetailFullV141 ||
           hc == kQbFull2V160 || hc == kQbRetailFullV160 || hc == kQbFull2V150 || hc == kQbRetailFullV150 || hc == kQbFull2V150t || hc == kQbRetailFullV150t || hc == kQbFull2V150t2 || hc == kQbRetailFullV150t2 || hc == kQbFull2V150t3 || hc == kQbRetailFullV150t3 || (!mk.empty() && hc == mk)) return true;
    // Even if writing the legacy result's marker failed, its exact previous digest still proves it is
    // our patch. Do not lose the ability to restore the original backup just because the marker is absent.
    Bytes current;
    uint16_t ver;
    std::vector<PreEntry> es;
    return ReadFileAll(path, current) && Sha256(current) == hc && ParsePre(current, ver, es) && VerifyBeforeFps(ver, std::move(es), kQbFull2);
}

void Restore(const std::string& path, const char* label, bool isExe) {
    std::string bak = path + ".mtxe-backup";
    if (!Exists(bak)) return;
    Bytes cur, old;
    bool ours = !Exists(path);
    if (!ours && ReadFileAll(path, cur)) {
        if (isExe) ours = ReadFileAll(bak, old) && IsOurExe(cur, old);
        else ours = IsOurQb(path, Sha256(cur));
    }
    if (!ours) {
        Say("  %s was changed after " BMTX_NAME " patched it; keeping your current file", label);
        Say("    (the old original is still there as %s.mtxe-backup if you want it)", label);
        return;
    }
    ClearReadOnly(path);
    if (MoveFileExA(bak.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Say("  %s restored", label);
        if (!isExe) { DeleteFileA(PatchedMarker(path).c_str()); DeleteFileA(PspMarker(path).c_str()); }
    } else Fail("could not restore %s: %s", label, ErrText(GetLastError()).c_str());
}

std::string LocalDataDir(const char* name = BMTX_FILE) {
    char p[MAX_PATH];
    if (!GetEnvironmentVariableA("LOCALAPPDATA", p, MAX_PATH)) return {};
    return std::string(p) + "\\" + name;
}

// Places the plugin may have kept its INI/log/registry backup: the game folder, %LOCALAPPDATA%\BetterMTX
// (or MTXEnhanced, before the rename),
// and (for a game in Program Files run by an older version) the VirtualStore copy of the game folder.
std::vector<std::string> DataDirs(const std::string& game) {
    std::vector<std::string> d{game};
    for (const char* name : {BMTX_FILE, BMTX_OLD_FILE}) {
        std::string local = LocalDataDir(name);
        if (!local.empty()) d.push_back(local);
    }
    char la[MAX_PATH];
    if (game.size() > 2 && game[1] == ':' && GetEnvironmentVariableA("LOCALAPPDATA", la, MAX_PATH))
        d.push_back(std::string(la) + "\\VirtualStore" + game.substr(2));
    return d;
}

// Runs as the player (never in the elevated child), so HKCU and %LOCALAPPDATA% are the player's own.
void RestoreRegistry(const std::string& game) {
    std::string file;
    for (auto& d : DataDirs(game))
        for (const char* name : {BMTX_FILE, BMTX_OLD_FILE})
            if (const std::string p = d + "\\" + name + ".regbackup.txt"; Exists(p)) {
                if (BackupHasOurPads(p)) DeleteFileA(p.c_str());   // made of another copy's values, not the player's
                else if (file.empty()) file = p;
            }
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    // No backup: what is there is only undone if it is the plugin's (it writes all of it at every start).
    if (file.empty() && !RegistryHasOurPads(k)) { RegCloseKey(k); return; }
    std::map<std::string, std::string> vals;
    if (FILE* f = file.empty() ? nullptr : std::fopen(file.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            size_t eq = s.find('=');
            if (eq != std::string::npos && s.find('\\') == std::string::npos) vals[s.substr(0, eq)] = s.substr(eq + 1);
        }
        std::fclose(f);
    }
    // Values the plugin writes: padN and gpN_M. Put back what existed before, delete what it created.
    std::vector<std::string> ours;
    char name[256];
    for (DWORD i = 0;; ++i) {
        DWORD n = sizeof name;
        if (RegEnumValueA(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        std::string s = name;
        if (s == "pad0" || s == "pad1" || ((s.rfind("gp0_", 0) == 0 || s.rfind("gp1_", 0) == 0) && s.size() > 4)) ours.push_back(s);
    }
    bool ok = true;
    for (auto& s : ours) {
        auto it = vals.find(s);
        if (it == vals.end()) { ok &= RegDeleteValueA(k, s.c_str()) == ERROR_SUCCESS; continue; }
        if (s[0] == 'p') {
            ok &= RegSetValueExA(k, s.c_str(), 0, REG_SZ, (const BYTE*)it->second.c_str(), (DWORD)it->second.size() + 1) == ERROR_SUCCESS;
        } else {
            DWORD d = (DWORD)std::strtoul(it->second.c_str(), nullptr, 10);
            ok &= RegSetValueExA(k, s.c_str(), 0, REG_DWORD, (const BYTE*)&d, sizeof d) == ERROR_SUCCESS;
        }
    }
    RegCloseKey(k);
    if (file.empty()) {
        if (ok) Say("  controller assignment cleared (run Config.exe to pick your controller again)");
        else Fail("could not clear the controller assignment");
        return;
    }
    if (!ok) { Fail("could not restore all controller settings (backup kept: %s)", file.c_str()); return; }
    DeleteFileA(file.c_str());
    Say("  original controller settings restored");
}

// Settings, their backups and the logs (BetterMTX.* or, from before the rename, MTXEnhanced.*).
const char* const kUserFileTails[] = {".ini", ".ini.v1-backup", ".ini.v2-backup", ".ini.v3-backup", ".ini.v4-backup",
                                      ".ini.v5-backup", ".ini.v6-backup", ".ini.v7-backup", ".ini.v8-backup", ".ini.tmp", ".log",
                                      ".prev.log", "-previous.log", "-hang.dmp", "-maps.cache", "-textures.cache", "-pipes.cache"};

void RemoveUserData(const std::string& game) {
    for (auto& d : DataDirs(game)) {
        for (const char* base : {BMTX_FILE, BMTX_OLD_FILE})
            for (const char* tail : kUserFileTails) DeleteFileA((d + "\\" + base + tail).c_str());
        if (d != game) RemoveDirectoryA(d.c_str());   // only if empty
    }
}

void UninstallFiles(const std::string& game) {
    Restore(game + "\\MTX.exe", "MTX.exe", true);
    Restore(game + "\\data\\pre\\qb.pre", "qb.pre", false);
    RemovePspContent(game);
    ClearReadOnly(MenuLogoPath(game));
    if (Exists(MenuLogoPath(game)) && !DeleteFileA(MenuLogoPath(game).c_str())) Fail("could not delete the menu logo: %s", ErrText(GetLastError()).c_str());
    for (const char* f : {BMTX_FILE ".asi", BMTX_OLD_FILE ".asi", "SDL3.dll"}) {
        std::string p = game + "\\" + f;
        ClearReadOnly(p);
        if (Exists(p) && !DeleteFileA(p.c_str())) Fail("could not delete %s: %s", f, ErrText(GetLastError()).c_str());
    }
    for (const char* base : {BMTX_FILE, BMTX_OLD_FILE}) {   // the registry was restored (or had nothing to restore) before this
        for (const char* tail : kUserFileTails) DeleteFileA((game + "\\" + base + tail).c_str());
        DeleteFileA((game + "\\" + base + ".regbackup.txt").c_str());
    }
    std::string winmmBak = game + "\\winmm.dll.mtxe-backup";
    if (Exists(winmmBak)) {
        if (MoveFileExA(winmmBak.c_str(), (game + "\\winmm.dll").c_str(), MOVEFILE_REPLACE_EXISTING)) Say("  your previous winmm.dll restored");
    } else {
        Say("  winmm.dll (the ASI loader) left in place for other mods");
    }
}

// ---- shortcuts -----------------------------------------------------------------------------------
// "Better MTX Mototrax" on the desktop and in the Start menu, pointing at the game's MTX.exe. The player's own
// (non-elevated) account: created after the install, removed by the uninstall when they still point at this game.
bool g_noShortcuts = false;   // /noshortcuts: leave the desktop and Start menu alone (testing)
const wchar_t kShortcutName[] = L"Better MTX Mototrax.lnk";

std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), n);
    return w;
}

std::wstring ShortcutPath(REFKNOWNFOLDERID folder) {
    PWSTR dir = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(folder, 0, nullptr, &dir)) && dir) p = std::wstring(dir) + L"\\" + kShortcutName;
    CoTaskMemFree(dir);
    return p;
}

// The target of an existing shortcut ("" when it can't be read).
std::wstring ShortcutTarget(const std::wstring& lnk) {
    std::wstring target;
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return target;
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        wchar_t buf[MAX_PATH] = {};
        if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ)) && SUCCEEDED(sl->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH))) target = buf;
        pf->Release();
    }
    sl->Release();
    return target;
}

void CreateShortcuts(const std::string& game) {
    if (g_noShortcuts) return;
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const std::wstring exe = Wide(game + "\\MTX.exe"), dir = Wide(game);
    int made = 0;
    for (REFKNOWNFOLDERID folder : {FOLDERID_Desktop, FOLDERID_Programs}) {
        std::wstring lnk = ShortcutPath(folder);
        IShellLinkW* sl = nullptr;
        if (lnk.empty() || FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) continue;
        sl->SetPath(exe.c_str());
        sl->SetWorkingDirectory(dir.c_str());
        sl->SetIconLocation(exe.c_str(), 0);
        sl->SetDescription(L"MTX Mototrax with Better MTX");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
            if (SUCCEEDED(pf->Save(lnk.c_str(), TRUE))) ++made;
            pf->Release();
        }
        sl->Release();
    }
    if (made == 2) Say("  shortcuts: \"Better MTX Mototrax\" added to the desktop and the Start menu");
    else Say("  shortcuts: could not create all of them (%d of 2); start MTX.exe from the game folder instead", made);
    if (SUCCEEDED(co)) CoUninitialize();
}

void RemoveShortcuts(const std::string& game) {
    if (g_noShortcuts) return;
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const std::wstring exe = Wide(game + "\\MTX.exe");
    int removed = 0;
    for (REFKNOWNFOLDERID folder : {FOLDERID_Desktop, FOLDERID_Programs}) {
        std::wstring lnk = ShortcutPath(folder);
        if (lnk.empty() || GetFileAttributesW(lnk.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (_wcsicmp(ShortcutTarget(lnk).c_str(), exe.c_str())) continue;   // another copy of the game: not ours to remove
        if (DeleteFileW(lnk.c_str())) ++removed;
    }
    if (removed) Say("  shortcuts removed from the desktop and the Start menu");
    if (SUCCEEDED(co)) CoUninitialize();
}
// ---- install -----------------------------------------------------------------------------------
void Install(const std::string& game, const std::string& self) {
    Say("Installing " BMTX_NAME " %s into %s", kVersion, game.c_str());
    if (_stricmp(self.c_str(), game.c_str())) {   // run from somewhere else: copy the payload over
        bool haveLoader = false;
        for (const char* f : {"winmm.dll", "dinput8.dll", "dsound.dll", "version.dll", "d3d8.dll"}) haveLoader |= Exists(game + "\\" + f);
        for (const char* f : kPayload) {
            std::string src = self + "\\" + f, dst = game + "\\" + f;
            if (!std::strcmp(f, "winmm.dll") && haveLoader) continue;   // keep the player's ASI loader
            if (!Exists(src)) { if (std::strcmp(f, "winmm.dll") && std::strcmp(f, kWsFix ".asi")) Fail("%s is missing next to the setup program", f); continue; }
            ClearReadOnly(dst);
            if (!CopyFileA(src.c_str(), dst.c_str(), FALSE)) Fail("could not copy %s: %s", f, ErrText(GetLastError()).c_str());
        }
    }
    for (const char* f : {BMTX_FILE ".asi", "SDL3.dll"})
        if (!Exists(game + "\\" + f)) Fail("%s is not in the game folder", f);
    // The plugin under its old name (MTX Enhanced, 1.2.0 and earlier): both loaded at once would fight over the
    // game, so the old one goes. Its settings are taken over by PrepareSettings / the plugin.
    std::string oldAsi = game + "\\" BMTX_OLD_FILE ".asi";
    if (Exists(oldAsi)) {
        ClearReadOnly(oldAsi);
        if (DeleteFileA(oldAsi.c_str())) Say("  replaced " BMTX_OLD_FILE ".asi (MTX Enhanced) with " BMTX_FILE ".asi");
        else Fail("could not delete the old %s: %s", BMTX_OLD_FILE ".asi", ErrText(GetLastError()).c_str());
    }
    bool loader = false;
    for (const char* f : {"winmm.dll", "dinput8.dll", "dsound.dll", "version.dll", "d3d8.dll"}) loader |= Exists(game + "\\" + f);
    if (!loader) Fail("no ASI loader found (winmm.dll); copy it from the " BMTX_NAME " zip into the game folder");
    PatchExe(game);
    WriteMenuLogo(game);   // before the menu scripts that load it
    PatchQb(game);
    if (Exists(game + "\\MTXFPSUnlock.asi"))
        Say("  remove the obsolete experimental MTXFPSUnlock.asi companion before running the game (FPS options are now built in)");
    if (HasPspContent(game)) ApplyPspLayer(game);
    if (Exists(game + "\\" kWsFix ".asi")) {
        std::string ini = game + "\\" kWsFix ".ini";
        if (Exists(ini)) Say("  widescreen fix: present, your " kWsFix ".ini kept");
        else if (WriteFileAll(ini, Bytes(kWsFixIni, kWsFixIni + std::strlen(kWsFixIni)))) Say("  widescreen fix: " kWsFix ".ini created (resolution follows your screen)");
        else Fail("could not create %s: %s", ini.c_str(), ErrText(GetLastError()).c_str());
    }
}
// Create BetterMTX.ini (or take over / convert an older one) now, so settings such as the window mode can be changed
// before the first start. Runs as the player, so %LOCALAPPDATA% is theirs when the game is in Program Files.
void PrepareSettings(const std::string& game) {
    std::string dir = SettingsDir(game);
    std::string ini = dir + "\\" BMTX_FILE ".ini";
    switch (LoadConfig(dir)) {
        case SettingsResult::Created: Say("  settings: " BMTX_FILE ".ini created"); Say("    %s", dir.c_str()); break;
        case SettingsResult::Converted: Say("  settings: " BMTX_FILE ".ini updated with the new options, your choices kept"); Say("    %s (old file kept as .ini.vN-backup)", dir.c_str()); break;
        case SettingsResult::Existing: Say("  settings: your " BMTX_FILE ".ini kept"); Say("    %s", dir.c_str()); break;
        case SettingsResult::Failed:
            if (Exists(ini)) Say("  settings: could not update %s (read-only or in use?); your settings are kept, new options not listed", ini.c_str());
            else Say("  settings: could not write %s; the game creates it on first start", ini.c_str());
            return;
    }
    Say("  window mode: %s (change it in the game: Options > " BMTX_NAME " > Display > Advanced)", g_cfg.windowMode.c_str());
}

// A running program's exe can't be opened for writing.
// A live MTX.exe process: one that still has threads. A crashed game can leave a dead process object behind
// (0 threads, can't be ended, gone after a reboot) that keeps MTX.exe mapped; that one doesn't count.
bool LiveGameProcess() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;   // can't tell: assume it runs
    PROCESSENTRY32 pe{sizeof pe};
    bool live = false;
    for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
        if (!_stricmp(pe.szExeFile, "MTX.exe") && pe.cntThreads > 0) live = true;
    CloseHandle(snap);
    return live;
}

bool GameRunning(const std::string& game) {
    HANDLE h = CreateFileA((game + "\\MTX.exe").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); return false; }
    return GetLastError() == ERROR_SHARING_VIOLATION && LiveGameProcess();
}

bool CanWrite(const std::string& dir) {
    std::string t = dir + "\\mtxe-write-test.tmp";
    HANDLE h = CreateFileA(t.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

std::string AskGameFolder() {
    BROWSEINFOA bi{};
    bi.lpszTitle = "Select the MTX Mototrax game folder (the one with MTX.exe)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    CoInitialize(nullptr);
    PIDLIST_ABSOLUTE id = SHBrowseForFolderA(&bi);
    char p[MAX_PATH] = {};
    if (id) { SHGetPathFromIDListA(id, p); CoTaskMemFree(id); }
    return p;
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode = "install", game;
    std::vector<std::string> isos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (!_stricmp(a.c_str(), "install") || !_stricmp(a.c_str(), "uninstall")) mode = a;
        else if (!_stricmp(a.c_str(), "/quiet")) g_quiet = true;
        else if (!_stricmp(a.c_str(), "/noreg")) g_noReg = true;
        else if (!_stricmp(a.c_str(), "/noshortcuts")) g_noShortcuts = true;
        else if (!_strnicmp(a.c_str(), "/disc:", 6)) isos.push_back(a.substr(6));   // add the console extras from this disc image
        else if (!_strnicmp(a.c_str(), "/psp:", 5)) isos.push_back(a.substr(5));    // (1.4.0 name, any disc works)
        else if (!_stricmp(a.c_str(), "/elevated")) g_elevated = true;
        else if (!_stricmp(a.c_str(), "uninstall-files")) mode = a;   // internal: elevated half of uninstall
        else game = a;
    }
    std::transform(mode.begin(), mode.end(), mode.begin(), [](unsigned char c) { return (char)tolower(c); });
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string self = Dir(exe);
    ConsoleInit((BMTX_NAME " " + std::string(kVersion) + " Setup").c_str());
    Banner(mode == "install" ? "Setup" : "Uninstall");

    if (game.empty()) game = Exists(self + "\\MTX.exe") ? self : "";
    if (game.empty() && !g_quiet) game = AskGameFolder();
    while (!game.empty() && (game.back() == '\\' || game.back() == '/')) game.pop_back();
    if (!game.empty() && Exists(game + "\\MTX.exe") && !g_quiet && !g_elevated && !GameRunning(game)) Countdown(mode, game);
    if (game.empty() || !Exists(game + "\\MTX.exe")) {
        Fail("MTX.exe not found. Put this program in the MTX Mototrax folder (next to MTX.exe) and run it again.");
    } else if (GameRunning(game)) {
        Fail("close MTX Mototrax first, then run setup again.");
    } else if (!CanWrite(game) && g_elevated) {
        Fail("the game folder can't be written to, even as administrator (read-only drive, or blocked by");
        Say("    Windows Security's Controlled folder access?). Copy the game somewhere else, such as C:\\Games.");
    } else if (!CanWrite(game)) {
        // Program Files. The registry and %LOCALAPPDATA% belong to this (the player's) account, so the
        // uninstall does those here; only the game-folder file work runs elevated.
        std::string childMode = mode;
        if (mode == "uninstall") {
            Say("Removing " BMTX_NAME " from %s", game.c_str());
            if (!g_noReg) RestoreRegistry(game);
            RemoveUserData(game);
            RemoveShortcuts(game);
            childMode = "uninstall-files";
        }
        std::string params = childMode + " \"" + game + "\" /elevated" + (g_quiet ? " /quiet" : "") + (g_noReg ? " /noreg" : "");
        for (const std::string& iso : isos) params += " \"/disc:" + iso + "\"";
        if (g_errors) params.clear();
        SHELLEXECUTEINFOA si{sizeof si};
        si.fMask = SEE_MASK_NOCLOSEPROCESS;
        si.lpVerb = "runas";
        si.lpFile = exe;
        si.lpParameters = params.c_str();
        si.nShow = SW_SHOWNORMAL;
        if (!params.empty()) Say("The game folder needs administrator rights, asking Windows for permission...");
        if (!params.empty() && ShellExecuteExA(&si) && si.hProcess) {
            WaitForSingleObject(si.hProcess, INFINITE);
            DWORD code = 1;
            GetExitCodeProcess(si.hProcess, &code);
            CloseHandle(si.hProcess);
            if (mode == "install" && code == 0) {
                PrepareSettings(game);
                CreateShortcuts(game);
                Finish(mode);
            }
            return (int)code;
        }
        if (!params.empty()) Fail("administrator permission was not given.");
    } else if (mode == "uninstall") {
        Say("Removing " BMTX_NAME " from %s", game.c_str());
        if (!g_noReg) RestoreRegistry(game);
        RemoveUserData(game);
        RemoveShortcuts(game);
        if (!g_errors) UninstallFiles(game);
    } else if (mode == "uninstall-files") {
        UninstallFiles(game);
    } else {
        Install(game, self);
        if (!g_errors) { PrepareSettings(game); CreateShortcuts(game); }
        if (!g_errors) ConsoleStep(game, self, isos);
    }

    Finish(mode);
    return g_errors ? 1 : 0;
}
