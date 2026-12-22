// Photo mode filters: a post-process over the 3D picture (called from DrawAllHook, after the world and before the
// game's 2D drawing, so the HUD / menus and our overlay stay unfiltered).
//   1. copy the render target into a texture (StretchRect also resolves anti-aliasing)
//   2. speed blur (optional): radial streaks into a second full-size texture
//   3. focus blur (optional): half-size copy, Gaussian across + down (twice for wide blurs)
//   4. motion blur (optional): a "ghost" texture that follows the picture over time (camera moves smear)
//   5. final pass back onto the render target: focus mix, ghost, exposure, colour filter, contrast, saturation,
//      vignette, grain
// Shaders: photo.hlsl, compiled ahead of time (shaders\photo_shaders.h). Shader model 3.
#include "photo_fx.h"
#include "ride_blur.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

#include "config.h"
#include "log.h"
#include "test.h"
#include "photo_logo.h"
#include "photo_mode.h"
#include "brightness.h"
#include "photo_save.h"
#include "rider_mask.h"
#include "shaders/photo_shaders.h"

namespace {

IDirect3DDevice9* g_dev = nullptr;
IDirect3DVertexShader9* g_vs = nullptr;
IDirect3DPixelShader9 *g_psDown = nullptr, *g_psBlur = nullptr, *g_psFinal = nullptr, *g_psAccum = nullptr, *g_psRadial = nullptr,
                      *g_psPan = nullptr, *g_psLogo = nullptr, *g_psRideVel = nullptr,
                      *g_psRideComposite = nullptr, *g_psRideMip0 = nullptr, *g_psFxaa = nullptr, *g_psPanVel = nullptr, *g_psRideKeep = nullptr,
                      *g_psVignette = nullptr;
float g_bright = 1.0f;   // the game brightness the redirect's last pass multiplies in (PhotoFxDeferBrightness)
IDirect3DTexture9* g_logoTex[2] = {};   // watermark logos (managed, with mipmaps)
bool g_logoFail[2] = {};
IDirect3DVertexDeclaration9* g_decl = nullptr;
bool g_shaderFail = false;

struct Rt {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DSurface9* surf = nullptr;
    UINT w = 0, h = 0;
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    void Release() { if (surf) surf->Release(); if (tex) tex->Release(); surf = nullptr; tex = nullptr; w = h = 0; }
    bool Make(IDirect3DDevice9* d, UINT W, UINT H, D3DFORMAT f) {
        if (tex && w == W && h == H && fmt == f) return true;
        Release();
        if (FAILED(d->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, f, D3DPOOL_DEFAULT, &tex, nullptr))) { tex = nullptr; return false; }
        tex->GetSurfaceLevel(0, &surf);
        w = W; h = H; fmt = f;
        return surf != nullptr;
    }
};
Rt g_scene, g_scene2, g_halfA, g_halfB, g_ghost, g_ghost2;
// Speed Blur: each pixel's streak (small), the riders' mask (full size), the soft copy's levels 1-4 before they are
// copied into its mip levels (a level can't be read while another level of the same texture is drawn to)
Rt g_rideVel, g_rideMask, g_rideMipTmp[4];
IDirect3DTexture9* g_rideMip = nullptr;   // the soft copy: half size and 4 smaller levels, premultiplied by the mask
UINT g_rideMipW = 0, g_rideMipH = 0;
D3DFORMAT g_rideVelFmt = D3DFMT_UNKNOWN;
Rt g_rideScene;                         // Speed Blur, cheap path: the world is drawn into this instead of the game's target
IDirect3DSurface9* g_rideGameRt = nullptr;   // ...whose target goes back at the end of the world (held while redirected)
D3DVIEWPORT9 g_rideGameVp{};
bool g_rideSceneFail = false;           // the game changed targets during the world once: the copy path from then on
IDirect3DStateBlock9* g_rideSb = nullptr;   // Speed Blur: made once, captured every frame (not created per frame)
bool g_ghostValid = false;
IDirect3DSurface9* g_sys = nullptr;   // capture: system-memory copy
// depth (INTZ): replaces the depth buffer during the world render
IDirect3DTexture9* g_intz = nullptr;
IDirect3DSurface9* g_intzSurf = nullptr;
IDirect3DSurface9* g_gameDs = nullptr;   // the game's depth buffer while ours is bound
IDirect3DTexture9* g_depth = nullptr;    // this frame's depth (PhotoFxDepthEnd), or null
bool g_intzFail = false;
unsigned g_frame = 0;

bool Shaders(IDirect3DDevice9* d) {
    if (g_dev != d) {
        PhotoFxRelease();
        g_dev = d;
    }
    if (g_psFinal) return true;
    if (g_shaderFail) return false;
    D3DCAPS9 caps{};
    d->GetDeviceCaps(&caps);
    if (caps.PixelShaderVersion < D3DPS_VERSION(3, 0) || caps.VertexShaderVersion < D3DVS_VERSION(3, 0)) {
        Log("photo mode: the graphics card has no shader model 3, filters are off");
        g_shaderFail = true;
        return false;
    }
    static const D3DVERTEXELEMENT9 kDecl[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
    bool ok = SUCCEEDED(d->CreateVertexShader(kVsQuad, &g_vs)) && SUCCEEDED(d->CreatePixelShader(kPsDown, &g_psDown)) &&
              SUCCEEDED(d->CreatePixelShader(kPsBlur, &g_psBlur)) && SUCCEEDED(d->CreatePixelShader(kPsFinal, &g_psFinal)) &&
              SUCCEEDED(d->CreatePixelShader(kPsAccum, &g_psAccum)) && SUCCEEDED(d->CreatePixelShader(kPsRadial, &g_psRadial)) &&
              SUCCEEDED(d->CreatePixelShader(kPsPan, &g_psPan)) && SUCCEEDED(d->CreatePixelShader(kPsLogo, &g_psLogo)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRideVel, &g_psRideVel)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRideComposite, &g_psRideComposite)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRideMip0, &g_psRideMip0)) &&
              SUCCEEDED(d->CreatePixelShader(kPsPanVel, &g_psPanVel)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRideKeep, &g_psRideKeep)) &&
              SUCCEEDED(d->CreatePixelShader(kPsFxaa, &g_psFxaa)) &&
              SUCCEEDED(d->CreatePixelShader(kPsVignette, &g_psVignette)) &&
              SUCCEEDED(d->CreateVertexDeclaration(kDecl, &g_decl));
    if (!ok) {
        Log("photo mode: shaders could not be created, filters are off");
        g_shaderFail = true;
        PhotoFxRelease();
        g_dev = d;
        return false;
    }
    return true;
}

template <class T> void Rel(T*& p) { if (p) p->Release(); p = nullptr; }
struct Circle { float u, v, r; };   // a rider on screen: uv, radius in picture heights
bool Streaks(IDirect3DDevice9* d, IDirect3DTexture9* src, IDirect3DSurface9* out, UINT W, UINT H, float maxTaps, bool fxaa,
             bool debug, const Circle* riders, int nRiders, IDirect3DPixelShader9* velPs,
             const std::function<void(UINT, UINT)>& velSetup, IDirect3DQuery9* const* marks, UINT& vw, UINT& vh, float bright);

// One full-screen pass into `target` (size w x h).
// the rider mask's ground cut and nearby riders (c14..c22, PanRider in photo.hlsl)
void MaskConstants(IDirect3DDevice9* d, const RiderMask& m) {
    d->SetPixelShaderConstantF(14, m.ground, 1);
    d->SetPixelShaderConstantF(15, &m.other[0][0], 4);
    d->SetPixelShaderConstantF(19, &m.otherUv[0][0], 4);
}

void Pass(IDirect3DDevice9* d, IDirect3DSurface9* target, UINT w, UINT h, IDirect3DPixelShader9* ps) {
    d->SetRenderTarget(0, target);
    D3DVIEWPORT9 vp{0, 0, w, h, 0.0f, 1.0f};
    d->SetViewport(&vp);
    const float hp[4] = {-1.0f / w, 1.0f / h, 0, 0};
    d->SetVertexShaderConstantF(0, hp, 1);
    d->SetPixelShader(ps);
    struct V { float x, y, z, u, v; } q[4] = {{-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {1, -1, 0, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
}

void Sampler(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9* t, bool linear = true) {
    d->SetTexture(s, t);
    d->SetSamplerState(s, D3DSAMP_MINFILTER, linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
    d->SetSamplerState(s, D3DSAMP_MAGFILTER, linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
    d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
}

void BaseStates(IDirect3DDevice9* d) {
    d->SetVertexShader(g_vs);
    d->SetVertexDeclaration(g_decl);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    for (DWORD s = 4; s < 8; ++s) d->SetTexture(s, nullptr);
}

// The bound render target, as a texture-sized copy into `dst`.
bool CopyTarget(IDirect3DDevice9* d, IDirect3DSurface9* rt, const D3DSURFACE_DESC& rd, Rt& dst) {
    if (!dst.Make(d, rd.Width, rd.Height, rd.Format)) return false;
    return SUCCEEDED(d->StretchRect(rt, nullptr, dst.surf, nullptr, D3DTEXF_NONE));
}

// Reads `src` (a render-target texture surface, not multisampled) and hands it to the saver.
bool Grab(IDirect3DDevice9* d, Rt& src) {
    if (src.fmt != D3DFMT_X8R8G8B8 && src.fmt != D3DFMT_A8R8G8B8) {
        Log("photo mode: picture format %d can't be saved yet", (int)src.fmt);
        return false;
    }
    D3DSURFACE_DESC sd{};
    if (g_sys) g_sys->GetDesc(&sd);
    if (!g_sys || sd.Width != src.w || sd.Height != src.h || sd.Format != src.fmt) {
        Rel(g_sys);
        if (FAILED(d->CreateOffscreenPlainSurface(src.w, src.h, src.fmt, D3DPOOL_SYSTEMMEM, &g_sys, nullptr))) { g_sys = nullptr; return false; }
    }
    if (FAILED(d->GetRenderTargetData(src.surf, g_sys))) return false;
    D3DLOCKED_RECT lr;
    if (FAILED(g_sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return false;
    std::vector<uint8_t> px((size_t)src.w * src.h * 3);
    for (UINT y = 0; y < src.h; ++y) {
        const uint8_t* s = (const uint8_t*)lr.pBits + (size_t)y * lr.Pitch;
        uint8_t* o = px.data() + (size_t)y * src.w * 3;
        for (UINT x = 0; x < src.w; ++x, s += 4, o += 3) { o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; }
    }
    g_sys->UnlockRect();
    PhotoSaveAsync(std::move(px), (int)src.w, (int)src.h);
    return true;
}

struct Saved {
    IDirect3DStateBlock9* sb = nullptr;
    IDirect3DSurface9* rt = nullptr;
    bool Begin(IDirect3DDevice9* d) {
        if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return false;
        if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) { Rel(sb); return false; }
        return true;
    }
    void End(IDirect3DDevice9* d) {
        if (rt) d->SetRenderTarget(0, rt);   // also resets the viewport: the state block below puts the game's back
        if (sb) sb->Apply();                 // shaders, textures, samplers, states, viewport
        Rel(rt);
        Rel(sb);
    }
};

}  // namespace

bool PhotoFxParams::any() const {
    return exposure != 1.0f || contrast != 1.0f || saturation != 1.0f || vignette > 0 || topShade > 0 || grain > 0 ||
           (focusMode && focusAmount > 0) || ghost > 0 || speedBlur > 0 || pan || letterbox > 0 || frame > 0 || debugDepth ||
           matrix[0][0] != 1 || matrix[1][1] != 1 ||
           matrix[2][2] != 1 || matrix[0][1] != 0 || matrix[0][2] != 0 || matrix[1][0] != 0 || matrix[1][2] != 0 ||
           matrix[2][0] != 0 || matrix[2][1] != 0 || matrix[0][3] != 0 || matrix[1][3] != 0 || matrix[2][3] != 0;
}

void PhotoFxDepthBegin(IDirect3DDevice9* d) {
    g_depth = nullptr;
    if (!d) return;
    if (g_dev != d) {   // as Shaders(): everything belongs to one device
        PhotoFxRelease();
        g_dev = d;
    }
    if (g_intzFail || g_gameDs) return;
    IDirect3DSurface9* ds = nullptr;
    if (FAILED(d->GetDepthStencilSurface(&ds)) || !ds) return;
    D3DSURFACE_DESC dd{};
    ds->GetDesc(&dd);
    if (dd.MultiSampleType != D3DMULTISAMPLE_NONE) {   // INTZ can't be anti-aliased
        Log("photo mode: anti-aliasing is on, motion blur and focus work without the depth buffer");
        g_intzFail = true;
        ds->Release();
        return;
    }
    D3DSURFACE_DESC have{};
    if (g_intzSurf) g_intzSurf->GetDesc(&have);
    if (!g_intz || have.Width != dd.Width || have.Height != dd.Height) {
        Rel(g_intzSurf);
        Rel(g_intz);
        const D3DFORMAT kIntz = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
        if (FAILED(d->CreateTexture(dd.Width, dd.Height, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_intz, nullptr)) ||
            FAILED(g_intz->GetSurfaceLevel(0, &g_intzSurf))) {
            Log("photo mode: no readable depth buffer (INTZ) on this graphics card, motion blur and focus work without it");
            Rel(g_intzSurf);
            Rel(g_intz);
            g_intzFail = true;
            ds->Release();
            return;
        }
        Log("photo mode: depth capture %ux%u", dd.Width, dd.Height);
    }
    if (FAILED(d->SetDepthStencilSurface(g_intzSurf))) { ds->Release(); return; }
    d->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0);
    g_gameDs = ds;   // keeps the reference until End
}

bool PhotoFxDepthBound() { return g_gameDs != nullptr; }

IDirect3DTexture9* PhotoFxDepthEnd(IDirect3DDevice9* d) {
    if (!g_gameDs) return g_depth = nullptr;
    d->SetDepthStencilSurface(g_gameDs);
    Rel(g_gameDs);
    return g_depth = g_intz;
}

void PhotoFxRelease() {
    g_scene.Release(); g_scene2.Release(); g_halfA.Release(); g_halfB.Release(); g_ghost.Release(); g_ghost2.Release();
    g_ghostValid = false;
    if (g_rideGameRt && g_dev) g_dev->SetRenderTarget(0, g_rideGameRt);
    Rel(g_rideGameRt);
    g_rideVel.Release(); g_rideMask.Release(); for (Rt& r : g_rideMipTmp) r.Release(); Rel(g_rideMip); g_rideMipW = g_rideMipH = 0;
    g_rideScene.Release(); Rel(g_rideSb); Rel(g_psRideVel); Rel(g_psRideComposite); Rel(g_psRideMip0); Rel(g_psFxaa); Rel(g_psPanVel); Rel(g_psRideKeep); Rel(g_psVignette);
    Rel(g_sys);
    Rel(g_vs); Rel(g_psDown); Rel(g_psBlur); Rel(g_psFinal); Rel(g_psAccum); Rel(g_psRadial); Rel(g_psPan); Rel(g_psLogo); Rel(g_decl);
    Rel(g_logoTex[0]); Rel(g_logoTex[1]);
    if (g_gameDs && g_dev) g_dev->SetDepthStencilSurface(g_gameDs);
    Rel(g_gameDs); Rel(g_intzSurf); Rel(g_intz);
    g_depth = nullptr;
    g_dev = nullptr;
}

bool PhotoFxCapture(IDirect3DDevice9* d) {
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    bool ok = CopyTarget(d, rt, rd, g_scene) && Grab(d, g_scene);
    rt->Release();
    return ok;
}

bool PhotoFxApply(IDirect3DDevice9* d, const PhotoFxParams& p, bool capture) {
    // Smooth Edges in photo mode too (user 2026-12-21: "for photomode, the edges arent smooth like how the in-game did"):
    // the game's redirect (where riding gets its FXAA) is off in photo mode, so it runs first here, on the picture
    const bool aa = PhotoFxSmoothEdges();
    if (!p.any() && !aa) {
        g_ghostValid = false;
        return capture ? PhotoFxCapture(d) : false;
    }
    if (!Shaders(d)) return capture ? PhotoFxCapture(d) : false;
    Saved sv;
    if (!sv.Begin(d)) return false;
    D3DSURFACE_DESC rd{};
    sv.rt->GetDesc(&rd);
    bool ok = CopyTarget(d, sv.rt, rd, g_scene);
    if (ok) {
        BaseStates(d);
        ++g_frame;
        const float aspect = (float)rd.Width / rd.Height;
        Rt* scene = &g_scene;
        if (aa && g_scene2.Make(d, rd.Width, rd.Height, rd.Format)) {
            Sampler(d, 0, g_scene.tex);
            const float fx[4] = {1.0f / rd.Width, 1.0f / rd.Height, 1.0f, 0}, br[4] = {1, 0, 0, 0};
            d->SetPixelShaderConstantF(23, fx, 1);
            d->SetPixelShaderConstantF(26, br, 1);
            Pass(d, g_scene2.surf, rd.Width, rd.Height, g_psFxaa);
            std::swap(g_scene, g_scene2);
        }
        // panning motion blur
        if (p.pan && g_scene2.Make(d, rd.Width, rd.Height, rd.Format)) {
            Sampler(d, 0, g_scene.tex);
            Sampler(d, 1, g_depth, false);
            const float riderZ = std::max(p.panCentre[2], 20.0f);
            const float c[8][4] = {
                {p.panTan[0], p.panTan[1], p.nearZ, p.farZ},
                {p.panHalf[0], p.panHalf[1], p.panHalf[2], g_depth ? 1.0f : 0.0f},
                {p.panCentre[0], p.panCentre[1], p.panCentre[2], riderZ},
                {p.panAxes[0][0], p.panAxes[0][1], p.panAxes[0][2], p.panRadii[0]},
                {p.panAxes[1][0], p.panAxes[1][1], p.panAxes[1][2], p.panRadii[1]},
                {p.panAxes[2][0], p.panAxes[2][1], p.panAxes[2][2], p.panRadii[2]},
                {p.panMax, aspect, 0, 0},
                {p.panScreen[0], p.panScreen[1], 0, 0}};
            auto setup = [&](UINT, UINT) {
                d->SetPixelShaderConstantF(0, &c[0][0], 8);
                MaskConstants(d, p.panMask);
            };
            // the live view: the full-size streak passes Speed Blur uses (24 depth-checked taps per pixel ran at 12 fps on
            // a Radeon 610M, user 2026-12-21: "frame dips"); the saved photo: the 24 taps
            bool fast = false;
            if (!capture) {
                Circle riders[5] = {{0, 0, 0}};
                if (p.panCentre[2] > 10.0f) {
                    const float rr = std::max(p.panRadii[0], std::max(p.panRadii[1], p.panRadii[2])) * 1.3f;
                    riders[0] = {0.5f + 0.5f * p.panCentre[0] / (p.panCentre[2] * p.panTan[0]),
                                 0.5f - 0.5f * p.panCentre[1] / (p.panCentre[2] * p.panTan[1]), rr / (p.panCentre[2] * p.panTan[1])};
                } else {
                    riders[0] = {0.5f, 0.5f, 4.0f};
                }
                for (int i = 0; i < 4; ++i) riders[i + 1] = {p.panMask.otherUv[i][0], p.panMask.otherUv[i][1], p.panMask.otherUv[i][2]};
                UINT vw = 0, vh = 0;
                fast = Streaks(d, g_scene.tex, g_scene2.surf, rd.Width, rd.Height, 8.0f, false, false, riders, 5, g_psPanVel, setup,
                               nullptr, vw, vh, 1.0f);
                BaseStates(d);
            }
            if (!fast) {
                Sampler(d, 0, g_scene.tex);
                Sampler(d, 1, g_depth, false);
                setup(0, 0);
                Pass(d, g_scene2.surf, rd.Width, rd.Height, g_psPan);
            }
            Sampler(d, 1, nullptr);
            std::swap(g_scene, g_scene2);   // the streaked picture is the picture from here on
        }
        // speed blur
        if (p.speedBlur > 0 && g_scene2.Make(d, rd.Width, rd.Height, rd.Format)) {
            Sampler(d, 0, g_scene.tex);
            const float c0[4] = {p.focusU, p.focusV, p.speedBlur, aspect}, c1[4] = {p.focusRadius * 0.6f, 0, 0, 0};
            d->SetPixelShaderConstantF(0, c0, 1);
            d->SetPixelShaderConstantF(1, c1, 1);
            Pass(d, g_scene2.surf, rd.Width, rd.Height, g_psRadial);
            scene = &g_scene2;
        }
        // focus blur
        const int focusMode = p.focusMode == 2 && !g_depth ? 1 : p.focusMode;   // no depth: around the point instead
        const bool focus = focusMode && p.focusAmount > 0;
        const bool debug = p.debugDepth && g_depth;
        const UINT div = std::clamp((rd.Height + 270) / 540, 2u, 4u);   // half size up to 1440p, 2160p: a quarter
        const UINT hw = std::max(1u, rd.Width / div), hh = std::max(1u, rd.Height / div);
        if (focus && g_halfA.Make(d, hw, hh, rd.Format) && g_halfB.Make(d, hw, hh, rd.Format)) {
            Sampler(d, 0, scene->tex);
            const float down[4] = {1.0f / rd.Width, 1.0f / rd.Height, 0, 0};
            d->SetPixelShaderConstantF(0, down, 1);
            Pass(d, g_halfA.surf, hw, hh, g_psDown);
            const float r = std::clamp(p.blurRadius, 0.25f, 4.0f);
            for (int it = 0; it < 2; ++it) {
                const float k = r * (it ? 2.0f : 1.0f);
                const float bx[4] = {k / hw, 0, 0, 0}, by[4] = {0, k / hh, 0, 0};
                Sampler(d, 0, g_halfA.tex);
                d->SetPixelShaderConstantF(0, bx, 1);
                Pass(d, g_halfB.surf, hw, hh, g_psBlur);
                Sampler(d, 0, g_halfB.tex);
                d->SetPixelShaderConstantF(0, by, 1);
                Pass(d, g_halfA.surf, hw, hh, g_psBlur);
            }
        }
        // motion blur: ghost follows the picture, weight of the new frame from the strength
        const bool ghost = p.ghost > 0 && g_ghost.Make(d, rd.Width, rd.Height, rd.Format) && g_ghost2.Make(d, rd.Width, rd.Height, rd.Format);
        if (ghost) {
            if (!g_ghostValid) {
                d->StretchRect(scene->surf, nullptr, g_ghost.surf, nullptr, D3DTEXF_NONE);
                g_ghostValid = true;
            }
            const float w = std::clamp(1.0f - 0.92f * p.ghost, 0.05f, 1.0f);
            const float c0[4] = {w, 0, 0, 0};
            Sampler(d, 0, scene->tex);
            Sampler(d, 1, g_ghost.tex);
            d->SetPixelShaderConstantF(0, c0, 1);
            Pass(d, g_ghost2.surf, rd.Width, rd.Height, g_psAccum);
            std::swap(g_ghost, g_ghost2);
        } else {
            g_ghostValid = false;
        }
        // final
        Sampler(d, 0, ghost ? g_ghost.tex : scene->tex);   // with motion blur the smeared picture is the picture
        Sampler(d, 1, focus ? g_halfA.tex : nullptr);
        Sampler(d, 2, (focus && focusMode == 2) || debug ? g_depth : nullptr, false);
        Sampler(d, 3, nullptr);
        const float c[9][4] = {
            {p.exposure, p.contrast, p.saturation, p.vignette},
            {p.matrix[0][0], p.matrix[0][1], p.matrix[0][2], p.matrix[0][3]},
            {p.matrix[1][0], p.matrix[1][1], p.matrix[1][2], p.matrix[1][3]},
            {p.matrix[2][0], p.matrix[2][1], p.matrix[2][2], p.matrix[2][3]},
            {focus ? (float)focusMode : 0.0f, std::clamp(p.focusAmount, 0.0f, 1.0f), p.focusU, p.focusV},
            {p.focusDist, p.focusRange, p.nearZ, p.farZ},
            {p.grain, (float)(g_frame % 97) * 1.37f, aspect, 0.0f},
            {p.focusRadius, 0.22f, p.letterbox, debug ? 1.0f : 0.0f},
            {p.frame, p.topShade, 0, 0}};
        d->SetPixelShaderConstantF(0, &c[0][0], 9);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);   // the game's destination alpha stays
        d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);   // sharp pixels: no blend, no write
        d->SetRenderState(D3DRS_ALPHAREF, 2);
        d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
        Pass(d, sv.rt, rd.Width, rd.Height, g_psFinal);
        if (capture) {
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            ok = CopyTarget(d, sv.rt, rd, g_scene) && Grab(d, g_scene);
        }
    }
    sv.End(d);
    static bool logged = false;
    if (!logged) { logged = true; Log("photo mode: filters %s (%ux%u, format %d)", ok ? "running" : "failed", rd.Width, rd.Height, (int)rd.Format); }
    return ok;
}

namespace {

// The logo as a managed texture with its whole mipmap chain (box filter, alpha-weighted; see-through pixels white).
IDirect3DTexture9* LogoTexture(IDirect3DDevice9* d, int which) {
    if (g_logoTex[which] || g_logoFail[which]) return g_logoTex[which];
    const PhotoLogoImage* img = PhotoLogo(which);
    if (!img || FAILED(d->CreateTexture(img->w, img->h, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_logoTex[which], nullptr))) {
        g_logoTex[which] = nullptr;
        g_logoFail[which] = true;
        Log("photo mode: watermark logo %d unavailable", which);
        return nullptr;
    }
    std::vector<uint32_t> cur = img->px;
    int w = img->w, h = img->h;
    const DWORD levels = g_logoTex[which]->GetLevelCount();
    for (DWORD lv = 0; lv < levels; ++lv) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(g_logoTex[which]->LockRect(lv, &lr, nullptr, 0))) {
            for (int y = 0; y < h; ++y) std::memcpy((uint8_t*)lr.pBits + (size_t)y * lr.Pitch, &cur[(size_t)y * w], (size_t)w * 4);
            g_logoTex[which]->UnlockRect(lv);
        }
        const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        std::vector<uint32_t> next((size_t)nw * nh);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                float a = 0, c[3] = {};
                for (int k = 0; k < 4; ++k) {
                    const int sx = std::min(w - 1, x * 2 + (k & 1)), sy = std::min(h - 1, y * 2 + (k >> 1));
                    const uint32_t p = cur[(size_t)sy * w + sx];
                    const float pa = (p >> 24) / 255.0f;
                    a += pa;
                    for (int i = 0; i < 3; ++i) c[i] += ((p >> (16 - 8 * i)) & 0xFF) * pa;
                }
                uint32_t o = 0x00FFFFFFu;
                if (a > 0.001f) {
                    o = (uint32_t)std::lround(a / 4 * 255.0f) << 24;
                    for (int i = 0; i < 3; ++i) o |= (uint32_t)std::clamp((int)std::lround(c[i] / a), 0, 255) << (16 - 8 * i);
                }
                next[(size_t)y * nw + x] = o;
            }
        cur.swap(next);
        w = nw;
        h = nh;
    }
    return g_logoTex[which];
}

}  // namespace

void PhotoFxWatermark(IDirect3DDevice9* d, const PhotoWatermark& wm) {
    if (!d || wm.style <= 0 || wm.logo < 0 || wm.logo > 1 || !Shaders(d)) return;
    IDirect3DTexture9* tex = LogoTexture(d, wm.logo);
    if (!tex) return;
    D3DSURFACE_DESC ld{};
    tex->GetLevelDesc(0, &ld);
    Saved sv;
    if (!sv.Begin(d)) return;
    D3DSURFACE_DESC rd{};
    sv.rt->GetDesc(&rd);
    const float W = (float)rd.Width, H = (float)rd.Height;
    // somewhat small: the MTX Mototrax logo (wide) 7.5 % of the picture's height, Better MTX 9.5 %; never wider than
    // a fifth of the picture. A margin of 3.5 % of the height from the edges (inside the letterbox bars).
    float lh = H * (wm.logo == 0 ? 0.075f : 0.095f);
    float lw = lh * ld.Width / std::max(1u, ld.Height);
    if (lw > W * 0.2f) { lh *= W * 0.2f / lw; lw = W * 0.2f; }
    const float m = H * 0.035f, fr = H * std::clamp(wm.frame, 0.0f, 0.2f);
    const float bar = std::max(H * std::clamp(wm.letterbox, 0.0f, 0.5f), fr);
    const bool right = wm.corner == 1 || wm.corner == 3, bottom = wm.corner >= 2;
    const float x0 = std::floor(right ? W - fr - m - lw : fr + m), y0 = std::floor(bottom ? H - bar - m - lh : bar + m);
    const float x1 = x0 + std::round(lw), y1 = y0 + std::round(lh);
    BaseStates(d);
    d->SetRenderTarget(0, sv.rt);
    D3DVIEWPORT9 vp{0, 0, rd.Width, rd.Height, 0.0f, 1.0f};
    d->SetViewport(&vp);
    const float hp[4] = {-1.0f / W, 1.0f / H, 0, 0};
    d->SetVertexShaderConstantF(0, hp, 1);
    Sampler(d, 0, tex);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    for (DWORD s = 1; s < 4; ++s) d->SetTexture(s, nullptr);
    const float c0[4] = {wm.style == 2 ? 1.0f : 0.0f, 0.92f, 0, 0};
    d->SetPixelShaderConstantF(0, c0, 1);
    d->SetPixelShader(g_psLogo);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);   // the game's destination alpha stays
    auto cx = [&](float x) { return x / W * 2.0f - 1.0f; };
    auto cy = [&](float y) { return 1.0f - y / H * 2.0f; };
    struct V { float x, y, z, u, v; } q[4] = {{cx(x0), cy(y0), 0, 0, 0}, {cx(x1), cy(y0), 0, 1, 0},
                                              {cx(x0), cy(y1), 0, 0, 1}, {cx(x1), cy(y1), 0, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    sv.End(d);
    static bool logged = false;
    if (!logged) { logged = true; Log("photo mode: watermark %s, %.0fx%.0f at %.0f,%.0f", wm.logo ? "Better MTX" : "MTX Mototrax", lw, lh, x0, y0); }
}

// ---- Speed Blur while riding ------------------------------------------------------------------------------------
// Cheap on purpose (60 fps on a Radeon 610M, about the weakest GPU around). Two paths:
//  * Redirected (normal): PhotoFxSceneBegin at the start of the world swaps the game's render target for g_rideScene,
//    so the finished 3D picture is already a texture. PS_RideBlur makes the streaks from it at half size (10 taps,
//    depth taps only near the rider) and PS_RideComposite writes streaks + picture to the game's target in one pass.
//    No copy of the screen and no read-back blend (round 2's shrink ~1.2 ms + blend 1.3-3.2 ms made the game miss
//    60 fps, so the guard kept switching the blur off: user 2026-12-21).
//  * Copy (anti-aliasing on, or the game changed targets mid-world once): the picture is shrunk by StretchRect and
//    the streaks are blended over it (alpha test skips sharp pixels).
// One state block, captured instead of created each frame.
bool PhotoFxSceneBegin(IDirect3DDevice9* d) {
    if (!d || g_rideSceneFail || g_rideGameRt) return false;
    if (g_dev != d) { PhotoFxRelease(); g_dev = d; }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    if (rd.MultiSampleType != D3DMULTISAMPLE_NONE || !g_rideScene.Make(d, rd.Width, rd.Height, rd.Format)) {
        rt->Release();
        return false;
    }
    d->GetViewport(&g_rideGameVp);
    if (FAILED(d->SetRenderTarget(0, g_rideScene.surf))) { rt->Release(); return false; }
    d->SetViewport(&g_rideGameVp);   // SetRenderTarget resets it
    g_rideGameRt = rt;
    return true;
}

bool PhotoFxDeferBrightness(float factor) {
    if (factor == 1.0f || !g_rideGameRt) { g_bright = 1.0f; return false; }
    g_bright = factor;
    return true;
}

namespace {
// The redirect ends: the game's target goes back. copy: the picture goes to it unchanged (no blur this frame).
// False if the game had changed targets during the world (its draws since then are already on its target).
bool SceneRestore(IDirect3DDevice9* d, bool copy) {
    if (!g_rideGameRt) return false;
    IDirect3DSurface9* cur = nullptr;
    d->GetRenderTarget(0, &cur);
    const bool ours = cur == g_rideScene.surf;
    if (cur) cur->Release();
    d->SetRenderTarget(0, g_rideGameRt);
    d->SetViewport(&g_rideGameVp);
    if (!ours) {
        Log("speed blur: the game changed render targets during the world; using the copy path from now on");
        g_rideSceneFail = true;
    } else if (copy) {
        d->StretchRect(g_rideScene.surf, nullptr, g_rideGameRt, nullptr, D3DTEXF_NONE);
        if (g_bright != 1.0f) BrightnessBlend(d, (int)std::lround(g_bright * 100.0f));   // deferred, not drawn yet
    }
    g_bright = 1.0f;
    Rel(g_rideGameRt);
    return ours;
}

void RideConstants(IDirect3DDevice9* d, const RideBlurParams& p, float aspect, UINT hw, UINT hh) {
    const float c[7][4] = {
        {p.tan[0], p.tan[1], p.nearZ, p.farZ},
        {0, 0, 0, g_depth ? 1.0f : 0.0f},
        {p.centre[0], p.centre[1], p.centre[2], std::max(p.centre[2], 20.0f)},
        {p.axes[0][0], p.axes[0][1], p.axes[0][2], p.radii[0]},
        {p.axes[1][0], p.axes[1][1], p.axes[1][2], p.radii[1]},
        {p.axes[2][0], p.axes[2][1], p.axes[2][2], p.radii[2]},
        {p.maxLen, aspect, (float)hw, (float)hh}};
    d->SetPixelShaderConstantF(0, &c[0][0], 7);
    const float r[5][4] = {
        {p.toPrev[0][0], p.toPrev[0][1], p.toPrev[0][2], p.toPrev[0][3]},
        {p.toPrev[1][0], p.toPrev[1][1], p.toPrev[1][2], p.toPrev[1][3]},
        {p.toPrev[2][0], p.toPrev[2][1], p.toPrev[2][2], p.toPrev[2][3]},
        {p.prevTan[0], p.prevTan[1], p.scale, 0},
        {p.riderUv[0], p.riderUv[1], p.riderRadius, g_depth && p.riderRadius > 0 ? 1.0f : 0.0f}};
    d->SetPixelShaderConstantF(9, &r[0][0], 5);
    MaskConstants(d, p.mask);
}
}  // namespace

void PhotoFxSceneEnd(IDirect3DDevice9* d) {
    if (!g_rideGameRt || !d) return;
    // no blur this frame: Smooth Edges on the way to the game's target, else a plain copy
    IDirect3DSurface9* cur = nullptr;
    d->GetRenderTarget(0, &cur);
    const bool ours = cur == g_rideScene.surf;
    if (cur) cur->Release();
    if (!ours || !PhotoFxSmoothEdges() || !Shaders(d) ||
        (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        SceneRestore(d, true);
        return;
    }
    D3DSURFACE_DESC rd{};
    g_rideGameRt->GetDesc(&rd);
    g_rideSb->Capture();
    BaseStates(d);
    Sampler(d, 0, g_rideScene.tex);
    Sampler(d, 1, nullptr);
    const float fx[4] = {1.0f / rd.Width, 1.0f / rd.Height, 1.0f, 0}, br[4] = {g_bright, 0, 0, 0};
    d->SetPixelShaderConstantF(23, fx, 1);
    d->SetPixelShaderConstantF(26, br, 1);
    g_bright = 1.0f;
    Pass(d, g_rideGameRt, rd.Width, rd.Height, g_psFxaa);
    g_rideSb->Apply();
    d->SetRenderTarget(0, g_rideGameRt);
    d->SetViewport(&g_rideGameVp);
    Rel(g_rideGameRt);
}

void PhotoFxVignette(IDirect3DDevice9* d, float sides, float top) {
    if (!d || (sides <= 0 && top <= 0) || g_rideGameRt || !Shaders(d) ||
        (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        return;
    }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    g_rideSb->Capture();
    BaseStates(d);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);   // picture x factor
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    const float reach = 0.5f;
    if (sides <= 0) {   // the top shade only: the lower part of the picture isn't drawn at all
        const RECT r{0, 0, (LONG)rd.Width, (LONG)std::ceil(rd.Height * reach)};
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        d->SetScissorRect(&r);
    }
    const float v[4] = {sides, top, (float)rd.Width / rd.Height, reach};
    d->SetPixelShaderConstantF(0, v, 1);
    Pass(d, rt, rd.Width, rd.Height, g_psVignette);
    g_rideSb->Apply();
    d->SetRenderTarget(0, rt);
    rt->Release();
}

bool PhotoFxSmoothEdges() {
    if (g_test.on && g_test.smoothEdges >= 0) return g_test.smoothEdges > 0;
    return g_cfg.smoothEdges && (PhotoActive() || !RideBlurGuardEdgesOff());   // photo mode: still, no 60 fps guard
}

namespace {
// The streak passes, shared by Speed Blur and photo mode's live view (user 2026-12-21: full size, no blocks; photo
// mode's 24 depth-checked taps per pixel ran at 12 fps on a Radeon 610M). src: the picture (full size W x H); out: where
// the streaked picture goes (same size). velPs + velSetup: each pixel's streak (uv, centred) into a small target.
// riders: circles on screen (uv, radius in picture heights) where the riders' stencil marks are read. Up to maxTaps
// taps along a streak. The caller has captured the states and set BaseStates.
bool Streaks(IDirect3DDevice9* d, IDirect3DTexture9* src, IDirect3DSurface9* out, UINT W, UINT H, float maxTaps, bool fxaa,
             bool debug, const Circle* riders, int nRiders, IDirect3DPixelShader9* velPs,
             const std::function<void(UINT, UINT)>& velSetup, IDirect3DQuery9* const* marks, UINT& vw, UINT& vh, float bright) {
    // the streaks' directions at about 270 rows (a quarter of 1080p, half size at 720p and below); the colours full size
    const UINT div = std::clamp((H + 135) / 270, 2u, 8u);
    vw = std::max(1u, W / div);
    vh = std::max(1u, H / div);
    if (g_rideVelFmt == D3DFMT_UNKNOWN) {   // signed, filtered: G16R16F, else A16B16G16R16F
        IDirect3D9* d3d = nullptr;
        D3DDEVICE_CREATION_PARAMETERS cp{};
        D3DDISPLAYMODE dm{};
        g_rideVelFmt = D3DFMT_FORCE_DWORD;
        if (SUCCEEDED(d->GetDirect3D(&d3d)) && d3d && SUCCEEDED(d->GetCreationParameters(&cp)) && SUCCEEDED(d->GetDisplayMode(0, &dm))) {
            for (D3DFORMAT f : {D3DFMT_G16R16F, D3DFMT_A16B16G16R16F}) {
                if (SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, dm.Format,
                                                     D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE, f))) {
                    g_rideVelFmt = f;
                    break;
                }
            }
        }
        if (d3d) d3d->Release();
        if (g_rideVelFmt == D3DFMT_FORCE_DWORD) Log("speed blur: the graphics card can't filter half-float textures, no blur");
    }
    if (g_rideVelFmt == D3DFMT_FORCE_DWORD || !g_rideVel.Make(d, vw, vh, g_rideVelFmt) || !g_rideMask.Make(d, W, H, D3DFMT_A8R8G8B8))
        return false;
    // the soft copy: half size and 4 smaller levels (enough for taps 32 pixels apart)
    const UINT mw = std::max(1u, W / 2), mh = std::max(1u, H / 2);
    if (!g_rideMip || g_rideMipW != mw || g_rideMipH != mh) {
        Rel(g_rideMip);
        for (Rt& r : g_rideMipTmp) r.Release();
        g_rideMipW = g_rideMipH = 0;
        if (FAILED(d->CreateTexture(mw, mh, 5, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_rideMip, nullptr)) ||
            g_rideMip->GetLevelCount() != 5) {
            Rel(g_rideMip);
            return false;
        }
        g_rideMipW = mw;
        g_rideMipH = mh;
    }
    for (UINT i = 0; i < 4; ++i)
        if (!g_rideMipTmp[i].Make(d, std::max(1u, mw >> (i + 1)), std::max(1u, mh >> (i + 1)), D3DFMT_A8R8G8B8)) return false;
    bool ok = true;
    // the riders' own pixels (stencil 1 on our depth, rider_mask.cpp): left out of the soft copy, kept sharp.
    // Our depth is the size of the game's target (made from its depth buffer).
    D3DSURFACE_DESC zd{};
    if (g_intzSurf) g_intzSurf->GetDesc(&zd);
    IDirect3DSurface9* ds = nullptr;
    const bool mask = RiderMaskReady() && !(g_test.on && g_test.noMask) && g_intzSurf && zd.Width == W && zd.Height == H &&
                      SUCCEEDED(d->GetDepthStencilSurface(&ds)) && SUCCEEDED(d->SetDepthStencilSurface(g_intzSurf));
    if (mask) {
        d->SetRenderState(D3DRS_TWOSIDEDSTENCILMODE, FALSE);
        d->SetRenderState(D3DRS_STENCILREF, 1);
        d->SetRenderState(D3DRS_STENCILMASK, 0xFF);
        d->SetRenderState(D3DRS_STENCILWRITEMASK, 0);
        d->SetRenderState(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
        d->SetRenderState(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
        d->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
    }
    // the mask: 0 on the riders, 1 elsewhere, drawn only in a box around each rider on screen (the whole screen took
    // 1.3 ms on a throttled Radeon 610M; the soft copy doesn't read it outside the boxes' union). One box per rider:
    // in a race one box round all of them covered most of the picture (user 2026-12-21: frame drops mid-race)
    RECT box{0, 0, 0, 0}, each[8];
    int nEach = 0;
    if (mask) {
        LONG x0 = (LONG)W, y0 = (LONG)H, x1 = 0, y1 = 0;
        for (int i = 0; i < nRiders && nEach < 8; ++i) {
            if (riders[i].r <= 0) continue;
            const float rx = riders[i].r * H / W * 1.05f, ry = riders[i].r * 1.05f;
            RECT r{(LONG)std::clamp(std::floor((riders[i].u - rx) * W) - 2, 0.0f, (float)W),
                   (LONG)std::clamp(std::floor((riders[i].v - ry) * H) - 2, 0.0f, (float)H),
                   (LONG)std::clamp(std::ceil((riders[i].u + rx) * W) + 2, 0.0f, (float)W),
                   (LONG)std::clamp(std::ceil((riders[i].v + ry) * H) + 2, 0.0f, (float)H)};
            if (r.right <= r.left || r.bottom <= r.top) continue;
            each[nEach++] = r;
            x0 = std::min(x0, r.left); y0 = std::min(y0, r.top); x1 = std::max(x1, r.right); y1 = std::max(y1, r.bottom);
        }
        if (nEach) box = {x0, y0, x1, y1};
    }
    const bool boxed = nEach > 0;
    if (g_test.on) {   // background test: how much of the picture the mask box covers
        static double fsum = 0, fmax = 0;
        static int fn = 0, fon = 0;
        double f = 0;
        for (int i = 0; i < nEach; ++i) f += double(each[i].right - each[i].left) * (each[i].bottom - each[i].top) / (double(W) * H);
        fsum += f; fmax = std::max(fmax, f); ++fn; fon += boxed;
        if (fn == 300) {
            Log("rider mask box (test, 300 frames): in %d, area avg %.0f %% max %.0f %% of the picture", fon, 100 * fsum / fn, 100 * fmax);
            fsum = fmax = 0; fn = fon = 0;
        }
    }
    if (boxed) {
        d->SetRenderTarget(0, g_rideMask.surf);
        D3DVIEWPORT9 vp{0, 0, W, H, 0.0f, 1.0f};
        d->SetViewport(&vp);
        const D3DRECT cr{box.left, box.top, box.right, box.bottom};
        d->Clear(1, &cr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        d->SetRenderState(D3DRS_STENCILENABLE, TRUE);
        d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        Sampler(d, 0, src, false);
        const float c0[4] = {0, 0, 0, 0};   // PS_Logo at opacity 0: alpha 0
        d->SetPixelShaderConstantF(0, c0, 1);
        for (int i = 0; i < nEach; ++i) {
            d->SetScissorRect(&each[i]);
            Pass(d, g_rideMask.surf, W, H, g_psLogo);
        }
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    }
    const float rect[4] = {boxed ? (float)box.left / W : 2.0f, boxed ? (float)box.top / H : 2.0f,
                           boxed ? (float)box.right / W : -1.0f, boxed ? (float)box.bottom / H : -1.0f};
    d->SetPixelShaderConstantF(25, rect, 1);
    if (marks && marks[0]) marks[0]->Issue(D3DISSUE_END);
    // the soft copy: level 0 from the picture and the mask, then each level the average of the one above
    IDirect3DSurface9* lvl = nullptr;
    const float taps[4] = {maxTaps, 0, 1.0f / W, 1.0f / H};
    d->SetPixelShaderConstantF(24, taps, 1);
    Sampler(d, 0, src, false);
    Sampler(d, 1, g_rideMask.tex, false);
    if (SUCCEEDED(g_rideMip->GetSurfaceLevel(0, &lvl))) {
        Pass(d, lvl, mw, mh, g_psRideMip0);
        lvl->Release();
    } else {
        ok = false;
    }
    Sampler(d, 1, nullptr);
    const float c1[4] = {0, 1, 0, 0};   // PS_Logo at full opacity: one linear tap between 4 texels = their average
    d->SetPixelShaderConstantF(0, c1, 1);
    for (UINT i = 0; ok && i < 4; ++i) {
        Sampler(d, 0, i == 0 ? (IDirect3DBaseTexture9*)g_rideMip : g_rideMipTmp[i - 1].tex);
        Pass(d, g_rideMipTmp[i].surf, g_rideMipTmp[i].w, g_rideMipTmp[i].h, g_psLogo);
        lvl = nullptr;
        ok = SUCCEEDED(g_rideMip->GetSurfaceLevel(i + 1, &lvl)) &&
             SUCCEEDED(d->StretchRect(g_rideMipTmp[i].surf, nullptr, lvl, nullptr, D3DTEXF_POINT));
        if (lvl) lvl->Release();
    }
    // each pixel's streak, small (s0 the picture, s1 the depth)
    Sampler(d, 0, src);
    Sampler(d, 1, g_depth, false);
    velSetup(vw, vh);
    d->SetPixelShaderConstantF(24, taps, 1);
    Pass(d, g_rideVel.surf, vw, vh, velPs);
    if (marks && marks[1]) marks[1]->Issue(D3DISSUE_END);
    if (ok) {
        // one full-size pass: the riders sharp (stencil), everything else along its streak
        Sampler(d, 0, src);   // linear: Smooth Edges samples between pixels (at their centres it's the same)
        Sampler(d, 1, g_rideVel.tex);
        Sampler(d, 2, g_rideMip);
        d->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(2, D3DSAMP_MAXMIPLEVEL, 0);
        d->SetSamplerState(2, D3DSAMP_MIPMAPLODBIAS, 0);
        const float fx[4] = {1.0f / W, 1.0f / H, fxaa ? 1.0f : 0.0f, debug ? 1.0f : 0.0f}, br[4] = {bright, 0, 0, 0};
        d->SetPixelShaderConstantF(23, fx, 1);
        d->SetPixelShaderConstantF(26, br, 1);
        if (mask) {
            d->SetRenderState(D3DRS_STENCILENABLE, TRUE);
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL);
        }
        Pass(d, out, W, H, g_psRideComposite);
        if (mask) {
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
            Pass(d, out, W, H, fxaa ? g_psFxaa : g_psRideKeep);
            d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        }
        Sampler(d, 1, nullptr);
        Sampler(d, 2, nullptr);
    }
    if (ds) {
        if (mask) d->SetDepthStencilSurface(ds);
        ds->Release();
    }
    return ok;
}
}  // namespace

bool PhotoFxRideBlur(IDirect3DDevice9* d, const RideBlurParams& p, IDirect3DQuery9* const* marks) {
    const bool redirected = g_rideGameRt != nullptr;
    if (!Shaders(d) || (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        g_rideSb = nullptr;
        PhotoFxSceneEnd(d);
        return false;
    }
    // the picture: our texture (redirected), or a copy of the game's target
    IDirect3DSurface9* rt = nullptr;
    if (redirected) {
        g_rideGameRt->AddRef();
        rt = g_rideGameRt;
        IDirect3DSurface9* cur = nullptr;
        d->GetRenderTarget(0, &cur);
        const bool ours = cur == g_rideScene.surf;
        if (cur) cur->Release();
        if (!ours) { SceneRestore(d, false); rt->Release(); return false; }   // logs, copy path from the next frame
    } else if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) {
        return false;
    }
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    const UINT W = rd.Width, H = rd.Height;
    IDirect3DTexture9* src = redirected ? g_rideScene.tex : nullptr;
    bool ok = true;
    if (!redirected) {   // anti-aliased or the game changed targets: a full-size copy (resolved) to read from
        ok = CopyTarget(d, rt, rd, g_scene);
        src = g_scene.tex;
    }
    UINT vw = 0, vh = 0;
    if (ok) {
        g_rideSb->Capture();
        BaseStates(d);
        // the mask covers each rider's own pixels: 72 in round its middle (bike and rider, stretched-out tricks
        // included), not the roomy depth-check circles (115 / 104 in), which at chase distance covered the whole
        // picture, so the mask pass ran full-screen every frame (user 2026-12-21: frame drops mid-race)
        const float atCam = 4.0f;
        auto tight = [&](float r, float roomy) { return r >= atCam ? r : r * (72.0f / roomy); };
        Circle riders[5] = {{p.riderUv[0], p.riderUv[1], tight(p.riderRadius, 115.2f)}};
        for (int i = 0; i < 4; ++i) riders[i + 1] = {p.mask.otherUv[i][0], p.mask.otherUv[i][1], tight(p.mask.otherUv[i][2], 104.0f)};
        ok = Streaks(d, src, rt, W, H, p.quality > 0 ? 4.0f : 6.0f, PhotoFxSmoothEdges(), g_test.on && g_test.blurDebug > 0,
                     riders, 5, g_psRideVel, [&](UINT w, UINT h) { RideConstants(d, p, (float)W / H, w, h); }, marks, vw, vh,
                     redirected ? g_bright : 1.0f);
        g_rideSb->Apply();
    }
    if (redirected) {
        // the game's target back (Apply put ours back as the current one); unblurred copy if a step failed
        d->SetRenderTarget(0, g_rideGameRt);
        d->SetViewport(&g_rideGameVp);
        if (!ok) {
            d->StretchRect(g_rideScene.surf, nullptr, g_rideGameRt, nullptr, D3DTEXF_NONE);
            if (g_bright != 1.0f) BrightnessBlend(d, (int)std::lround(g_bright * 100.0f));   // deferred, not drawn yet
        }
        g_bright = 1.0f;
        Rel(g_rideGameRt);
    } else {
        d->SetRenderTarget(0, rt);
    }
    rt->Release();
    static bool logged = false;
    if (!logged) {
        logged = true;
        Log("speed blur: %s (%ux%u, full-size streaks, directions at %ux%u, %s, %s)", ok ? "running" : "failed", W, H, vw, vh,
            redirected ? "drawn into a texture" : "copied from the screen",
            g_depth ? "by depth" : "no depth buffer: by the rider's distance");
    }
    return ok;
}