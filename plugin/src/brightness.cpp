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
#include "log.h"
#include "settings_menu.h"
#include "discord.h"
#include "patches.h"
#include "terrain.h"
#include "watchdog.h"
#include "unplug.h"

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
                         {"MTXE_PlayStationPad", &MTXE_PlayStationPad},
                         {"MTXE_ControllerPopupClosed", &MTXE_ControllerPopupClosed}};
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
//  * Frames and backgrounds fill the screen: every quad drawn in a frame is recorded, and at the frame's end the
//    pieces that touch the screen's left or right edge are joined with every piece that butts against them
//    (sharing a border: tiles of one picture, a frame's top bar and its sides). Such a piece of scenery is
//    stretched as one: a side that touches the screen edge stays there, a side that doesn't goes where the 4:3
//    squeeze puts it. Pieces only overlapping it (menu items, text) don't join, and are squeezed. The first try
//    moved single corners of edge pieces, which tore apart frames built from several sprites (PDA, Edit Rider,
//    Trick Book: user screenshots 2026-12-19 02:59-03:00).
//    The next frame finds each piece again by texture, size and texture coordinates (also while it slides in).
//  * Riding (bike physics running, no menu): the HUD goes to the corners. An element in the outer quarter of
//    the screen keeps its distance to that side (scaled), everything else is squeezed towards the centre.
//    An element is what sits together on screen, not a draw call: the game draws one string in several calls
//    ("Whee" + "lie: 157.5 ft." ended up apart, 2026-12-19 screenshot): grouped at the frame's end (same line,
//    gap under two line heights, or overlapping), the next frame places each quad by its group.
struct HudBox { float lo, hi, top, bot; int anchor; };
struct UiQuad { float lo, hi, top, bot; uint64_t key, shape; uintptr_t tex; };   // key: shape + position
struct SceneryGroup { float lo, hi; bool left, right; };
struct SceneryMember { int group; float lo; };
std::vector<HudBox> g_hudCur, g_hudPrev;   // render thread only (the game's)
std::vector<UiQuad> g_uiCur;
std::vector<SceneryGroup> g_scenery;
std::unordered_map<uint64_t, SceneryMember> g_sceneryByKey;
std::unordered_map<uint64_t, SceneryMember> g_sceneryByShape;   // only shapes seen once (a moving piece)
constexpr size_t kHudMaxBoxes = 768, kUiMaxQuads = 2048;
D3DVIEWPORT9 g_hudVp{}, g_uiVp{};

int HudAnchor(float lo, float hi, const D3DVIEWPORT9& vp) {
    float x0 = (float)vp.X, w = (float)vp.Width, cx = x0 + w * 0.5f;
    if (hi < cx && lo < x0 + w * 0.25f) return -1;
    if (lo > cx && hi > x0 + w * 0.75f) return 1;
    return 0;
}

uint64_t Mix(uint64_t h, int64_t v) { return (h ^ (uint64_t)v) * 0x100000001B3ull; }

// Scenery: pieces touching a screen edge, plus everything joined to them by a shared border.
void SceneryFrameEnd() {
    g_scenery.clear();
    g_sceneryByKey.clear();
    g_sceneryByShape.clear();
    std::vector<UiQuad>& q = g_uiCur;
    const size_t n = q.size();
    if (!n || !g_uiVp.Width) { q.clear(); return; }
    const float x0 = (float)g_uiVp.X, x1 = x0 + g_uiVp.Width, edge = g_uiVp.Width * 0.003f, tol = 2.0f;
    // Only frame pieces join: two large pieces, or a large one and a small one of the same picture (a frame's
    // corner and its side). Letters are small and drawn from the font: they share borders with each other and
    // with list cells, and joined frames through them ("Ban  nd", "V aux", 2026-12-19 04:13 screenshots).
    const float bigW = g_uiVp.Width * 0.06f, bigH = g_uiVp.Height * 0.10f;
    auto big = [&](const UiQuad& a) { return a.hi - a.lo >= bigW || a.bot - a.top >= bigH; };
    auto joins = [&](const UiQuad& a, const UiQuad& b) {
        bool ba = big(a), bb = big(b);
        return (ba && bb) || ((ba || bb) && a.tex == b.tex);
    };
    std::vector<int> root(n);
    for (size_t i = 0; i < n; ++i) root[i] = (int)i;
    auto find = [&](int i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
    // borders by position (rounded), to find neighbours without comparing every pair
    std::unordered_multimap<int, int> byLo, byTop;
    for (size_t i = 0; i < n; ++i) { byLo.emplace((int)std::lround(q[i].lo), (int)i); byTop.emplace((int)std::lround(q[i].top), (int)i); }
    for (size_t i = 0; i < n; ++i) {
        const UiQuad& a = q[i];
        for (int k = (int)std::lround(a.hi) - 2; k <= (int)std::lround(a.hi) + 2; ++k) {   // b to the right of a
            auto r = byLo.equal_range(k);
            for (auto it = r.first; it != r.second; ++it) {
                const UiQuad& b = q[it->second];
                if (std::fabs(b.lo - a.hi) <= tol && std::min(a.bot, b.bot) - std::max(a.top, b.top) > 1 && joins(a, b))
                    root[find(it->second)] = find((int)i);
            }
        }
        for (int k = (int)std::lround(a.bot) - 2; k <= (int)std::lround(a.bot) + 2; ++k) {   // b below a
            auto r = byTop.equal_range(k);
            for (auto it = r.first; it != r.second; ++it) {
                const UiQuad& b = q[it->second];
                if (std::fabs(b.top - a.bot) <= tol && std::min(a.hi, b.hi) - std::max(a.lo, b.lo) > 1 && joins(a, b))
                    root[find(it->second)] = find((int)i);
            }
        }
    }
    std::unordered_map<int, int> groupOf;   // root -> scenery group index
    for (size_t i = 0; i < n; ++i)
        if (q[i].lo <= x0 + edge || q[i].hi >= x1 - edge) {
            int r = find((int)i);
            if (!groupOf.count(r)) { groupOf[r] = (int)g_scenery.size(); g_scenery.push_back({1e9f, -1e9f, false, false}); }
        }
    std::unordered_map<uint64_t, int> shapeCount;
    for (size_t i = 0; i < n; ++i) ++shapeCount[q[i].shape];
    for (size_t i = 0; i < n; ++i) {
        auto it = groupOf.find(find((int)i));
        if (it == groupOf.end()) continue;
        SceneryGroup& g = g_scenery[it->second];
        g.lo = std::min(g.lo, q[i].lo);
        g.hi = std::max(g.hi, q[i].hi);
        g_sceneryByKey[q[i].key] = {it->second, q[i].lo};
        if (shapeCount[q[i].shape] == 1) g_sceneryByShape[q[i].shape] = {it->second, q[i].lo};
    }
    for (SceneryGroup& g : g_scenery) { g.left = g.lo <= x0 + edge; g.right = g.hi >= x1 - edge; }
    // F9 (game in front): write this frame's UI quads to the log, in draw order, as the game drew them (before
    // the 4:3 squeeze): bounds, size, texture, joined root, scenery group (-1: squeezed as content).
    static bool f9Was = false;
    bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && !f9Was) {
        Log("ui dump: %zu quads, viewport %lux%lu, %zu scenery groups", n, g_uiVp.Width, g_uiVp.Height, g_scenery.size());
        for (size_t gi = 0; gi < g_scenery.size(); ++gi)
            Log("  group %zu: x %.0f..%.0f left %d right %d", gi, g_scenery[gi].lo, g_scenery[gi].hi,
                g_scenery[gi].left, g_scenery[gi].right);
        for (size_t i = 0; i < n; ++i) {
            auto it = groupOf.find(find((int)i));
            Log("  q%-4zu x %7.1f..%7.1f y %7.1f..%7.1f (%5.0f x %4.0f) tex %08X root %-4d group %d", i, q[i].lo, q[i].hi,
                q[i].top, q[i].bot, q[i].hi - q[i].lo, q[i].bot - q[i].top, (unsigned)q[i].tex, find((int)i),
                it == groupOf.end() ? -1 : it->second);
        }
    }
    f9Was = f9;
    q.clear();
}

// Frame boundary (from DrawAllHook): group last frame's quads into elements.
void HudFrameEnd() {
    SceneryFrameEnd();
    g_hudPrev.clear();
    std::vector<HudBox>& b = g_hudCur;
    const size_t n = b.size();
    if (!n || !g_hudVp.Width) { b.clear(); return; }
    std::sort(b.begin(), b.end(), [](const HudBox& a, const HudBox& c) { return a.top < c.top; });
    std::vector<int> root(n);
    for (size_t i = 0; i < n; ++i) root[i] = (int)i;
    auto find = [&](int i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n && b[j].top < b[i].bot; ++j) {   // overlapping vertically
            float hi = b[i].bot - b[i].top, hj = b[j].bot - b[j].top;
            float ov = std::min(b[i].bot, b[j].bot) - std::max(b[i].top, b[j].top);
            float gap = std::max(b[i].lo, b[j].lo) - std::min(b[i].hi, b[j].hi);   // < 0: overlapping
            bool sameLine = ov >= 0.5f * std::min(hi, hj);
            if (gap <= 0 || (sameLine && gap <= 2.0f * std::max(hi, hj))) root[find((int)j)] = find((int)i);
        }
    std::vector<HudBox> g(n, HudBox{1e9f, -1e9f, 1e9f, -1e9f, 0});
    for (size_t i = 0; i < n; ++i) {
        HudBox& e = g[find((int)i)];
        e.lo = std::min(e.lo, b[i].lo); e.hi = std::max(e.hi, b[i].hi);
        e.top = std::min(e.top, b[i].top); e.bot = std::max(e.bot, b[i].bot);
    }
    for (size_t i = 0; i < n; ++i)
        if (root[i] == (int)i) { g[i].anchor = HudAnchor(g[i].lo, g[i].hi, g_hudVp); g_hudPrev.push_back(g[i]); }
    b.clear();
}

void Keep43(uint8_t* v, UINT n, const D3DVIEWPORT9& vp, bool hud, uintptr_t tex) {
    float w = (float)vp.Width, h = (float)vp.Height;
    if (h <= 0 || w / h <= 4.0f / 3.0f + 0.01f) return;
    const float s = (4.0f / 3.0f) / (w / h), x0 = (float)vp.X, x1 = vp.X + w, cx = vp.X + w * 0.5f;
    const float left = x0 + w * 0.02f, right = x0 + w * 0.98f;
    const UINT group = n % 4 == 0 ? 4 : n;
    auto squeeze = [&](float x) { return cx + (x - cx) * s; };
    // one quad: bounds, and its identity for the next frame (texture, size, texture coordinates [+ position])
    auto measure = [&](UINT q, UiQuad& r) {
        r = {1e9f, -1e9f, 1e9f, -1e9f, 0, 0, tex};
        float u = 1e9f, t = 1e9f;
        for (UINT i = q; i < q + group; ++i) {
            const uint8_t* p = v + i * kStride;
            float x = *(const float*)p, y = *(const float*)(p + 4);
            r.lo = std::min(r.lo, x); r.hi = std::max(r.hi, x); r.top = std::min(r.top, y); r.bot = std::max(r.bot, y);
            u = std::min(u, *(const float*)(p + 0x14)); t = std::min(t, *(const float*)(p + 0x18));
        }
        uint64_t k = 0xCBF29CE484222325ull;
        k = Mix(k, (int64_t)tex); k = Mix(k, std::lround(r.hi - r.lo)); k = Mix(k, std::lround(r.bot - r.top));
        k = Mix(k, std::lround(u * 4096)); k = Mix(k, std::lround(t * 4096));
        r.shape = k;
        r.key = Mix(Mix(k, std::lround(r.lo)), std::lround(r.top));
    };
    g_uiVp = vp;
    int batch = 0;   // HUD: the draw call's own side: -1 left, 1 right, 0 centre (quads not seen last frame)
    if (hud) {
        g_hudVp = vp;
        float blo = 1e9f, bhi = -1e9f;
        UiQuad r;
        for (UINT q = 0; q < n; q += group) {
            measure(q, r);
            if (r.lo <= left && r.hi >= right) continue;
            blo = std::min(blo, r.lo); bhi = std::max(bhi, r.hi);
            if (g_hudCur.size() < kHudMaxBoxes) g_hudCur.push_back({r.lo, r.hi, r.top, r.bot, 0});
        }
        batch = HudAnchor(blo, bhi, vp);
    }
    for (UINT q = 0; q < n; q += group) {
        UiQuad r;
        measure(q, r);
        if (g_uiCur.size() < kUiMaxQuads) g_uiCur.push_back(r);
        if (r.lo <= left && r.hi >= right) continue;   // full width: fills the screen as drawn
        // part of the scenery last frame?
        const SceneryMember* m = nullptr;
        if (auto it = g_sceneryByKey.find(r.key); it != g_sceneryByKey.end()) m = &it->second;
        else if (auto it2 = g_sceneryByShape.find(r.shape); it2 != g_sceneryByShape.end()) m = &it2->second;
        if (m && m->group < (int)g_scenery.size()) {
            const SceneryGroup& g = g_scenery[m->group];
            float d = r.lo - m->lo;   // moved since (sliding in): the group moves with it
            float L = g.lo + d, R = g.hi + d;
            float L2 = g.left ? x0 + d * s : squeeze(L), R2 = g.right ? x1 + d * s : squeeze(R);
            if (R - L > 1) {
                float k = (R2 - L2) / (R - L);
                for (UINT i = q; i < q + group; ++i) { float& x = *(float*)(v + i * kStride); x = L2 + (x - L) * k; }
                continue;
            }
        }
        int anchor = batch;
        if (hud) {
            float mx = (r.lo + r.hi) * 0.5f, my = (r.top + r.bot) * 0.5f;
            for (const HudBox& e : g_hudPrev)
                if (mx >= e.lo - 1 && mx <= e.hi + 1 && my >= e.top - 1 && my <= e.bot + 1) { anchor = e.anchor; break; }
        }
        for (UINT i = q; i < q + group; ++i) {
            float& x = *(float*)(v + i * kStride);
            x = anchor < 0 ? x0 + (x - x0) * s : anchor > 0 ? x1 - (x1 - x) * s : squeeze(x);
        }
    }
}

HRESULT __stdcall UiDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT minIdx, UINT nVerts, UINT nPrims,
                         const void* idx, D3DFORMAT idxFmt, const void* verts, UINT stride) {
    int f = g_ui.load();
    bool fit = g_cfg.uiKeep43 && stride == kStride && nVerts <= (UINT)kMaxVerts && verts;
    D3DVIEWPORT9 vp{};
    if (fit && (FAILED(dev->GetViewport(&vp)) || !vp.Height || (float)vp.Width / vp.Height <= 4.0f / 3.0f + 0.01f)) fit = false;
    if (fit) {
        std::memcpy(g_verts, verts, (size_t)nVerts * stride);
        IDirect3DBaseTexture9* tex = nullptr;
        if (SUCCEEDED(dev->GetTexture(0, &tex)) && tex) tex->Release();   // only its address: identifies the picture
        Keep43(g_verts, nVerts, vp, PlayerRiding() && !GameMenuOpen() && !GameInFrontEnd(), (uintptr_t)tex);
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
    return dev->DrawIndexedPrimitiveUP(type, minIdx, nVerts, nPrims, idx, idxFmt, verts, stride);
}

// ---- Game: full-screen pass over the 3D world ---------------------------------------------
using DrawAll_t = void(__cdecl*)();
const DrawAll_t DrawAll = (DrawAll_t)0x5BF180;

void WorldPass() {
    int f = g_game.load();
    if (f == 100 || *(volatile uint8_t*)0x7656E4) return;   // unchanged, or device lost
    auto* dev = *(IDirect3DDevice9**)0x79CC4C;
    if (!dev) return;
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
    if (f < 100) {   // dest * f
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        v = (unsigned)(f * 255 / 100);
    } else {         // dest + dest * (f - 1)
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        v = (unsigned)((f - 100) * 255 / 100);
    }
    D3DCOLOR col = D3DCOLOR_ARGB(255, v, v, v);
    struct V { float x, y, z, rhw; D3DCOLOR c; } q[4] = {
        {-0.5f, -0.5f, 0, 1, col}, {d.Width - 0.5f, -0.5f, 0, 1, col},
        {-0.5f, d.Height - 0.5f, 0, 1, col}, {d.Width - 0.5f, d.Height - 0.5f, 0, 1, col}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    sb->Apply();
    sb->Release();
}

void __cdecl DrawAllHook() {
    WatchdogBeat();
    HudFrameEnd();
    WorldPass();
    DrawAll();
}

}  // namespace

void InstallBrightness() {
    g_game = std::clamp(g_cfg.gameBrightness, 50, 150);
    g_ui = std::clamp(g_cfg.uiBrightness, 50, 150);
    SettingsInit();
    int ok = 0;
    // CFunction registration: push 0x65ADA0 at 0x4FE938, call 0x409680 at 0x4FE93D
    if (Matches(0x4FE938, "\x68\xA0\xAD\x65\x00\xE8\x3E\xAD\xF0\xFF", 10)) { WriteCall(0x4FE93D, (void*)&RegisterHook, 5); ++ok; }
    else Log("brightness: script registration bytes differ, sliders disabled");
    // UI draws: call dword ptr [edi+0x150] / [ecx+0x150] (DrawIndexedPrimitiveUP)
    if (Matches(0x5B00D8, "\xFF\x97\x50\x01\x00\x00", 6)) { WriteCall(0x5B00D8, (void*)&UiDraw, 6); ++ok; }
    else Log("brightness: text draw bytes differ");
    if (Matches(0x5BF992, "\xFF\x91\x50\x01\x00\x00", 6)) { WriteCall(0x5BF992, (void*)&UiDraw, 6); ++ok; }
    else Log("brightness: sprite draw bytes differ");
    // World/UI split: call 0x5BF180 at 0x59CCFF
    if (Matches(0x59CCFF, "\xE8\x7C\x24\x02\x00", 5)) { WriteCall(0x59CCFF, (void*)&DrawAllHook, 5); ++ok; }
    else Log("brightness: world pass site bytes differ");
    Log("brightness hooks: %d/4 (game %d%%, UI %d%%)", ok, g_game.load(), g_ui.load());
}
