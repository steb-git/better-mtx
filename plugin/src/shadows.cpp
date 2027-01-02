// Soft Shadows (see shadows.h). User 2026-12-21: "can we apply a softening filter for the shadows? they look blocky".
//  * The shadow pass (0x5BBFC0, every frame before the world) draws each shadow caster into its own 256x256
//    A8R8G8B8 render target (made at 0x5BFC33): an on / off mask (white, alpha 1 where the rider is).
//  * 0x5BC3A0 puts them on the ground, fixed function, no shader: texture factor 0xFFA0A0A0, COLOROP SELECTARG1
//    TFACTOR, ALPHAOP SELECTARG1 TEXTURE, alpha test >= 1, blend ZERO / SRCCOLOR (the ground times the factor), the
//    ground's triangles projected into the mask on the CPU (0x774C50, XYZ + one uv, 20 bytes) and drawn with
//    DrawPrimitiveUP at 0x5BC8D4. Every pixel is fully shadowed or not at all, so linear filtering can't help: the
//    edge is a staircase of mask texels (one texel is ~15 pixels on screen up close).
//  * Here: that one call gets PS_SoftShadow (a disc of 13 mask samples; the ground darkened in proportion; alpha =
//    coverage so the game's alpha test still skips the rest), then the pixel shader goes back to none, as the game's
//    own state tracking ([0x765858] / [0x76585C]) has it there. Nothing else changes: same colour, same blend.
#include "shadows.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "camera.h"
#include "config.h"
#include "lighting.h"
#include "log.h"
#include "photo_mode.h"
#include "ride_blur.h"
#include "terrain.h"
#include "test.h"
#include "shaders/photo_shaders.h"

namespace {

using DrawUp_t = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);

IDirect3DDevice9* g_dev = nullptr;
IDirect3DPixelShader9 *g_ps = nullptr, *g_psLite = nullptr;
bool g_failed = false, g_logged = false;

int Level() {
    if (TestOff(kOffShadow)) return 0;
    if (g_test.on && g_test.shadowAB) return (GetTickCount() / 1000) % 2 ? 2 : 0;
    if (g_test.on && g_test.softShadows >= 0) return std::clamp(g_test.softShadows, 0, 2);
    return std::clamp(g_cfg.softShadows, 0, 2);
}

// Where on the screen the mask can fall: the game draws whole ground triangles, most of their area lies outside the mask and was smoothed 13 taps
// a pixel for nothing (eight riders at a race's start, 1080p: 3 to 5 fps on a Radeon 610M). The triangles stay as they are, only a scissor
// rectangle goes round them: cut ones would fight with the ground for depth. false: leave it.
struct Vert { float p[3], u, v; };
bool Box(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT count, const void* verts, UINT stride, RECT& out, bool& none) {
    none = false;
    if (stride != sizeof(Vert) || count > 4000 || (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP && type != D3DPT_TRIANGLEFAN)) return false;
    D3DMATRIX w, v, p;
    D3DVIEWPORT9 vp;
    if (FAILED(d->GetTransform(D3DTS_WORLD, &w)) || FAILED(d->GetTransform(D3DTS_VIEW, &v)) || FAILED(d->GetTransform(D3DTS_PROJECTION, &p)) || FAILED(d->GetViewport(&vp))) return false;
    float m[4][4], t[4][4];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { t[i][j] = 0; for (int k = 0; k < 4; ++k) t[i][j] += w.m[i][k] * v.m[k][j]; }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { m[i][j] = 0; for (int k = 0; k < 4; ++k) m[i][j] += t[i][k] * p.m[k][j]; }
    const Vert* q = (const Vert*)verts;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (UINT i = 0; i < count; ++i) {
        const Vert* a[3] = {&q[type == D3DPT_TRIANGLELIST ? i * 3 : type == D3DPT_TRIANGLEFAN ? 0 : i], &q[type == D3DPT_TRIANGLELIST ? i * 3 + 1 : i + 1], &q[type == D3DPT_TRIANGLELIST ? i * 3 + 2 : i + 2]};
        struct C { float x, y, w, u, v; } poly[16], cut[16];   // the triangle, cut at the mask's four sides and just before the eyes
        int n = 3;
        for (int k = 0; k < 3; ++k) {
            const float* s = a[k]->p;
            poly[k] = {s[0] * m[0][0] + s[1] * m[1][0] + s[2] * m[2][0] + m[3][0], s[0] * m[0][1] + s[1] * m[1][1] + s[2] * m[2][1] + m[3][1], s[0] * m[0][3] + s[1] * m[1][3] + s[2] * m[2][3] + m[3][3], a[k]->u, a[k]->v};
        }
        for (int side = 0; side < 5 && n; ++side) {
            auto in = [&](const C& c) { return side == 0 ? c.u : side == 1 ? 1 - c.u : side == 2 ? c.v : side == 3 ? 1 - c.v : c.w - 1.0f; };
            int o = 0;
            for (int k = 0; k < n; ++k) {
                const C &c = poly[k], &e = poly[(k + 1) % n];
                const float f = in(c), g = in(e);
                if (f >= 0) cut[o++] = c;
                if ((f >= 0) != (g >= 0)) { const float h = f / (f - g); cut[o++] = {c.x + (e.x - c.x) * h, c.y + (e.y - c.y) * h, c.w + (e.w - c.w) * h, c.u + (e.u - c.u) * h, c.v + (e.v - c.v) * h}; }
            }
            n = o;
            std::copy(cut, cut + n, poly);
        }
        for (int k = 0; k < n; ++k) { const float x = poly[k].x / poly[k].w, y = poly[k].y / poly[k].w; x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    }
    if (x0 > x1 || x1 < -1 || x0 > 1 || y1 < -1 || y0 > 1) { none = true; return true; }
    auto at = [](float f, DWORD from, DWORD size) { return (LONG)from + (LONG)((std::clamp(f, -1.0f, 1.0f) * 0.5f + 0.5f) * size); };
    out = {std::max(at(x0, vp.X, vp.Width) - 2, (LONG)vp.X), std::max(at(-y1, vp.Y, vp.Height) - 2, (LONG)vp.Y), std::min(at(x1, vp.X, vp.Width) + 3, (LONG)(vp.X + vp.Width)), std::min(at(-y0, vp.Y, vp.Height) + 3, (LONG)(vp.Y + vp.Height))};
    return out.left < out.right && out.top < out.bottom;
}

// Which riders' shadows can't be in the picture. The game draws each rider's whole model once more for his shadow and then goes through the ground's
// triangles for him, also for those far behind the camera: in front of a field of eight that is most of them (2026-12-29).
struct Caster { const uint8_t* entry; bool out, mine; };
Caster g_casters[32];
int g_nCasters = 0;
bool g_looking = false;            // in the game's shadow pass: decide; later in the picture: the same answers
CamView g_eye[2];
bool g_nowOut = false;             // test: the one at work would be left out
int g_wrong = 0, g_outs = 0, g_seen = 0;

// Wholly beyond one side of the view (sides pushed out by ten degrees and five feet)? The light is a square column, 10 feet wide; ground that begins in it is
// darkened along all of it, so it counts far beyond its ends.
bool Beyond(const CamView& c, const float (&at)[3], const float (&axis)[3][3]) {
    const float wide = std::tan(std::min(std::atan(c.tanX) + 0.175f, 1.45f));   // (up and down as far as sideways: more than it is)
    bool out[5] = {true, true, true, true, true};
    for (int i = 0; i < 8; ++i) {
        float d[3], v[3];
        for (int k = 0; k < 3; ++k) d[k] = at[k] + axis[0][k] * (i & 1 ? 100.0f : -100.0f) + axis[1][k] * (i & 2 ? 100.0f : -100.0f) + axis[2][k] * (i & 4 ? 2000.0f : -2000.0f) - c.pos[k];
        v[0] = d[0] * c.right[0] + d[1] * c.right[1] + d[2] * c.right[2];
        v[1] = d[0] * c.up[0] + d[1] * c.up[1] + d[2] * c.up[2];
        v[2] = d[0] * c.fwd[0] + d[1] * c.fwd[1] + d[2] * c.fwd[2] + 60;
        const float w = v[2] * wide + 60;
        out[0] = out[0] && v[0] > w; out[1] = out[1] && -v[0] > w; out[2] = out[2] && v[1] > w; out[3] = out[3] && -v[1] > w; out[4] = out[4] && v[2] < 0;
    }
    return out[0] || out[1] || out[2] || out[3] || out[4];
}
bool LeftOut(const uint8_t* e) {
    for (int i = 0; i < g_nCasters; ++i) if (g_casters[i].entry == e) return g_casters[i].out;
    if (!g_looking || g_nCasters >= 32) return false;
    const float* m = (const float*)(e + 0xC);   // world to light, points as rows
    float axis[3][3], at[3], me[3];
    for (int a = 0; a < 3; ++a) for (int k = 0; k < 3; ++k) axis[a][k] = m[k * 4 + a];
    for (int k = 0; k < 3; ++k) at[k] = -(m[12] * axis[0][k] + m[13] * axis[1][k] + m[14] * axis[2][k]);
    bool out = false, mine = true;
    if (std::isfinite(at[0] + at[1] + at[2]) && CameraRiderPos(me)) {
        const float d[3] = {me[0] - at[0], me[1] - at[1], me[2] - at[2]};
        const float x = d[0] * axis[0][0] + d[1] * axis[0][1] + d[2] * axis[0][2], y = d[0] * axis[1][0] + d[1] * axis[1][1] + d[2] * axis[1][2];
        mine = x * x + y * y < 90 * 90;   // the player's own always stays
        out = !mine && Beyond(g_eye[0], at, axis) && Beyond(g_eye[1], at, axis);
    }
    g_casters[g_nCasters++] = {e, out, mine};
    ++g_seen; g_outs += out;
    return out;
}
using Next_t = uint8_t*(__thiscall*)(void*, int);
// The others' shadow pictures are drawn in turns, each in every second frame (2026-12-29: eight of them, 1.1 ms of the card a frame): their pose is 1/60 s old
// then, the place on the ground is not (the game works that out for each frame anew). Only while a picture of the frame before is there, and only in a
// crowd: with a few riders it saves next to nothing, and the shadow of one close by must not go in half steps (user 2026-12-30: "weird shadow flickers").
struct Drawn { const uint8_t* entry; unsigned frame; };
Drawn g_drawn[32];
unsigned g_passes = 0;
int g_crowd = 0;   // others' shadows in the last frame
bool OldWillDo(const uint8_t* e) {
    if (!g_looking || g_crowd < 5 || TestOld(kOldHalf)) return false;
    Drawn* q = nullptr;
    for (Drawn& x : g_drawn) if (x.entry == e) { q = &x; break; }
    if (!q) {
        q = std::min_element(g_drawn, g_drawn + 32, [](const Drawn& a, const Drawn& b) { return a.frame < b.frame; });
        *q = {e, 0};
    }
    int at = 0;
    while (at < g_nCasters && g_casters[at].entry != e) ++at;
    const bool mine = at < g_nCasters && g_casters[at].mine;
    if (!mine && q->frame && q->frame + 1 == g_passes && ((q - g_drawn) + g_passes) % 2) return true;
    q->frame = g_passes;
    return false;
}
// Both game loops advance once more after their last draw. Restore the previous
// light on each advance so a paused preset switch needs no game update.
bool g_ps2Shadow = false;
void ProjectCaster(uint8_t* e) {
    static float* previous = nullptr;
    static float view[16], scale[6];
    if (previous) {
        std::memcpy(previous, view, sizeof view);
        previous[16] = scale[0]; previous[21] = scale[1];
        previous[32] = scale[2]; previous[37] = scale[3];
        previous[42] = scale[4]; previous[46] = scale[5];
        previous = nullptr;
    }
    if (!e) return;
    float* m = (float*)(e + 12);
    previous = m;
    std::memcpy(view, m, sizeof view);
    scale[0] = m[16]; scale[1] = m[21]; scale[2] = m[32]; scale[3] = m[37]; scale[4] = m[42]; scale[5] = m[46];

    // PC 5856C0: the eye is 72 inches back from the target along the light axis.
    // EE 1761A0: project straight down onto X/Z, 128 inches across for both axes.
    float target[3];
    for (int k = 0; k < 3; ++k)
        target[k] = -(view[12] * view[4*k] + view[13] * view[4*k+1] + (view[14] + 72) * view[4*k+2]);
    const float top[16] = {-1,0,0,0, 0,0,1,0, 0,1,0,0, target[0],-target[2],-target[1]-72,1};
    std::memcpy(m, top, sizeof top);
    m[16] = m[21] = m[32] = m[37] = 2.0f / 128;

    // Which ground gets it (0x5BA830: depth 0 to 1). VU 0x2DB leaves out triangles 48.5 inches or more above the caster's
    // origin and has no limit below; the PC's far plane took the shadow away in a high jump.
    m[42] = -1e-5f;
    m[46] = -(72 + 36 - 48.5f) * 1e-5f;   // the target is 36 inches above the origin
    if (g_test.on) {
        static DWORD told = 0;
        float me[3];
        if (GetTickCount() - told > 250 && CameraRiderPos(me)) {
            told = GetTickCount();
            Log("shadow test: target %.0f %.0f %.0f, rider %.0f %.0f %.0f; the game's depth %.6f %.4f: to %.0f in from the light", target[0], target[1], target[2], me[0], me[1], me[2], scale[4], scale[5], (scale[5] - 1) / scale[4]);
        }
    }
}
uint8_t* __fastcall NextCaster(void* list, void* /*edx*/, int arg) {   // the game's list of who has a shadow
    for (;;) {
        uint8_t* e = ((Next_t)0x57CAB0)(list, arg);
        if (g_ps2Shadow) ProjectCaster(e);
        if (g_test.on && (g_test.old & kCheckShadows)) { g_nowOut = e && LeftOut(e); return e; }
        if (!e || (!LeftOut(e) && !OldWillDo(e))) return e;
    }
}
void __cdecl ShadowPassHook() {   // 0x59C47B: before the world, the riders as their light sees them
    const bool ps2 = g_cfg.lighting == Config::Lighting::PS2;
    g_crowd = 0;
    if (ps2 == g_ps2Shadow)   // never reuse a mask from the other projection
        for (int i = 0; i < g_nCasters; ++i) g_crowd += !g_casters[i].mine && !g_casters[i].out;
    g_ps2Shadow = ps2;
    g_nCasters = 0;
    ++g_passes;
    // (0x73E6D8: how many views; what the camera will be is known only later in the frame: out of sight both for the game's own and the last picture's)
    g_looking = !TestOld(kOldShadows) && PlayerRiding() && !PhotoActive() && *(volatile int*)0x73E6D8 == 1 && CameraView(g_eye[0]) && CameraDrawn(g_eye[1]);
    ((void(__cdecl*)())0x5BBFC0)();
    g_looking = false;
    if (static DWORD told = 0; g_test.on && GetTickCount() - told > 5000) {
        told = GetTickCount();
        if (g_seen) Log("shadows: %d of %d left out, not in the picture%s", g_outs, g_seen, g_test.old & kCheckShadows ? (g_wrong ? "; SOME WERE" : "; none was") : "");
        if (g_wrong) Log("shadows: %d draws of those were in the picture", g_wrong);
        g_seen = g_outs = g_wrong = 0;
    }
}

HRESULT __stdcall ShadowDrawHook(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT count, const void* verts, UINT stride) {
    const DrawUp_t draw = (DrawUp_t)(*(void***)d)[83];
    const int level = Level();
    if (level <= 0 || g_failed) return draw(d, type, count, verts, stride);
    if (d != g_dev) {
        // first use, or a new device after a display change: the old shader went with the old device
        g_ps = g_psLite = nullptr;
        g_dev = d;
        if (FAILED(d->CreatePixelShader(kPsSoftShadowLite, &g_psLite))) g_psLite = nullptr;
        if (FAILED(d->CreatePixelShader(kPsSoftShadow, &g_ps))) {
            g_ps = nullptr;
            g_failed = true;
            Log("soft shadows: no pixel shader 2.0 here, shadows left as they are");
            return draw(d, type, count, verts, stride);
        }
    }
    RECT box{}, boxWas{};
    bool none = false;
    const bool boxed = Box(d, type, count, verts, stride, box, none);
    if (none) return D3D_OK;   // nothing of it in the picture
    if (g_nowOut) ++g_wrong;
    DWORD scissorWas = FALSE, tf = 0xFFA0A0A0;
    d->GetRenderState(D3DRS_TEXTUREFACTOR, &tf);
    UINT size = 256;
    IDirect3DBaseTexture9* bt = nullptr;
    if (SUCCEEDED(d->GetTexture(0, &bt)) && bt) {
        if (bt->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC sd;
            if (SUCCEEDED(((IDirect3DTexture9*)bt)->GetLevelDesc(0, &sd))) size = std::max(sd.Width, 16u);
        }
        bt->Release();
    }
    // disc radius in mask texels: Soft 2.6, Softer 4.0 (user 2026-12-21 screenshot: "the shadows arent that smooth" at
    // 1.6: the game samples the mask point-filtered, so every tap was on or off and the edge kept the texel steps).
    // The mask is now read with bilinear filtering (clamped at its border), so the taps blend between texels.
    const float r = (level == 1 ? 2.6f : 4.0f) / (float)size;
    DWORD mag = 0, min = 0, mip = 0, au = 0, av = 0;
    d->GetSamplerState(0, D3DSAMP_MAGFILTER, &mag);
    d->GetSamplerState(0, D3DSAMP_MINFILTER, &min);
    d->GetSamplerState(0, D3DSAMP_MIPFILTER, &mip);
    d->GetSamplerState(0, D3DSAMP_ADDRESSU, &au);
    d->GetSamplerState(0, D3DSAMP_ADDRESSV, &av);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    if (const float left = LightingShadow(); left >= 0) {   // as deep as the light where he is asks for
        const DWORD v = (DWORD)(left * 255);
        tf = (tf & 0xFF000000) | v << 16 | v << 8 | std::min(v + 6, (DWORD)255);   // the sky's blue in it
    }
    const float c[8] = {((tf >> 16) & 0xFF) / 255.0f, ((tf >> 8) & 0xFF) / 255.0f, (tf & 0xFF) / 255.0f, 1.0f, r, r, 0, 0};
    d->SetPixelShader(RideBlurGuardLite() && g_psLite ? g_psLite : g_ps);
    d->SetPixelShaderConstantF(0, c, 2);
    if (boxed) {
        d->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissorWas);
        d->GetScissorRect(&boxWas);
        if (!scissorWas) { d->SetScissorRect(&box); d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE); }
    }
    const HRESULT hr = draw(d, type, count, verts, stride);
    if (boxed && !scissorWas) { d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); d->SetScissorRect(&boxWas); }
    d->SetPixelShader(nullptr);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, mag);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, min);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, mip);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, au);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, av);
    if (!g_logged) {
        g_logged = true;
        Log("soft shadows: on (%s, mask %u, shadow colour %08lX, mask filter was %lu, address %lu)", level == 1 ? "soft" : "softer", size, tf, mag, au);
    }
    return hr;
}

}  // namespace

void InstallShadows() {
    const struct { uintptr_t at, was; void* fn; } calls[] = {{0x59C47B, 0x5BBFC0, (void*)&ShadowPassHook}, {0x5BC04F, 0x57CAB0, (void*)&NextCaster}, {0x5BC25E, 0x57CAB0, (void*)&NextCaster},
        {0x5BC43A, 0x57CAB0, (void*)&NextCaster}, {0x5BC915, 0x57CAB0, (void*)&NextCaster}};
    bool same = true;
    for (const auto& c : calls) same = same && *(const uint8_t*)c.at == 0xE8 && c.at + 5 + *(const int32_t*)(c.at + 1) == c.was;
    for (const auto& c : calls) {
        if (!same) break;
        const int32_t rel = (int32_t)((uintptr_t)c.fn - (c.at + 5));
        DWORD old;
        VirtualProtect((void*)(c.at + 1), 4, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy((void*)(c.at + 1), &rel, 4);
        VirtualProtect((void*)(c.at + 1), 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)c.at, 5);
    }
    if (!same) Log("shadows: unexpected bytes, drawn for every rider as before");
    const uintptr_t site = 0x5BC8D4;
    if (std::memcmp((void*)site, "\xFF\x92\x4C\x01\x00\x00", 6)) {   // call [edx+0x14C] (DrawPrimitiveUP)
        Log("soft shadows: shadow code differs, shadows left as they are");
        return;
    }
    // the call pushes (device, type, count, vertices, stride): a stdcall function of ours takes them the same way
    uint8_t b[6] = {0xE8, 0, 0, 0, 0, 0x90};
    const int32_t rel = (int32_t)((uintptr_t)&ShadowDrawHook - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    DWORD old;
    VirtualProtect((void*)site, 6, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)site, b, 6);
    VirtualProtect((void*)site, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 6);
}
