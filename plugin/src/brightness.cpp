// In-game brightness sliders (Options > Game Options > Display Options: "Game Brightness", "UI Brightness").
//  * Menu items come from the qb.pre patch (setup): they use the game's motox_array_option_update with
//    option_read_script = MTXE_GetBrightness / option_write_script = MTXE_SetBrightness, generic param
//    brightness_target = game | ui, range 50..150 step 5.
//  * The two CFunctions are registered by wrapping the CFunction registration call at 0x4FE93D
//    (cdecl 0x409680(table, count)).
//  * UI: the text batch (0x5B00D8) and sprite (0x5BF992) DrawIndexedPrimitiveUP calls are redirected to a
//    wrapper that scales the vertex diffuse colour (+0x10, stride 0x1C). Works in any display mode.
//  * Game: the call to SDraw2D::DrawAll (0x59CCFF -> 0x5BF180) runs after the 3D world and before any UI;
//    a full-screen blend pass there scales the world only.
#include "gpu_prof.h"
#include "brightness.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "config.h"
#include "display.h"
#include "lens.h"
#include "rain_lens.h"
#include "log.h"
#include "net_riders.h"
#include "settings_menu.h"
#include "discord.h"
#include "keys.h"
#include "mouse.h"
#include "patches.h"
#include "perf.h"
#include "terrain.h"
#include "watchdog.h"
#include "unplug.h"
#include "mapper.h"
#include "photo_fx.h"
#include "photo_engine.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "vignette.h"
#include "rider_mask.h"
#include "surface.h"
#include "lighting.h"
#include "test.h"
#include "units.h"

namespace {

std::atomic<int> g_game{100}, g_ui{100};   // percent, 50..150

bool Matches(uintptr_t a, const char* b, size_t n) { return !std::memcmp((void*)a, b, n); }
void Write(uintptr_t a, const void* d, size_t n) {
    DWORD old;
    VirtualProtect((void*)a, n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)a, d, n);
    VirtualProtect((void*)a, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)a, n);
}
// E8 rel32 (+ optional NOP padding) at `site` calling `fn`.
void WriteCall(uintptr_t site, void* fn, size_t len) {
    uint8_t b[8] = {0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90};
    int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    Write(site, b, len);
}

void Save() {
    g_cfg.gameBrightness = g_game.load();
    g_cfg.uiBrightness = g_ui.load();
    SettingsSave();   // the whole settings file (same writer as the Better MTX menu)
}

// ---- script CFunctions ----------------------------------------------------------------------
constexpr uint32_t kValue = 0xE288A7CB, kTarget = 0x9B429744, kGame = 0xDCD4CE73, kUi = 0xD800B94F;
using GetChecksum_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, uint32_t* out, int required);
using GetInteger_t = bool(__fastcall*)(void* cstruct, void* edx, uint32_t name, int* out, int required);
using AddInteger_t = void(__fastcall*)(void* cstruct, void* edx, uint32_t name, int value);
const GetChecksum_t GetChecksum = (GetChecksum_t)0x411100;
const GetInteger_t GetInteger = (GetInteger_t)0x410D80;
const AddInteger_t AddInteger = (AddInteger_t)0x4121B0;

std::atomic<int>* Target(void* params) {
    uint32_t which = 0;
    GetChecksum(params, nullptr, kTarget, &which, 0);
    return which == kUi ? &g_ui : which == kGame ? &g_game : nullptr;
}

// Like the game's GetRandomMode (an option_read_script): put 'value' into the calling script's params.
bool __cdecl MTXE_GetBrightness(void* params, void* script) {
    auto* t = Target(params);
    void* out = script ? *(void**)((uint8_t*)script + 0x14) : nullptr;
    if (t && out) AddInteger(out, nullptr, kValue, t->load());
    return true;
}

bool __cdecl MTXE_SetBrightness(void* params, void* /*script*/) {
    auto* t = Target(params);
    int v = 100;
    if (t && GetInteger(params, nullptr, kValue, &v, 0)) {
        v = std::clamp(v, 50, 150);
        if (t->exchange(v) != v) {
            Save();
            Log("brightness: %s %d%%", t == &g_ui ? "UI" : "game", v);
        }
    }
    return true;
}

struct CFuncEntry { const char* name; bool(__cdecl* fn)(void*, void*); };
CFuncEntry g_funcs[] = {{"MTXE_GetBrightness", &MTXE_GetBrightness}, {"MTXE_SetBrightness", &MTXE_SetBrightness},
                         {"MTXE_GetOption", &MTXE_GetOption}, {"MTXE_SetOption", &MTXE_SetOption},
                         {"MTXE_ApplySettings", &MTXE_ApplySettings}, {"MTXE_MenuTitle", &MTXE_MenuTitle},
                         {"MTXE_PlayStationPad", &MTXE_PlayStationPad}, {"MTXE_MouseTarget", &MTXE_MouseTarget}, {"MTXE_MouseFocused", &MTXE_MouseFocused},
                         {"MTXE_ControllerPopupClosed", &MTXE_ControllerPopupClosed},
                         {"MTXE_MapperText", &MTXE_MapperText}, {"MTXE_MapperClosed", &MTXE_MapperClosed},
                         {"MTXE_PhotoMode", &MTXE_PhotoMode}, {"MTXE_PhotoGet", &MTXE_PhotoGet},
                         {"MTXE_PhotoSet", &MTXE_PhotoSet}, {"MTXE_PhotoBar", &MTXE_PhotoBar},
                         {"MTXE_PhotoPoseAnim", &MTXE_PhotoPoseAnim},
                         {"MTXE_PhotoExit", &MTXE_PhotoExit}, {"MTXE_PhotoKeyboard", &MTXE_PhotoKeyboard},
                         {"MTXE_PhotoPage", &MTXE_PhotoPage}, {"MTXE_PhotoPlayStation", &MTXE_PhotoPlayStation}};
using Register_t = void(__cdecl*)(const void* table, int count);
const Register_t RegisterCFuncs = (Register_t)0x409680;

void __cdecl RegisterHook(const void* table, int count) {
    RegisterCFuncs(table, count);
    RegisterCFuncs(g_funcs, (int)(sizeof g_funcs / sizeof g_funcs[0]));
}

// ---- UI: scale vertex colours -------------------------------------------------------------
constexpr int kStride = 0x1C, kDiffuse = 0x10, kMaxVerts = 0x400 * 4;
alignas(16) uint8_t g_verts[kMaxVerts * kStride];

// 4:3 UI on wide screens ([Display] UI4x3): the UI is laid out for 4:3 and drawn with pre-transformed
// (XYZRHW, pixels) vertices across the whole width. Squeeze each quad horizontally by (4/3) / aspect, so menus,
// HUD and text keep their shape. Vertices come in quads of 4 (text glyphs and sprites); a batch that isn't is
// one piece.
//  * Menus: every quad is squeezed the same way into the centred 4:3 area, so a menu keeps its own layout
//    exactly. Full-width quads (backgrounds, fades) are left full width. The side bars are filled with the
//    menu's own art (user's idea, 2026-12-19): each piece touching the screen's left or right edge is drawn a
//    second time, mirrored outward from the 4:3 edge; a piece narrower than the bar is not mirrored, its inner
//    side is carried on to the screen edge. Mirroring keeps the edge continuous (wood, metal, stripes). This replaces the earlier guess at
//    which pieces form a frame (joined by shared borders, looked up again next frame), which tore frames apart
//    (PDA pillars vs. top bar, offset backdrop strips) and lagged a frame behind on screen changes.
//  * Riding (bike physics running, no menu): the HUD goes to the corners. An element in the outer quarter of
//    the screen keeps its distance to that side (scaled), everything else is squeezed towards the centre.
//    An element is what sits together on screen, not a draw call: the game draws one string in several calls
//    ("Whee" + "lie: 157.5 ft." ended up apart, 2026-12-19 screenshot): grouped at the frame's end (same line,
//    gap under two line heights, or overlapping), the next frame places each quad by its group.
struct HudBox { float lo, hi, top, bot; int anchor; bool kept = false; bool sprite = false; };
struct UiQuad { float lo, hi, top, bot; uintptr_t tex; int side; };   // side: -1/1 mirrored into that bar
struct MirrorQuad { UINT first; int side; };
std::vector<HudBox> g_hudCur, g_hudPrev;   // render thread only (the game's)
// HUD pieces drawn against a screen edge (anchor = that edge: -1 / 1). Kept out of the elements; at frame end each
// gets the side its inner end follows (kEdgeFree: none, the draw call's side as before).
std::vector<HudBox> g_hudEdgeCur, g_hudEdgePrev;
constexpr int kEdgeFree = 2;
// An element that has had its place at a side for a third of a second keeps it: what comes and goes in the middle (the holeshot's sign, the
// start's countdown) reached the laps and the lap time on its line, made one element with them, and all of it went to the centre (user
// 2026-12-27: "the ui deforms to 4:3 margin on certain game events").
struct HudKept { HudBox box; int seen, gone; };
std::vector<HudKept> g_hudKept;
constexpr int kKeptAfter = 20, kKeptGone = 30;   // frames
// the kept element a piece belongs to, -1 none
int HudKeeper(const HudBox& q) {
    const float mx = (q.lo + q.hi) * 0.5f, my = (q.top + q.bot) * 0.5f, h = q.bot - q.top;
    for (size_t i = 0; i < g_hudKept.size(); ++i) {
        const HudKept& k = g_hudKept[i];
        const float kh = k.box.bot - k.box.top, m = kh * 0.15f;
        if (k.seen >= kKeptAfter && mx >= k.box.lo - m && mx <= k.box.hi + m && my >= k.box.top - m && my <= k.box.bot + m && h <= kh * 1.3f &&
            q.hi - q.lo <= (k.box.hi - k.box.lo) * 1.3f + kh) return (int)i;
    }
    return -1;
}
std::vector<UiQuad> g_uiCur;
std::unordered_map<uint64_t, uint8_t> g_mirSeen[2];   // [0] this frame, [1] last frame
constexpr size_t kHudMaxBoxes = 768, kUiMaxQuads = 2048;
D3DVIEWPORT9 g_hudVp{}, g_uiVp{};

int HudAnchor(float lo, float hi, const D3DVIEWPORT9& vp) {
    float x0 = (float)vp.X, w = (float)vp.Width, cx = x0 + w * 0.5f;
    if (hi < cx && lo < x0 + w * 0.25f) return -1;
    if (lo > cx && hi > x0 + w * 0.75f) return 1;
    return 0;
}

// F9 (game in front): write the last frame's UI quads to the log, in draw order, as the game drew them (before
// the 4:3 squeeze): bounds, size, texture, and whether the piece was mirrored into a side bar.
void UiDumpFrameEnd() {
    static bool f9Was = false;
    bool f9 = KeyHeld(VK_F9) || std::exchange(g_test.uiDump, false);   // keys.cpp (GetAsyncKeyState here stalled frames now and then)
    if (f9 && !f9Was) {
        Log("ui dump: %zu quads, viewport %lux%lu", g_uiCur.size(), g_uiVp.Width, g_uiVp.Height);
        for (const HudBox& e : g_hudEdgePrev)
            Log("  edge x %7.1f..%7.1f y %7.1f..%7.1f side %s", e.lo, e.hi, e.top, e.bot,
                e.anchor == kEdgeFree ? "free" : e.anchor < 0 ? "left" : e.anchor > 0 ? "right" : "centre");
        for (const HudBox& e : g_hudPrev)
            Log("  element x %7.1f..%7.1f y %7.1f..%7.1f side %s", e.lo, e.hi, e.top, e.bot,
                e.anchor < 0 ? "left" : e.anchor > 0 ? "right" : "centre");
        for (size_t i = 0; i < g_uiCur.size(); ++i) {
            const UiQuad& q = g_uiCur[i];
            Log("  q%-4zu x %7.1f..%7.1f y %7.1f..%7.1f (%5.0f x %4.0f) tex %08X%s", i, q.lo, q.hi, q.top, q.bot,
                q.hi - q.lo, q.bot - q.top, (unsigned)q.tex, q.side < 0 ? " mirrored left" : q.side > 0 ? " mirrored right" : "");
        }
    }
    f9Was = f9;
    g_uiCur.clear();
    g_mirSeen[1].swap(g_mirSeen[0]);
    g_mirSeen[0].clear();
}

// Edge pieces (bars drawn from a screen edge): the inner end follows what the bar holds, the widest element whose
// centre is inside it (the freestyle goal bar's box follows its text). Pieces that touch or nearly touch (that goal
// bar: box from the left edge, its bottom line, the line on to the right edge under the speedometer) form one bar and
// share one side so they stay joined (2026-12-20 screenshots: box went left with its text, line stayed squeezed, gap
// between them; the first fix only joined pieces overlapping in height, and the box and the thin line only touch).
// A bar holding no element follows the widest element it touches.
void HudEdgeFrameEnd() {
    g_hudEdgePrev.clear();
    std::vector<HudBox>& e = g_hudEdgeCur;
    const float w = (float)g_hudVp.Width, hgt = (float)g_hudVp.Height;
    const float hTol = w * 0.05f, vTol = hgt * 0.012f;
    auto touch = [&](const HudBox& a, const HudBox& b) {
        return std::max(a.lo, b.lo) - std::min(a.hi, b.hi) <= hTol && std::max(a.top, b.top) - std::min(a.bot, b.bot) <= vTol;
    };
    const size_t n = e.size();
    std::vector<float> ownW(n, -1);
    for (size_t i = 0; i < n; ++i) {
        HudBox& p = e[i];
        p.anchor = kEdgeFree;
        for (const HudBox& g : g_hudPrev) {
            if (g.top >= hgt || g.bot <= 0 || g.lo >= w || g.hi <= 0) continue;   // parked off screen ("Perfect!")
            const float mx = (g.lo + g.hi) * 0.5f, my = (g.top + g.bot) * 0.5f;
            if (mx >= p.lo - 1 && mx <= p.hi + 1 && my >= p.top - 1 && my <= p.bot + 1 && g.hi - g.lo > ownW[i]) {
                ownW[i] = g.hi - g.lo;
                p.anchor = g.anchor;
            }
        }
    }
    std::vector<int> root(n);
    for (size_t i = 0; i < n; ++i) root[i] = (int)i;
    auto find = [&](int i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            if (touch(e[i], e[j])) root[find((int)j)] = find((int)i);
    // The bar's pieces away from the edge (the goal bar's slanted corner, between its box and its line): they border edge
    // pieces exactly, join them into one bar and go with it.
    auto borders = [](const HudBox& g, const HudBox& p) {
        return (std::fabs(g.lo - p.hi) <= 2 || std::fabs(g.hi - p.lo) <= 2) &&
               std::min(g.bot, p.bot) - std::max(g.top, p.top) >= 0.5f * std::min(g.bot - g.top, p.bot - p.top);
    };
    for (const HudBox& g : g_hudPrev) {
        int first = -1;
        for (size_t i = 0; i < n; ++i)
            if (borders(g, e[i])) { if (first < 0) first = (int)i; else root[find((int)i)] = find(first); }
    }
    for (size_t r = 0; r < n; ++r) {
        if (find((int)r) != (int)r) continue;
        int side = kEdgeFree;
        float best = -1;
        for (size_t i = 0; i < n; ++i)   // the widest element a piece of this bar holds
            if (find((int)i) == (int)r && e[i].anchor != kEdgeFree && ownW[i] > best) { best = ownW[i]; side = e[i].anchor; }
        if (side == kEdgeFree)           // none: the widest element the bar touches
            for (const HudBox& g : g_hudPrev)
                for (size_t i = 0; i < n; ++i)
                    if (find((int)i) == (int)r && g.hi - g.lo > best && touch(g, e[i])) { best = g.hi - g.lo; side = g.anchor; }
        for (size_t i = 0; i < n; ++i)
            if (find((int)i) == (int)r) e[i].anchor = side;
    }
    for (HudBox& g : g_hudPrev)
        for (const HudBox& p : e)
            if (p.anchor != kEdgeFree && borders(g, p)) { g.anchor = p.anchor; break; }
    g_hudEdgePrev.swap(e);
    e.clear();
}
// How far apart two pieces of one line can be: two heights, of the smaller one, or of the taller one next to a dot or dash;
// never more than two of the largest letters. It was the taller one's: the speedometer (as tall as four letters) took in a
// freestyle trick's points in the middle of the screen and jumped towards them (2026-12-26 test photo).
float HudReach(float hi, float hj) {
    const float letter = g_hudVp.Height * 0.025f, letterMax = g_hudVp.Height * 0.075f, lo = std::min(hi, hj);
    return 2.0f * std::min(lo >= letter ? lo : std::max(hi, hj), letterMax);
}
bool HudSameLine(const HudBox& a, const HudBox& b) {   // or overlapping
    const float ha = a.bot - a.top, hb = b.bot - b.top, ov = std::min(a.bot, b.bot) - std::max(a.top, b.top);
    const float gap = std::max(a.lo, b.lo) - std::min(a.hi, b.hi);
    return ov > 0 && (gap <= 0 || (ov >= 0.5f * std::min(ha, hb) && gap <= HudReach(ha, hb)));
}

// Frame boundary (from DrawAllHook): group last frame's HUD quads into elements.
void HudFrameEnd() {
    { PerfScope ps(kPerfF9); UiDumpFrameEnd(); }
    PerfScope ps(kPerfFrameEnd);
    g_hudPrev.clear();
    std::vector<HudBox>& b = g_hudCur;
    const size_t n = b.size();
    if (!n || !g_hudVp.Width) {
        std::erase_if(g_hudKept, [](HudKept& k) { return ++k.gone > kKeptGone || k.seen < kKeptAfter; });
        b.clear();
        HudEdgeFrameEnd();
        return;
    }
    std::sort(b.begin(), b.end(), [](const HudBox& a, const HudBox& c) { return a.top < c.top; });
    std::vector<int> root(n);
    for (size_t i = 0; i < n; ++i) root[i] = (int)i;
    auto find = [&](int i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
    std::vector<int> own(n), first(g_hudKept.size(), -1);   // the kept element of each piece; its first piece
    for (size_t i = 0; i < n; ++i) {
        own[i] = HudKeeper(b[i]);
        if (own[i] < 0) continue;
        if (first[own[i]] < 0) first[own[i]] = (int)i; else root[find((int)i)] = find(first[own[i]]);
    }
    const float mid = g_hudVp.X + g_hudVp.Width * 0.5f, wide = g_hudVp.Width * 0.05f;
    // a picture across the middle (a sign) takes in what lies on it, not what stands beside it
    auto apart = [&](const HudBox& s, const HudBox& o) {
        const float m = (o.lo + o.hi) * 0.5f;
        return s.sprite && s.lo < mid - wide && s.hi > mid + wide && (m < s.lo || m > s.hi);
    };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n && b[j].top < b[i].bot; ++j)   // overlapping vertically
            if (own[i] < 0 && own[j] < 0 && HudSameLine(b[i], b[j]) && !apart(b[i], b[j]) && !apart(b[j], b[i])) root[find((int)j)] = find((int)i);
    std::vector<HudBox> g(n, HudBox{1e9f, -1e9f, 1e9f, -1e9f, 0});
    auto add = [](HudBox& e, const HudBox& p) {
        e.lo = std::min(e.lo, p.lo); e.hi = std::max(e.hi, p.hi);
        e.top = std::min(e.top, p.top); e.bot = std::max(e.bot, p.bot);
    };
    for (size_t i = 0; i < n; ++i) add(g[find((int)i)], b[i]);
    // new pieces beside a kept element (a number with one more figure) join it, if it stays at its side with them
    for (size_t k = 0; k < g_hudKept.size(); ++k) {
        if (first[k] < 0) continue;
        const int r = find(first[k]);
        for (size_t i = 0; i < n; ++i) {
            if (own[i] >= 0 || find((int)i) != (int)i || (int)i == r || !HudSameLine(g[r], g[i]) || g[i].bot - g[i].top > (g[r].bot - g[r].top) * 1.3f) continue;
            HudBox both = g[r];
            add(both, g[i]);
            if (HudAnchor(both.lo, both.hi, g_hudVp) != g_hudKept[k].box.anchor) continue;
            root[i] = r;
            g[r] = both;
        }
    }
    // Lists (race results, standings) move as one: rows stacked right under each other, about as tall, with a left
    // or right edge in common. Row by row, each took the side its own width suggested: rows with short names went
    // to the left corner, long ones stayed (2026-12-19 screenshot: places 3-5 of 8 at the screen's edge).
    std::vector<int> el;
    for (size_t i = 0; i < n; ++i)
        if (root[i] == (int)i) el.push_back((int)i);
    std::sort(el.begin(), el.end(), [&](int a, int c) { return g[a].top < g[c].top; });
    const size_t m = el.size();
    std::vector<int> list(m);
    for (size_t i = 0; i < m; ++i) list[i] = (int)i;
    auto lfind = [&](int i) { while (list[i] != i) i = list[i] = list[list[i]]; return i; };
    for (size_t a = 0; a < m; ++a)
        for (size_t c = a + 1; c < m; ++c) {
            const HudBox &e = g[el[a]], &f = g[el[c]];
            const float he = e.bot - e.top, hf = f.bot - f.top, h = std::max(he, hf);
            if (h <= 0 || std::fabs(he - hf) > 0.25f * h) continue;
            const float vgap = f.top - e.bot;
            if (vgap < -0.3f * h || vgap > 0.8f * h) continue;
            if (std::fabs(e.lo - f.lo) <= 0.5f * h || std::fabs(e.hi - f.hi) <= 0.5f * h) list[lfind((int)c)] = lfind((int)a);
        }
    std::vector<HudBox> span(m, HudBox{1e9f, -1e9f, 0, 0, 0});
    for (size_t i = 0; i < m; ++i) {
        HudBox& s = span[lfind((int)i)];
        s.lo = std::min(s.lo, g[el[i]].lo);
        s.hi = std::max(s.hi, g[el[i]].hi);
    }
    std::vector<int> side(m, kEdgeFree), keeper(m, -1);   // a kept element's side goes for its whole list
    for (size_t k = 0; k < g_hudKept.size(); ++k)
        for (size_t i = 0; first[k] >= 0 && i < m; ++i)
            if (el[i] == find(first[k])) { keeper[i] = (int)k; side[lfind((int)i)] = g_hudKept[k].box.anchor; }
    for (HudKept& k : g_hudKept) ++k.gone;
    const size_t known = g_hudKept.size();
    for (size_t i = 0; i < m; ++i) {   // each row keeps its own box (what it covers), with its list's side
        HudBox e = g[el[i]];
        const HudBox& s = span[lfind((int)i)];
        const int ls = side[lfind((int)i)];
        e.anchor = keeper[i] >= 0 ? g_hudKept[keeper[i]].box.anchor : ls != kEdgeFree ? ls : HudAnchor(s.lo, s.hi, g_hudVp);
        e.kept = keeper[i] >= 0;
        g_hudPrev.push_back(e);
        if (e.kept) { HudKept& k = g_hudKept[keeper[i]]; k.box = e; k.gone = 0; continue; }
        if (!e.anchor) continue;
        size_t k = 0;   // on its way to be kept: in about the same place as last frame, at the same side
        for (; k < known; ++k) {
            const HudBox& o = g_hudKept[k].box;
            const float both = (std::min(o.hi, e.hi) - std::max(o.lo, e.lo)) * std::max(std::min(o.bot, e.bot) - std::max(o.top, e.top), 0.0f);
            const float larger = std::max((o.hi - o.lo) * (o.bot - o.top), (e.hi - e.lo) * (e.bot - e.top));
            if (g_hudKept[k].seen < kKeptAfter && g_hudKept[k].gone && o.anchor == e.anchor && both > larger * 0.6f) break;
        }
        if (k < known) { g_hudKept[k].box = e; ++g_hudKept[k].seen; g_hudKept[k].gone = 0; }
        else if (g_hudKept.size() < 64) g_hudKept.push_back({e, 1, 0});
    }
    std::erase_if(g_hudKept, [](const HudKept& k) { return k.gone > (k.seen < kKeptAfter ? 0 : kKeptGone); });
    b.clear();
    HudEdgeFrameEnd();
}

// g_mirSeen: side-fill candidates seen last frame (texture + rounded bounds): only a piece that stays put is mirrored, so
// menu pages sliding in and out (2026-12-19 screenshot: mirrored, smeared text mid-transition) never are.
uint64_t MirKey(const UiQuad& r) {
    auto c = [](float f) { return (uint64_t)(uint16_t)(int16_t)std::lround(f); };
    return (uint64_t)(uint32_t)r.tex * 0x9E3779B97F4A7C15ull ^ (c(r.lo) | c(r.hi) << 16 | c(r.top) << 32 | c(r.bot) << 48);
}

// A menu quad partly off screen is cut at the screen edge (texture coordinates follow), as on a 4:3 screen;
// one completely off screen is collapsed. Axis-aligned quads only (x at two values, u the same at each).
void ClipQuadX(uint8_t* v, UINT q, float a, float b) {
    float lo = 1e9f, hi = -1e9f;
    for (UINT i = q; i < q + 4; ++i) { float x = *(float*)(v + i * kStride); lo = std::min(lo, x); hi = std::max(hi, x); }
    if (hi - lo < 0.5f || (lo >= a && hi <= b)) return;
    float uLo = 0, uHi = 0;
    bool haveLo = false, haveHi = false;
    for (UINT i = q; i < q + 4; ++i) {
        const uint8_t* p = v + i * kStride;
        float x = *(const float*)p, u = *(const float*)(p + 0x14);
        bool atLo = std::fabs(x - lo) < 0.01f, atHi = std::fabs(x - hi) < 0.01f;
        if (atLo) { if (haveLo && std::fabs(u - uLo) > 1e-4f) return; uLo = u; haveLo = true; }
        else if (atHi) { if (haveHi && std::fabs(u - uHi) > 1e-4f) return; uHi = u; haveHi = true; }
        else return;   // rotated or skewed: left as it is
    }
    float nlo = std::max(lo, a), nhi = std::min(hi, b);
    for (UINT i = q; i < q + 4; ++i) {
        uint8_t* p = v + i * kStride;
        float& x = *(float*)p;
        float& u = *(float*)(p + 0x14);
        if (nlo >= nhi) { x = a; continue; }   // nothing left on screen: zero width, not drawn
        float nx = std::fabs(x - lo) < 0.01f ? nlo : nhi;
        u = uLo + (nx - lo) / (hi - lo) * (uHi - uLo);
        x = nx;
    }
}

// Photo mode's page has fixed places, not the HUD's grouping (1.5.1; user 2026-12-22: "photo mode is displaying on 4:3
// margins again", "it deforms the menu slightly at the top while displaying the confirmation text"). A group takes in what
// is on its line within two heights of the taller piece; the panel is 420 px tall, so race HUD pieces and the "saved to"
// note joined it, the group reached over the middle and the panel (or its title and tabs) went to the centre.
// Layout as in tools\menu_settings.py, 640x480: the panel x 12..283, y 36..245 -> left (-1); the note's line, y 72, right of
// the panel -> right (1), the help bar -> the middle (0). 2: neither, placed like the HUD.
int PhotoPlace(const UiQuad& r, const D3DVIEWPORT9& vp, bool text) {
    const float k = 640.0f / vp.Width, m = 480.0f / vp.Height;
    const float lo = (r.lo - vp.X) * k, hi = (r.hi - vp.X) * k, y = ((r.top + r.bot) * 0.5f - vp.Y) * m;
    const bool note = text && y >= 62.0f && y <= 82.0f;
    if (note && lo >= 283.0f) return 1;
    // the help bar's line: with the keys' names it reaches the outer quarter of the screen, and went to the sides in pieces
    if (text && y >= 425.0f && y <= 455.0f) return 0;
    // up to 330: the panel's right edge piece is wider than its art, and "background blur" ends just past the panel
    if (hi <= (note ? 286.0f : 330.0f) && y >= 34.0f && y <= 250.0f) return -1;
    return 2;
}

// The game's own frame is drawing its 2D (DrawAllHook). Loading screens are drawn outside it, one draw per letter, and with
// no frame ends: within 20 s of a ride each letter went to a side of its own, by its place or by the HUD's last elements
// (user 2026-12-22: "the loading messages separate themselves so the text becomes deformed with gaps"). A menu page then.
bool g_frameUi = false;
// A menu or a box over the ride, laid out as a menu. A box of the pause menu ("Leave Area") comes up with the menu itself closed: its frame
// counted as the ride's HUD and came apart, corners to the sides, middle in the middle (user 2026-12-27: "the quit confirmation where it
// looks deformed").
bool g_menuBox = false;
// A conversation (career goals: "Baja Bob says:"): its band runs across the whole screen, with the text and the buttons in the 4:3 middle. As HUD each
// piece of it went to a side of its own: words torn apart, the band in overlapping steps (user's screenshots 2026-12-28). The game takes the HUD
// away first (motox_clear_HUD).
bool g_talkBox = false;
// The box "Completed!" / "Failed!" at the end of a challenge, in the middle over the ride with the HUD still there: its frame's corners went to the sides
// of the screen and its text stayed (user 2026-12-28: "the 'challenge completed' popup is deformed"). What lies in its part of the screen stays together.
bool g_popBox = false;
bool InPopBox(float x, float y, const D3DVIEWPORT9& vp) {   // (up to 544 of 640 wide, its middle at 220 of 480; the speedometer begins below 340)
    const float u = (x - vp.X) / vp.Width, v = (y - vp.Y) / vp.Height;
    return g_popBox && u > 0.06f && u < 0.94f && v > 0.14f && v < 0.71f;
}
bool PopPiece(const HudBox& b, const D3DVIEWPORT9& vp) {   // ... but what the HUD has had there for a while (lap times, a score) keeps its side
    return InPopBox((b.lo + b.hi) * 0.5f, (b.top + b.bot) * 0.5f, vp) && HudKeeper(b) < 0;
}
const void* ScreenElement(uint32_t id) {
    void* reg = *(void**)0x66F688;
    return reg ? ((void*(__fastcall*)(void*, void*, uint32_t))0x4209C0)(reg, nullptr, id) : nullptr;
}
bool g_loadDrew = false;   // test load=N: a loading screen's UI was drawn since the last Present

// Squeezes the batch in place. Menus: pieces to mirror into the side bars go to *mirror (quad batches only).
// text: the batch is text (never mirrored).
void Keep43(uint8_t* v, UINT n, const D3DVIEWPORT9& vp, bool hud, uintptr_t tex, std::vector<MirrorQuad>* mirror,
            bool text = false) {
    float w = (float)vp.Width, h = (float)vp.Height;
    if (h <= 0 || w / h <= 4.0f / 3.0f + 0.01f) return;
    const float s = (4.0f / 3.0f) / (w / h), x0 = (float)vp.X, x1 = vp.X + w, cx = vp.X + w * 0.5f;
    const float left = x0 + w * 0.02f, right = x0 + w * 0.98f, edge = w * 0.003f;
    const UINT group = n % 4 == 0 ? 4 : n;
    auto squeeze = [&](float x) { return cx + (x - cx) * s; };
    auto unseen = [&](UINT q) {   // faded out: no part of any element
        for (UINT i = q; i < q + group; ++i) if (*(const uint32_t*)(v + i * kStride + kDiffuse) >> 24) return false;
        return true;
    };
    auto measure = [&](UINT q, UiQuad& r) {
        r = {1e9f, -1e9f, 1e9f, -1e9f, tex, 0};
        for (UINT i = q; i < q + group; ++i) {
            const uint8_t* p = v + i * kStride;
            float x = *(const float*)p, y = *(const float*)(p + 4);
            r.lo = std::min(r.lo, x); r.hi = std::max(r.hi, x); r.top = std::min(r.top, y); r.bot = std::max(r.bot, y);
        }
    };
    g_uiVp = vp;
    const bool photo = hud && group == 4 && PhotoActive();
    int batch = 0;   // HUD: the draw call's own side: -1 left, 1 right, 0 centre (quads not seen last frame)
    const bool talk = hud && g_talkBox;
    if (hud) g_hudVp = vp;
    if (hud && !talk) {
        float blo = 1e9f, bhi = -1e9f;
        UiQuad r;
        for (UINT q = 0; q < n; q += group) {
            measure(q, r);
            if (r.lo <= left && r.hi >= right) continue;
            if ((photo && PhotoPlace(r, vp, text) != 2) || unseen(q) || PopPiece({r.lo, r.hi, r.top, r.bot, 0}, vp)) continue;
            blo = std::min(blo, r.lo); bhi = std::max(bhi, r.hi);
            // A piece on the screen edge stays there (below) and joins no element: the freestyle goal bar's line runs
            // under the speedometer to the right edge and pulled it to the centre with the bar (2026-12-20 screenshot).
            if (group == 4 && !text && (std::fabs(r.lo - x0) <= edge || std::fabs(r.hi - x1) <= edge)) {
                if (g_hudEdgeCur.size() < kHudMaxBoxes) g_hudEdgeCur.push_back({r.lo, r.hi, r.top, r.bot, 0});
                continue;
            }
            if (g_hudCur.size() < kHudMaxBoxes) g_hudCur.push_back({r.lo, r.hi, r.top, r.bot, 0, false, !text});
        }
        batch = HudAnchor(blo, bhi, vp);
    }
    // Text: the letters of a line (drawn one after the other) take one side together, the one most of them have. Each by its own
    // place, a line in motion came apart where last frame's elements ended (2026-12-26 test photo: a trick's points flying to
    // the score, "12 50" in the middle and "0 X 12" on the right).
    static std::vector<int> lineSide;   // render thread only; per quad
    lineSide.clear();
    if (hud && !talk && text && group == 4) {
        HudBox line{}, last{};
        UINT first = 0;
        int votes[3] = {};
        auto close = [&](UINT end) {
            int side = HudAnchor(line.lo, line.hi, vp), best = 0;
            for (int k = 0; k < 3; ++k) if (votes[k] > best) { best = votes[k]; side = k - 1; }
            if (!best && InPopBox(line.lo, line.top, vp) && InPopBox(line.hi, line.bot, vp)) side = 0;   // a line of the box, all of it
            for (UINT q = first; q < end; q += 4) lineSide.push_back(side);
            votes[0] = votes[1] = votes[2] = 0;
            first = end;
        };
        for (UINT q = 0; q < n; q += 4) {
            UiQuad r;
            measure(q, r);
            const HudBox b{r.lo, r.hi, r.top, r.bot, 0};
            if (q && !HudSameLine(last, b)) close(q);
            if (q == first) line = b;
            else { line.lo = std::min(line.lo, b.lo); line.hi = std::max(line.hi, b.hi); }
            last = b;
            const float mx = (r.lo + r.hi) * 0.5f, my = (r.top + r.bot) * 0.5f;
            if (const int k = HudKeeper(b); k >= 0) ++votes[g_hudKept[k].box.anchor + 1];
            else for (const HudBox& e : g_hudPrev)
                if (!e.kept && mx >= e.lo - 1 && mx <= e.hi + 1 && my >= e.top - 1 && my <= e.bot + 1) { ++votes[e.anchor + 1]; break; }
        }
        close(n);
    }
    for (UINT q = 0; q < n; q += group) {
        UiQuad r;
        measure(q, r);
        if (r.lo <= left && r.hi >= right) {   // full width: fills the screen as drawn
            if (g_uiCur.size() < kUiMaxQuads) g_uiCur.push_back(r);
            continue;
        }
        if (!hud) {
            // Mirrored into a side bar: big still pieces touching the edge (frames, panels, backdrops), not text,
            // not small items (a row of rider dots running off screen), not anything moving.
            if (mirror && group == 4 && !text && r.bot - r.top >= h * 0.10f) {
                int side = r.lo <= x0 + edge ? -1 : r.hi >= x1 - edge ? 1 : 0;
                if (side) {
                    uint64_t key = MirKey(r);
                    g_mirSeen[0][key] = 1;
                    if (g_mirSeen[1].count(key)) { r.side = side; mirror->push_back({q, side}); }
                }
            }
            if (g_uiCur.size() < kUiMaxQuads) g_uiCur.push_back(r);
            if (group == 4) ClipQuadX(v, q, x0, x1);
            for (UINT i = q; i < q + group; ++i) { float& x = *(float*)(v + i * kStride); x = squeeze(x); }
            continue;
        }
        if (g_uiCur.size() < kUiMaxQuads) g_uiCur.push_back(r);
        if (const int place = photo ? PhotoPlace(r, vp, text) : 2; place != 2) {
            for (UINT i = q; i < q + group; ++i) {
                float& x = *(float*)(v + i * kStride);
                x = place < 0 ? x0 + (x - x0) * s : place > 0 ? x1 - (x1 - x) * s : squeeze(x);
            }
            continue;
        }
        int anchor = batch;
        float mx = (r.lo + r.hi) * 0.5f, my = (r.top + r.bot) * 0.5f;
        const bool pop = hud && lineSide.empty() && PopPiece({r.lo, r.hi, r.top, r.bot, 0}, vp);
        if (talk || pop) anchor = 0;
        else if (!lineSide.empty()) anchor = lineSide[q / 4];
        else if (const int k = HudKeeper({r.lo, r.hi, r.top, r.bot, 0}); k >= 0) anchor = g_hudKept[k].box.anchor;
        else for (const HudBox& e : g_hudPrev)
            if (!e.kept && mx >= e.lo - 1 && mx <= e.hi + 1 && my >= e.top - 1 && my <= e.bot + 1) { anchor = e.anchor; break; }
        // A piece's side drawn exactly on the screen edge stays on it (bars that run to the edge, like the freestyle
        // goal bar: red box from the left edge, line to the right one; squeezed with their text they left both
        // corners empty, 2026-12-20 screenshot). Pieces still sliding in from off screen are left alone.
        const bool quad = group == 4 && !text;
        if (quad && !talk && !pop && (std::fabs(r.lo - x0) <= edge || std::fabs(r.hi - x1) <= edge))   // an edge piece: its inner end
            for (const HudBox& e : g_hudEdgePrev)
                if (std::fabs(e.lo - r.lo) < 1 && std::fabs(e.hi - r.hi) < 1 && std::fabs(e.top - r.top) < 1 &&
                    std::fabs(e.bot - r.bot) < 1) {
                    if (e.anchor != kEdgeFree) anchor = e.anchor;
                    break;
                }
        for (UINT i = q; i < q + group; ++i) {
            float& x = *(float*)(v + i * kStride);
            if (quad && std::fabs(x - x0) <= edge) { x = x0; continue; }
            if (quad && std::fabs(x - x1) <= edge) { x = x1; continue; }
            x = anchor < 0 ? x0 + (x - x0) * s : anchor > 0 ? x1 - (x1 - x) * s : squeeze(x);
        }
    }
}

// Side bars: the mirrored copies of the edge pieces, drawn right after their batch with the same render state.
// verts = the batch as drawn (squeezed, colours scaled). Triangle lists only (the UI's quads).
alignas(16) uint8_t g_mirVerts[2 * kMaxVerts * kStride];
std::vector<uint8_t> g_mirIdx;
std::vector<int> g_mirMap, g_mirExt;   // batch vertex -> mirrored copy / its extension to the screen edge
void DrawSideFill(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT nVerts, UINT nPrims, const void* idx,
                  D3DFORMAT idxFmt, const uint8_t* verts, const std::vector<MirrorQuad>& mirror, const D3DVIEWPORT9& vp) {
    if (mirror.empty() || type != D3DPT_TRIANGLELIST || !idx || (idxFmt != D3DFMT_INDEX16 && idxFmt != D3DFMT_INDEX32)) return;
    float w = (float)vp.Width, h = (float)vp.Height;
    const float s = (4.0f / 3.0f) / (w / h), x0 = (float)vp.X, x1 = vp.X + w, cx = vp.X + w * 0.5f;
    const float L43 = cx + (x0 - cx) * s, R43 = cx + (x1 - cx) * s, bar = L43 - x0;
    if (bar < 1) return;
    g_mirMap.assign(nVerts, -1);
    g_mirExt.assign(nVerts, -1);
    UINT out = 0;
    for (const MirrorQuad& m : mirror) {
        if (m.first + 4 > nVerts) continue;
        float lo = 1e9f, hi = -1e9f;
        for (UINT i = m.first; i < m.first + 4; ++i) { float x = *(const float*)(verts + i * kStride); lo = std::min(lo, x); hi = std::max(hi, x); }
        float qw = hi - lo;
        if (qw < 0.5f) continue;
        // Narrower than the bar (a frame's corner, the end of a top bar): not mirrored (a mirrored PDA corner left a
        // pillar stub beside the frame, 2026-12-19 screenshots; stretched it was a 3x wide stub). Its inner side,
        // one texture column, is carried from the piece to the screen edge instead, so the bar or the wood grain
        // runs straight on. Axis-aligned only. Wider pieces are mirrored outward from the 4:3 edge.
        if (m.side < 0 ? L43 - qw > x0 + 0.5f : R43 + qw < x1 - 0.5f) {
            float inner = m.side < 0 ? hi : lo, outer = m.side < 0 ? lo : hi, uIn = 0;
            bool ok = true, have = false;
            for (UINT i = m.first; i < m.first + 4 && ok; ++i) {
                const uint8_t* p = verts + i * kStride;
                float x = *(const float*)p, u = *(const float*)(p + 0x14);
                bool atLo = std::fabs(x - lo) < 0.01f, atHi = std::fabs(x - hi) < 0.01f;
                if (!atLo && !atHi) ok = false;
                else if (std::fabs(x - inner) < 0.01f) { if (have && std::fabs(u - uIn) > 1e-4f) ok = false; uIn = u; have = true; }
            }
            if (!ok || !have) continue;
            for (UINT i = m.first; i < m.first + 4; ++i) {
                uint8_t* d = g_mirVerts + out * kStride;
                std::memcpy(d, verts + i * kStride, kStride);
                float& x = *(float*)d;
                x = std::fabs(x - inner) < 0.01f ? (m.side < 0 ? x0 : x1) : outer;
                *(float*)(d + 0x14) = uIn;
                g_mirExt[i] = (int)out++;
            }
            continue;
        }
        for (UINT i = m.first; i < m.first + 4; ++i) {
            uint8_t* d = g_mirVerts + out * kStride;
            std::memcpy(d, verts + i * kStride, kStride);
            float& x = *(float*)d;
            x = m.side < 0 ? L43 - (x - L43) : R43 + (R43 - x);   // texture coordinates stay: a mirror image
            g_mirMap[i] = (int)out++;
        }
    }    if (!out) return;
    const size_t isz = idxFmt == D3DFMT_INDEX16 ? 2 : 4;
    g_mirIdx.clear();
    UINT tris = 0;
    auto at = [&](UINT k) { return isz == 2 ? (UINT)((const uint16_t*)idx)[k] : ((const uint32_t*)idx)[k]; };
    auto put = [&](int v) {
        uint32_t u = (uint32_t)v;
        g_mirIdx.insert(g_mirIdx.end(), (const uint8_t*)&u, (const uint8_t*)&u + isz);   // little endian: low bytes first
    };
    for (UINT t = 0; t < nPrims; ++t) {
        UINT a = at(t * 3), b = at(t * 3 + 1), c = at(t * 3 + 2);
        if (a >= nVerts || b >= nVerts || c >= nVerts) continue;
        for (const std::vector<int>* map : {&g_mirMap, &g_mirExt}) {
            int ma = (*map)[a], mb = (*map)[b], mc = (*map)[c];
            if (ma < 0 || mb < 0 || mc < 0) continue;
            put(ma); put(mc); put(mb);   // mirrored: swap two corners to keep the winding (in case culling is on)
            ++tris;
        }
    }
    if (tris) dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, out, tris, g_mirIdx.data(), idxFmt, g_mirVerts, kStride);
}

// Pictures smaller than their texture (a key half: 25 of 32 pixels) have leftover pixels beside them. Drawn larger, the last
// screen pixel at that edge took some of them in: thin dark lines down the middle of the on-screen keyboard's keys, light ones
// beside them (user 2026-12-26: "weird black unseams on the buttons"; the original has them too, fainter without the squeeze).
// An edge inside the texture ends half a texel earlier. True if one of the quads needs it (check only, without v).
bool TrimQuads(IDirect3DDevice9* dev, const uint8_t* in, uint8_t* v, UINT n) {
    auto inside = [](float a) { return a > 0.002f && a < 0.998f; };
    float du = 0, dv = 0;
    for (UINT q = 0; q + 4 <= n; q += 4) {
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (UINT i = q; i < q + 4; ++i)
            for (int k = 0; k < 2; ++k) {
                const float a = *(const float*)(in + i * kStride + 0x14 + 4 * k);
                lo[k] = std::min(lo[k], a); hi[k] = std::max(hi[k], a);
            }
        if (!inside(lo[0]) && !inside(hi[0]) && !inside(lo[1]) && !inside(hi[1])) continue;
        if (!v) return true;
        if (du == 0) {
            IDirect3DBaseTexture9* t = nullptr;
            D3DSURFACE_DESC d{};
            if (FAILED(dev->GetTexture(0, &t)) || !t) return false;
            const bool ok = t->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(((IDirect3DTexture9*)t)->GetLevelDesc(0, &d)) && d.Width && d.Height;
            t->Release();
            if (!ok) return false;
            du = 0.5f / d.Width; dv = 0.5f / d.Height;
        }
        for (int k = 0; k < 2; ++k) {
            const float half = k ? dv : du;
            if (hi[k] - lo[k] < 6 * half) continue;   // three texels or less: as it is
            for (UINT i = q; i < q + 4; ++i) {
                float& a = *(float*)(v + i * kStride + 0x14 + 4 * k);
                if (a == hi[k] && inside(a)) a -= half;
                else if (a == lo[k] && inside(a)) a += half;
            }
        }
    }
    return true;
}

bool g_textDraw = false;   // render thread: the current UiDraw call is the text batch (0x5B00D8)
HRESULT __stdcall UiDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT minIdx, UINT nVerts, UINT nPrims,
                         const void* idx, D3DFORMAT idxFmt, const void* verts, UINT stride) {
    if (PhotoHidesGameUi()) return D3D_OK;   // photo mode, Hide: no HUD / messages
    const int64_t own0 = PerfNow();
    if (!g_textDraw && g_frameUi && nVerts == 4 && stride == kStride && verts && g_hudVp.Width) {   // a sprite: the dial?
        float lo = 1e9f, hi = -1e9f, top = 1e9f, bot = -1e9f;
        for (UINT i = 0; i < 4; ++i) {
            const float* p = (const float*)((const uint8_t*)verts + i * kStride);
            lo = std::min(lo, p[0]); hi = std::max(hi, p[0]); top = std::min(top, p[1]); bot = std::max(bot, p[1]);
        }
        if (UnitsDialSize((hi - lo) * 640.0f / g_hudVp.Width, (bot - top) * 480.0f / g_hudVp.Height)) UnitsUiDraw(dev);
    }
    int f = g_ui.load();
    bool fit = g_cfg.uiKeep43 && stride == kStride && nVerts <= (UINT)kMaxVerts && verts;
    D3DVIEWPORT9 vp{};
    if (fit && (FAILED(dev->GetViewport(&vp)) || !vp.Height || (float)vp.Width / vp.Height <= 4.0f / 3.0f + 0.01f)) fit = false;
    static std::vector<MirrorQuad> mirror;   // render thread only
    mirror.clear();
    if (fit) {
        std::memcpy(g_verts, verts, (size_t)nVerts * stride);
        // Only its address: identifies the picture. From the game's own note of what it bound (0x5BAF90): no reference to
        // take and give back for every sprite, as with dev->GetTexture.
        const void* const tex = *(void* const*)0x765830;
        // photo mode too (user 2026-12-21: the panel to the upper left, not inside the 4:3 margins): placed like the
        // HUD, the panel keeps its distance to the left edge, the help line stays centred, the toast goes right
        // A crash (the fall off the bike) stops the bike's physics until the respawn: still the HUD (user 2026-12-21:
        // the speedometer went back to the 4:3 place while falling, then out to the corner on the respawn)
        // From the level's first ridden moment on, not only for 20 s after the last one: a finish or a replay may take longer.
        static bool ridden = false;
        if (GameInFrontEnd() || GameInPaddock()) ridden = false; else if (MsSincePlayerRiding() < 250) ridden = true;
        bool hud = (ridden && (!(GameMenuOpen() || g_menuBox) || g_test.loadShot) && !GameInFrontEnd() &&
                    (g_frameUi || g_test.loadShot == 2)) || PhotoActive() ||
                   (g_frameUi && g_talkBox && !GameInFrontEnd());   // (the first training race pauses during some of its pages)
        if (!g_frameUi) g_loadDrew = true;
        Keep43(g_verts, nVerts, vp, hud, (uintptr_t)tex, hud ? nullptr : &mirror, g_textDraw);
        verts = g_verts;
    }
    if (f != 100 && stride == kStride && nVerts <= (UINT)kMaxVerts && verts) {
        if (!fit) std::memcpy(g_verts, verts, (size_t)nVerts * stride);
        for (UINT i = 0; i < nVerts; ++i) {
            uint32_t& c = *(uint32_t*)(g_verts + i * stride + kDiffuse);
            uint32_t r = std::min(255u, ((c >> 16) & 0xFF) * f / 100), g = std::min(255u, ((c >> 8) & 0xFF) * f / 100),
                     b = std::min(255u, (c & 0xFF) * f / 100);
            c = (c & 0xFF000000u) | r << 16 | g << 8 | b;
        }
        verts = g_verts;
    }
    if (!g_textDraw && stride == kStride && nVerts <= (UINT)kMaxVerts && nVerts % 4 == 0 && verts && TrimQuads(dev, (const uint8_t*)verts, nullptr, nVerts)) {
        if (verts != g_verts) { std::memcpy(g_verts, verts, (size_t)nVerts * stride); verts = g_verts; }
        TrimQuads(dev, g_verts, g_verts, nVerts);
    }
    PerfAddOwn(kPerfUi, PerfNow() - own0);
    HRESULT hr = dev->DrawIndexedPrimitiveUP(type, minIdx, nVerts, nPrims, idx, idxFmt, verts, stride);
    if (fit && !mirror.empty()) { PerfScope ps(kPerfSideFill); DrawSideFill(dev, type, nVerts, nPrims, idx, idxFmt, (const uint8_t*)verts, mirror, vp); }
    return hr;
}
HRESULT __stdcall UiDrawText(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT minIdx, UINT nVerts, UINT nPrims,
                             const void* idx, D3DFORMAT idxFmt, const void* verts, UINT stride) {
    g_textDraw = true;
    HRESULT hr = UiDraw(dev, type, minIdx, nVerts, nPrims, idx, idxFmt, verts, stride);
    g_textDraw = false;
    return hr;
}

// ---- Game: full-screen pass over the 3D world ---------------------------------------------
using DrawAll_t = void(__cdecl*)();
const DrawAll_t DrawAll = (DrawAll_t)0x5BF180;

}  // namespace

bool GameTalking() { return g_talkBox; }

float GameExposure() {
    if (g_cfg.lighting == Config::Lighting::PS2) return 1.0f;
    const int v = g_game.load();
    return v == 100 ? 1.0f : std::pow(2.0f, (v - 100) / 50.0f);
}

float GameContrast() {
    if (g_cfg.lighting == Config::Lighting::PS2 || TestOff(kOffPunch)) return 0;
    return std::clamp(g_test.on && g_test.contrast >= 0 ? g_test.contrast : g_cfg.contrast, 0, 10) * 0.078f;   // (more would cut off the brightest parts)
}

// test load=N: the loading screen of the test ride and, later, the HUD, just before they are shown
void BrightnessTestPresent(IDirect3DDevice9* dev) {
    const bool load = g_loadDrew;
    g_loadDrew = false;
    if (const char* what = std::exchange(g_test.shot, nullptr); what && dev)   // menu / freestyle tests
        Log("test: photo (%s) %s", what, PhotoFxCapture(dev) ? "taken" : "failed");
    if (!g_test.loadShot || !dev || GetTickCount() - g_test.t0 < g_test.rideAt * 1000u) return;
    static int loads = 0, huds = 0;
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (load && loads < 3 && now - last > 150) {
        ++loads;
    } else if (!load && loads && !huds && !GameInFrontEnd() && now - last > 9000) {
        ++huds;
    } else return;
    last = now;
    Log("load test: thread %lu, device %p (game's %p, lost %d)", GetCurrentThreadId(), dev, *(void**)0x79CC4C, *(volatile uint8_t*)0x7656E4);
    LogFlush();
    Log("load test: photo of the %s (riding %lu ms ago) %s", load ? "loading screen" : "HUD", MsSincePlayerRiding(),
        PhotoFxCapture(dev) ? "taken" : "failed");
}

void BrightnessBlend(IDirect3DDevice9* dev, float f, unsigned less) {
    if ((f == 1.0f && !less) || !dev) return;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;   // the blur path renders into a texture: use what's bound
    D3DSURFACE_DESC d{};
    rt->GetDesc(&d);
    rt->Release();
    // State blocks must not outlive a device Reset, so this one lives for a single frame.
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    D3DVIEWPORT9 vp{0, 0, d.Width, d.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);   // RGB only, keep destination alpha
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    unsigned v;
    if (less) {   // dest - less
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_REVSUBTRACT);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        v = less;
    } else if (f < 1.0f) {   // dest * f
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        v = (unsigned)std::lround(f * 255.0f);
    } else {         // dest + dest * (f - 1)
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        v = (unsigned)std::lround(std::min(f - 1.0f, 1.0f) * 255.0f);
    }
    D3DCOLOR col = D3DCOLOR_ARGB(255, v, v, v);
    struct V { float x, y, z, rhw; D3DCOLOR c; } q[4] = {
        {-0.5f, -0.5f, 0, 1, col}, {d.Width - 0.5f, -0.5f, 0, 1, col},
        {-0.5f, d.Height - 0.5f, 0, 1, col}, {d.Width - 0.5f, d.Height - 0.5f, 0, 1, col}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    sb->Apply();
    sb->Release();
}

namespace {

void WorldPass() {
    const float e = GameExposure(), k = GameContrast();
    PhotoFxDeferBrightness(1.0f);
    if ((e == 1.0f && k <= 0) || *(volatile uint8_t*)0x7656E4) return;   // unchanged, or device lost
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    if (!dev || PhotoActive()) return;   // photo mode: in its own exposure (PhotoBeforeUi)
    // The redirect (Speed Blur, Smooth Edges, or this alone): its last pass exposes (saves a full-screen read and write: user
    // 2026-12-21 "frame dips" on a Radeon 610M)
    if (PhotoFxDeferBrightness(e, k)) return;
    if (!PhotoFxExpose(dev, e, k)) BrightnessBlend(dev, e);   // anti-aliasing on (no redirect); no shaders
}

void __cdecl DrawAllHook() {
    { PerfScope ps(kPerfWatchdog); WatchdogBeat(); }
    static bool told = false;
    if (g_test.loadShot && !told) { told = true; Log("load test: frames on thread %lu", GetCurrentThreadId()); }
    HudFrameEnd();
    { PerfScope ps(kPerfWorld); WorldPass(); }
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    LightingTimerMark(1);
    ProfMark(dev, "the world");
    if (dev) SurfacePS2Bias(dev, false);
    RiderMaskWorldEnd(dev);
    const bool photo = PhotoActive() && dev && !*(volatile uint8_t*)0x7656E4;   // not while the device is lost
    if (dev) PhotoFxDepthEnd(dev);   // photo mode's readable depth: the game's depth buffer goes back
    LightingTimerMark(2);
    ProfMark(dev, "dirt, sun, depth back");
    if (dev && !*(volatile uint8_t*)0x7656E4) { PerfScope ps(kPerfBlur); LightingWorldPass(dev); }   // Realistic Lighting
    LightingTimerMark(3);
    ProfMark(dev, "(rest of the light)");
    VignetteFrame(photo || !dev || *(volatile uint8_t*)0x7656E4);
    if (photo) PhotoBeforeUi(dev);   // filters: the 3D picture only
    else if (dev && !*(volatile uint8_t*)0x7656E4) { PerfScope ps(kPerfBlur); RideBlurBeforeUi(dev); }   // Speed Blur
    if (dev) PhotoFxSceneEnd(dev);   // Speed Blur's redirect over without a blur: the picture to the game's target
    LightingTimerMark(4);
    ProfMark(dev, "(rest of blur and edges)");
    if (dev && !photo && !*(volatile uint8_t*)0x7656E4) { PerfScope ps(kPerfBlur); VignetteBeforeUi(dev); LensFrame(dev); RainLensFrame(dev); }   // race vignette
    ProfMark(dev, "vignette, lens");
    if (dev && !photo) RideBlurTestShot(dev);
    g_menuBox = EngineGamePaused() || NetMenuOpen() || ScreenElement(0x3B56E746u)   // dialog_box_anchor
                || ScreenElement(0xE9EDB4DBu)                              // comp_leader_board_anchor: the freestyle results between runs
                || (ScreenElement(0xD8BBE1A9u) && !ScreenElement(0x09125508u));   // generic_menu_anchor (pages between races) without motox_hud_anchor
    g_popBox = ScreenElement(0x09E2BAE9u) || ScreenElement(0x050407DEu);   // goal_complete, GoalFail
    g_talkBox = ScreenElement(0x31C2E9ECu);   // goal_description_anchor
    g_frameUi = true;
    DrawAll();
    g_frameUi = false;
}

// After the 2D drawing the game runs its motion blur pass (0x59CD04 -> 0x5BEF30; with blur off it only puts the
// back buffer back as the render target). Photo mode reads its photo and draws its overlay after it.
void __cdecl BlurResolveHook() {
    ((void(__cdecl*)())0x5BEF30)();
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    if (!dev || *(volatile uint8_t*)0x7656E4) return;
    // The PS2 shows its finished frame through a dithered 16-bit copy (GS ALPHA 0x7F00000064, DIMX 0x6273041573621504, PSMCT16S).
    // Averaged over the dither that is 5 levels off every channel, without the 640 x 448 pattern itself.
    if (g_cfg.lighting == Config::Lighting::PS2) BrightnessBlend(dev, 1.0f, 5);
    if (PhotoActive()) PhotoAfterUi(dev);
    MouseDraw(dev);
}

// Videos (Bink; the player's frame draw is 0x423650): each frame is one quad across the whole screen, drawn by
// 0x423260 (texture, x, y, w, h, alpha; right edge x + w * [0x659DF0], bottom y + h * [0x659DF4]). Every video is 4:3:
// the logos are 640x480, the rest 480x480 frames made to fill a 4:3 TV. On a wider screen the frame is drawn 4:3 in
// the middle (user 2026-12-19); the player clears the screen to black first, so the sides are black. With
// Stretch UI on ([Display] UI4x3 = 0) the videos fill the screen as before.
using MovieQuad_t = void(__cdecl*)(void*, float, float, float, float, float);
void __cdecl MovieQuad(void* tex, float x, float y, float w, float h, float alpha) {
    const float sx = *(const float*)0x659DF0, sy = *(const float*)0x659DF4;
    const float dw = w * sx, dh = h * sy;
    if (g_cfg.uiKeep43 && sx > 0.0f && dh > 0.0f && dw / dh > 4.0f / 3.0f + 0.01f) {
        const float nw = dh * 4.0f / 3.0f;
        x += (dw - nw) * 0.5f;
        w = nw / sx;
        static bool logged = false;
        if (!logged) { logged = true; Log("video: drawn 4:3 in the middle (%.0f of %.0f pixels wide)", nw, dw); }
    }
    ((MovieQuad_t)0x423260)(tex, x, y, w, h, alpha);
}

}  // namespace

void InstallBrightness() {
    g_game = std::clamp(g_test.on && g_test.bright > 0 ? g_test.bright : g_cfg.gameBrightness, 50, 150);
    g_ui = std::clamp(g_cfg.uiBrightness, 50, 150);
    SettingsInit();
    int ok = 0;
    // CFunction registration: push 0x65ADA0 at 0x4FE938, call 0x409680 at 0x4FE93D
    if (Matches(0x4FE938, "\x68\xA0\xAD\x65\x00\xE8\x3E\xAD\xF0\xFF", 10)) { WriteCall(0x4FE93D, (void*)&RegisterHook, 5); ++ok; }
    else Log("brightness: script registration bytes differ, sliders disabled");
    // UI draws: call dword ptr [edi+0x150] / [ecx+0x150] (DrawIndexedPrimitiveUP)
    if (Matches(0x5B00D8, "\xFF\x97\x50\x01\x00\x00", 6)) { WriteCall(0x5B00D8, (void*)&UiDrawText, 6); ++ok; }
    else Log("brightness: text draw bytes differ");
    if (Matches(0x5BF992, "\xFF\x91\x50\x01\x00\x00", 6)) { WriteCall(0x5BF992, (void*)&UiDraw, 6); ++ok; }
    else Log("brightness: sprite draw bytes differ");
    // World/UI split: call 0x5BF180 at 0x59CCFF
    if (Matches(0x59CCFF, "\xE8\x7C\x24\x02\x00", 5)) { WriteCall(0x59CCFF, (void*)&DrawAllHook, 5); ++ok; }
    else Log("brightness: world pass site bytes differ");
    // After the motion blur pass: call 0x5BEF30 at 0x59CD04 (photo mode's photo + overlay)
    if (Matches(0x59CD04, "\xE8\x27\x22\x02\x00", 5)) WriteCall(0x59CD04, (void*)&BlurResolveHook, 5);
    else Log("photo mode: blur pass bytes differ, no photo mode overlay");
    // Video frames: call 0x423260 at 0x423696 (in the Bink player's draw, 0x423650)
    if (Matches(0x423696, "\xE8\xC5\xFB\xFF\xFF", 5)) WriteCall(0x423696, (void*)&MovieQuad, 5);
    else Log("video: frame draw bytes differ, videos stay stretched");
    Log("brightness hooks: %d/4 (game %d%%, UI %d%%)", ok, g_game.load(), g_ui.load());
}
