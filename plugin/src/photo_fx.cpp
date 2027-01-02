// Photo mode filters: a post-process over the 3D picture (called from DrawAllHook, after the world and before the
// game's 2D drawing, so the HUD / menus and our overlay stay unfiltered).
//   1. copy the render target into a texture (StretchRect also resolves anti-aliasing)
//   2. speed blur (optional): radial streaks into a second full-size texture
//   3. focus blur (optional): half-size copy, Gaussian across + down (twice for wide blurs)
//   4. motion blur (optional): a "ghost" texture that follows the picture over time (camera moves smear)
//   5. final pass back onto the render target: focus mix, ghost, exposure, colour filter, contrast, saturation,
//      vignette, grain
// Shaders: photo.hlsl, compiled ahead of time (shaders\photo_shaders.h). Shader model 3.
#include "gpu_prof.h"
#include "photo_fx.h"
#include "perf.h"
#include "ride_blur.h"
#include "ruts.h"
#include "lighting.h"
#include "looks.h"
#include "camera.h"
#include "dirt.h"
#include "fog.h"
#include "lamps.h"
#include "sun.h"
#include "sun_map.h"
#include "tracks.h"
#include "water.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include "canopy.h"
#include "config.h"
#include "discord.h"
#include "log.h"
#include "test.h"
#include "photo_logo.h"
#include "photo_mode.h"
#include "brightness.h"
#include "photo_save.h"
#include "rider_mask.h"
#include "shaders/photo_shaders.h"

namespace { int64_t g_sbTicks = 0; int g_sbTimes = 0; }
void SbCapture(IDirect3DStateBlock9* s) { const int64_t t = PerfNow(); s->Capture(); g_sbTicks += PerfNow() - t; ++g_sbTimes; }
void SbApply(IDirect3DStateBlock9* s) { const int64_t t = PerfNow(); s->Apply(); g_sbTicks += PerfNow() - t; ++g_sbTimes; }
double SbMs(int& times) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const double ms = g_sbTicks * 1000.0 / f.QuadPart;
    times = g_sbTimes; g_sbTicks = 0; g_sbTimes = 0;
    return ms;
}

namespace {

IDirect3DDevice9* g_dev = nullptr;
IDirect3DVertexShader9 *g_vs = nullptr, *g_vsLamp = nullptr;
IDirect3DPixelShader9* g_psLamp = nullptr;
IDirect3DVertexShader9* g_vsRain = nullptr;
IDirect3DPixelShader9* g_psRain = nullptr;
IDirect3DPixelShader9 *g_psDown = nullptr, *g_psBlur = nullptr, *g_psFinal = nullptr, *g_psAccum = nullptr, *g_psRadial = nullptr,
                      *g_psPan = nullptr, *g_psLogo = nullptr, *g_psRideVel = nullptr, *g_psVelSoft = nullptr, *g_psLitStreak = nullptr,
                      *g_psRideComposite = nullptr, *g_psRideMip0 = nullptr, *g_psFxaa = nullptr, *g_psPanVel = nullptr, *g_psRideKeep = nullptr,
                      *g_psVignette = nullptr, *g_psRelight = nullptr,
                      *g_psRayMask = nullptr, *g_psRayBlur = nullptr, *g_psRayAdd = nullptr, *g_psSunProbe = nullptr;
float g_punch = 0;       // ... and its contrast (Punch in photo.hlsl)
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
Rt g_aoZ;                               // the depth, as small as the ambient occlusion
Rt g_scene, g_scene2, g_halfA, g_halfB, g_ghost, g_ghost2;
// Speed Blur: each pixel's streak (small), the riders' mask (full size), the soft copy's levels 1-4 before they are
// copied into its mip levels (a level can't be read while another level of the same texture is drawn to)
Rt g_airSoft;
Rt g_air;                               // fog and floodlight beams, half the light layer's size (PS_Air*)
Rt g_rainSrc;                           // the picture, small: what the drops on the camera show
Rt g_dustCover, g_rideMarks;            // where the last pass has dirt or edges of light to look for (PS_VelMarks)
IDirect3DPixelShader9 *g_psDustCover = nullptr, *g_psVelMarks = nullptr;
Rt g_litStreak[2], g_rideVel, g_rideVelSoft, g_rideMask, g_rideMipTmp[4];
IDirect3DTexture9* g_rideMip = nullptr;   // the soft copy: half size and 4 smaller levels, premultiplied by the mask
UINT g_rideMipW = 0, g_rideMipH = 0;
D3DFORMAT g_rideVelFmt = D3DFMT_UNKNOWN;
Rt g_rideScene;                         // Speed Blur, cheap path: the world is drawn into this instead of the game's target
Rt g_lit;                               // Realistic Lighting on the ground, half size (PhotoFxRelight)
Rt g_shift;                             // ...and its relief: where the full-size pass reads each pixel's colour
bool g_relief = false;                  // ...holds this frame's
Rt g_rayA, g_rayB;                      // Sun Rays, a sixth of the size
// a few pixels of the picture and their copy for reading: the sun's place in the sky (sun.cpp), the ground's colour (dirt.cpp)
struct Probe { Rt rt; IDirect3DSurface9* sys = nullptr; int age = -1; } g_probes[4];   // age: frames since it was drawn, -1 = none under way
// water and wheel tracks (PhotoFxRelight): made at the first use; without them the rest goes on
IDirect3DVertexShader9 *g_vsWater = nullptr, *g_vsTrack = nullptr;
IDirect3DPixelShader9 *g_psWater = nullptr, *g_psTrack = nullptr, *g_psWake = nullptr, *g_psHaze = nullptr, *g_psAir[3] = {}, *g_psHazeAir = nullptr, *g_psAirSoft = nullptr, *g_psArena = nullptr, *g_psLampMask = nullptr, *g_psGlowAdd = nullptr, *g_psDepthProbe = nullptr, *g_psLens = nullptr, *g_psSpeck = nullptr, *g_psAo = nullptr, *g_psAoBlur = nullptr, *g_psAoDepth = nullptr, *g_psRelightAo = nullptr, *g_psDapple = nullptr, *g_psSunFirst = nullptr, *g_psSunEdge = nullptr, *g_psSunlitAll = nullptr, *g_psSunRider = nullptr;
IDirect3DPixelShader9* g_psSunlit = nullptr;
Rt g_small, g_sunFirst[2];                             // the picture at the light layer's size (PS_Sunlit)
IDirect3DTexture9 *g_gaps = nullptr, *g_leaves = nullptr;    // the gaps the light falls through (PS_Dapple): between clouds, and in the woods
Rt g_mirror[2];   // what the water mirrors, and it softened
IDirect3DPixelShader9* g_psWaterMirror = nullptr;
Rt g_ao[2];   // ambient occlusion, and it smoothed
IDirect3DVertexDeclaration9* g_trackDecl = nullptr;
IDirect3DTexture9* g_wave = nullptr;
bool g_onGroundFail = false;
PlaceLook g_look{};                     // looks.cpp; level null = none
bool g_picture = false;                 // the picture at hand is the redirected world (the mood goes on with its last pass)
bool g_litUsed = false;                 // ...holds this frame's, not yet on the picture
Rt g_dust;                              // dirt, dust and smoke of this frame, premultiplied (PhotoFxParticlesBegin)
bool g_dustUsed = false;                // ...holds something not yet in the picture
IDirect3DSurface9* g_dustRt = nullptr;  // the target a particle draw goes back to
D3DVIEWPORT9 g_dustVp{};
DWORD g_dustStates[5];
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
IDirect3DPixelShader9* g_psConsoleFog = nullptr;
bool g_consoleFog = false;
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
              SUCCEEDED(d->CreatePixelShader(kPsRelight, &g_psRelight)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRayMask, &g_psRayMask)) && SUCCEEDED(d->CreatePixelShader(kPsRayBlur, &g_psRayBlur)) &&
              SUCCEEDED(d->CreatePixelShader(kPsRayAdd, &g_psRayAdd)) && SUCCEEDED(d->CreatePixelShader(kPsSunProbe, &g_psSunProbe)) &&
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

void PassN(IDirect3DDevice9* d, IDirect3DSurface9* target, UINT w, UINT h, IDirect3DPixelShader9* ps, const char* name) {
    d->SetRenderTarget(0, target);
    D3DVIEWPORT9 vp{0, 0, w, h, 0.0f, 1.0f};
    d->SetViewport(&vp);
    const float hp[4] = {-1.0f / w, 1.0f / h, 0, 0};
    d->SetVertexShaderConstantF(0, hp, 1);
    d->SetPixelShader(ps);
    struct V { float x, y, z, u, v; } q[4] = {{-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {1, -1, 0, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    ProfMark(d, name);
}
#define Pass(d, rt, w, h, ps) PassN(d, rt, w, h, ps, #ps)

// only the part r of it
void PassPartN(IDirect3DDevice9* d, UINT w, UINT h, const RECT& r, IDirect3DPixelShader9* ps, const char* name) {
    const float hp[4] = {-1.0f / w, 1.0f / h, 0, 0}, l = (float)r.left / w, t = (float)r.top / h, e = (float)r.right / w, b = (float)r.bottom / h;
    d->SetVertexShaderConstantF(0, hp, 1);
    d->SetPixelShader(ps);
    struct V { float x, y, z, u, v; } q[4] = {{l * 2 - 1, 1 - t * 2, 0, l, t}, {e * 2 - 1, 1 - t * 2, 0, e, t}, {l * 2 - 1, 1 - b * 2, 0, l, b}, {e * 2 - 1, 1 - b * 2, 0, e, b}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    ProfMark(d, name);
}
#define PassPart(d, w, h, r, ps) PassPartN(d, w, h, r, ps, #ps)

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

// Realistic Lighting's full-size step: draws only beside the riders and bikes (stencil 1 on our depth, rider_mask.cpp), which have
// their own light. Returns the depth buffer to hand to RiderStencilEnd, null when there is nothing to leave out.
IDirect3DSurface9* RiderStencil(IDirect3DDevice9* d) {
    IDirect3DSurface9* ds = nullptr;
    if (!RiderMaskReady() || !g_intzSurf || FAILED(d->GetDepthStencilSurface(&ds)) || !ds) return nullptr;
    if (FAILED(d->SetDepthStencilSurface(g_intzSurf))) { ds->Release(); return nullptr; }
    static const struct { D3DRENDERSTATETYPE s; DWORD v; } k[] = {{D3DRS_TWOSIDEDSTENCILMODE, FALSE}, {D3DRS_STENCILREF, 1}, {D3DRS_STENCILMASK, 0x01},
        {D3DRS_STENCILWRITEMASK, 0}, {D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP}, {D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP}, {D3DRS_STENCILPASS, D3DSTENCILOP_KEEP},
        {D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL}, {D3DRS_STENCILENABLE, TRUE}};
    for (const auto& e : k) d->SetRenderState(e.s, e.v);
    return ds;
}
void RiderStencilEnd(IDirect3DDevice9* d, IDirect3DSurface9* ds) {
    if (!ds) return;
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetDepthStencilSurface(ds);
    ds->Release();
}

float g_gapsSun[4] = {};              // the sunlight of the pockets of light (c9), as Gaps() set it
float g_vigSides = 0, g_vigTop = 0;   // the race vignette this frame (PhotoFxVignetteWant)...
bool g_vigDone = false;               // ... and whether the last pass has drawn it
// Mood()'s c37..c39 and c42. leaf under 0: quieter leaves and grass, from the game's emerald towards olive, as they are outdoors (user 2026-12-28,
// Compound and Everglades: "more natural and not too vibrant while making it look refined and lifelike")
void MoodConstants(IDirect3DDevice9* d, float leaf) {
    static const float quiet[3] = {0.84f, 1.04f, 1.16f}, lush[3] = {0.90f, 1.05f, 0.92f};
    const float z = g_look.contrast;
    float k[3][4] = {};
    for (int i = 0; i < 3; ++i) {
        const float t = g_look.tint[i] - 1;
        k[0][i] = z * (1 + 0.45f * t);
        k[1][i] = z * 0.55f * t;
        k[2][i] = ((leaf < 0 ? quiet : lush)[i] - 1) * leaf;
    }
    k[0][3] = g_look.lift;
    k[2][3] = (leaf < 0 ? 0.30f : 0.16f) * leaf;
    const float o[4] = {g_look.colour, 0.42f * (1 - z), g_punch, 0};
    d->SetPixelShaderConstantF(37, &k[0][0], 3);
    d->SetPixelShaderConstantF(42, o, 1);
}
// those three's constants: the brightness (br, c26), the mood, the picture's size, the vignette
void PictureConstants(IDirect3DDevice9* d, const float br[4], bool mood, UINT W, UINT H, bool vig = false) {
    const float e = br[0], m2[4] = {0, 0, 0, mood && g_look.level ? 1.0f : 0.0f};
    const float x[2][4] = {{e, e > 1 ? 0.5f : 1e9f, 1 / std::max(e - 0.5f, 0.001f), std::max((e - 0.5f) * 2, 1.0f) - 1},
                           {(float)W, (float)H, 1.0f / std::max(g_lit.w, 1u), 1.0f / std::max(g_lit.h, 1u)}};
    const float asp = (float)W / H, corner = 2 / std::sqrt(asp * asp + 1), v[4] = {vig ? g_vigSides : 0, vig ? g_vigTop : 0, asp * corner, corner};
    d->SetPixelShaderConstantF(26, br, 1);
    d->SetPixelShaderConstantF(29, m2, 1);
    d->SetPixelShaderConstantF(40, &x[0][0], 2);
    d->SetPixelShaderConstantF(43, v, 1);
    MoodConstants(d, g_look.leaf);
}
// the riders after it: quieter leaves are not for green bikes
void RiderMood(IDirect3DDevice9* d) { MoodConstants(d, std::max(g_look.leaf, 0.0f)); }
// PS_RideComposite / PS_Fxaa / PS_RideKeep: 0 no light on the ground, 1 light, 2 light and relief
// Smooth Edges' softness of what is far away: its constant and the depth (off: near things and the riders)
bool SoftFar(IDirect3DDevice9* d, bool on, bool light = false) {   // light: also for LightAt; whether it can
    float n = 0, f = 0;
    float c[4] = {};
    const bool can = (on || light) && g_depth && CameraClip(n, f) && n > 0 && f > n;
    if (can) { c[0] = f / (f - n); c[1] = 360.0f * (f - n) / (n * f); c[2] = on && !GameCloseUpMenu() ? 0.97f : 0.0f; c[3] = (float)g_lit.h; }
    d->SetPixelShaderConstantF(28, c, 1);
    Sampler(d, 6, can ? g_depth : nullptr, false);
    return can && light;
}
// The light layer and the fog in 16-bit floating point: with 256 steps, and those doubled when it goes onto the picture, soft fog stood there in bands
// (user 2026-12-27: "the weird banding/artifacting around the fog"). 8 bits where the card can't blend or filter that.
D3DFORMAT LightFormat(IDirect3DDevice9* d) {
    static D3DFORMAT f = D3DFMT_UNKNOWN;
    if (f != D3DFMT_UNKNOWN) return f;
    f = D3DFMT_A8R8G8B8;
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DDISPLAYMODE dm{};
    if (SUCCEEDED(d->GetDirect3D(&d3d)) && d3d) {
        if (SUCCEEDED(d->GetCreationParameters(&cp)) && SUCCEEDED(d->GetDisplayMode(0, &dm)) &&
            SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, dm.Format, D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_FILTER | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16F))) f = D3DFMT_A16B16G16R16F;
        d3d->Release();
    }
    Log("realistic lighting: light in %s", f == D3DFMT_A8R8G8B8 ? "8 bits" : "16-bit floating point");
    return f;
}
float LitLevel() { return !g_litUsed ? 0.0f : g_relief ? 2.0f : 1.0f; }

// The particle layer over `target` (frames whose picture doesn't go through the streaks' last pass).
void DustFlatten(IDirect3DDevice9* d, IDirect3DSurface9* target) {
    if (!g_dustUsed) return;
    g_dustUsed = false;
    if (!g_psLogo || (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) { g_rideSb = nullptr; return; }
    IDirect3DSurface9* was = nullptr;
    D3DVIEWPORT9 vp{};
    d->GetRenderTarget(0, &was);
    d->GetViewport(&vp);
    SbCapture(g_rideSb);
    BaseStates(d);
    Sampler(d, 0, g_dust.tex, false);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
    const float c0[4] = {0, 1, 0, 0};   // PS_Logo at full opacity: the texture as it is
    d->SetPixelShaderConstantF(0, c0, 1);
    Pass(d, target, g_dust.w, g_dust.h, g_psLogo);
    SbApply(g_rideSb);
    if (was) { d->SetRenderTarget(0, was); was->Release(); }
    d->SetViewport(&vp);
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
        if (sb) SbApply(sb);                 // shaders, textures, samplers, states, viewport
        Rel(rt);
        Rel(sb);
    }
};

}  // namespace

bool PhotoFxParams::any() const {
    return exposure != 1.0f || punch > 0 || contrast != 1.0f || saturation != 1.0f || vignette > 0 || topShade > 0 || grain > 0 ||
           (focusMode && focusAmount > 0) || ghost > 0 || speedBlur > 0 || pan || letterbox > 0 || frame > 0 || debugDepth ||
           matrix[0][0] != 1 || matrix[1][1] != 1 ||
           matrix[2][2] != 1 || matrix[0][1] != 0 || matrix[0][2] != 0 || matrix[1][0] != 0 || matrix[1][2] != 0 ||
           matrix[2][0] != 0 || matrix[2][1] != 0 || matrix[0][3] != 0 || matrix[1][3] != 0 || matrix[2][3] != 0;
}

void PhotoFxDepthBegin(IDirect3DDevice9* d) {
    // MTX disables fog for the HUD at 0x59CCFA, before our world-end hook.
    g_consoleFog = g_cfg.lighting == Config::Lighting::PS2 && *(const uint8_t*)0x73E230 && !GameCloseUpMenu() && !GameInPaddock();
    g_depth = nullptr;
    g_dustUsed = g_litUsed = false;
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

bool PhotoFxParticlesBegin(IDirect3DDevice9* d, bool additive) {
    if (!d || !g_gameDs || !g_intzSurf || g_dustRt || (!g_rideGameRt && !PhotoActive()) || !Shaders(d)) return false;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd{}, zd{};
    rt->GetDesc(&rd);
    g_intzSurf->GetDesc(&zd);
    if (rd.MultiSampleType != D3DMULTISAMPLE_NONE || rd.Width != zd.Width || rd.Height != zd.Height ||
        (g_rideGameRt && rt != g_rideScene.surf) || !g_dust.Make(d, rd.Width, rd.Height, D3DFMT_A8R8G8B8)) {
        rt->Release();
        return false;
    }
    d->GetViewport(&g_dustVp);
    if (FAILED(d->SetRenderTarget(0, g_dust.surf))) { rt->Release(); return false; }   // resets the viewport to all of it
    if (!g_dustUsed) d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    g_dustUsed = true;
    g_dustRt = rt;
    d->SetViewport(&g_dustVp);
    static const D3DRENDERSTATETYPE k[5] = {D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA,
                                            D3DRS_BLENDOPALPHA, D3DRS_COLORWRITEENABLE};
    for (int i = 0; i < 5; ++i) d->GetRenderState(k[i], &g_dustStates[i]);
    // the colour blends as the game set it (over black: premultiplied); the alpha keeps how much of the world is covered
    const DWORD v[5] = {TRUE, (DWORD)(additive ? D3DBLEND_ZERO : D3DBLEND_ONE), (DWORD)(additive ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA),
                        D3DBLENDOP_ADD, 0xF};
    for (int i = 0; i < 5; ++i) d->SetRenderState(k[i], v[i]);
    return true;
}

void PhotoFxParticlesEnd(IDirect3DDevice9* d) {
    if (!g_dustRt) return;
    static const D3DRENDERSTATETYPE k[5] = {D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA,
                                            D3DRS_BLENDOPALPHA, D3DRS_COLORWRITEENABLE};
    for (int i = 0; i < 5; ++i) d->SetRenderState(k[i], g_dustStates[i]);
    d->SetRenderTarget(0, g_dustRt);
    d->SetViewport(&g_dustVp);
    Rel(g_dustRt);
}

namespace {
bool StateBlock(IDirect3DDevice9* d);

void ConsoleFog(IDirect3DDevice9* d) {
    const DWORD rgba = *(const DWORD*)0x65ED7C;
    const float gain = std::clamp((rgba >> 24) / 128.f, 0.003f, 0.997f);
    // SLUS-20399 0x18C748 scales the projection's w by the gain, and VU1 0x15F compares that w with the script's distance:
    // visibility = 1 - gain + distance / z, so the fog begins at distance / gain.
    const float start = *(const float*)0x65ED60 / gain;
    float n, f;
    if (!(start > 0) || !CameraClip(n, f) || !StateBlock(d)) return;
    static DWORD told = 0;
    if (g_test.on && GetTickCount() - told > 5000) { told = GetTickCount(); Log("console fog: start %.1f, colour %08lX, clip %.1f to %.0f", start, rgba, n, f); }
    if (!g_psConsoleFog && FAILED(d->CreatePixelShader(kPsConsoleFog, &g_psConsoleFog))) return;
    D3DVIEWPORT9 vp;
    if (FAILED(d->GetViewport(&vp)) || !vp.Width || !vp.Height) return;

    const float c[2][4] = {{(rgba & 255) / 255.f, ((rgba >> 8) & 255) / 255.f, ((rgba >> 16) & 255) / 255.f,
                            gain},
                           {start / f, start * (f - n) / (n * f), 0, 0}};
    SbCapture(g_rideSb);
    BaseStates(d);
    Sampler(d, 0, g_depth, false);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetPixelShaderConstantF(0, c[0], 2);
    const RECT full = {0, 0, (LONG)vp.Width, (LONG)vp.Height};
    PassPart(d, vp.Width, vp.Height, full, g_psConsoleFog);
    SbApply(g_rideSb);
}
}  // namespace

IDirect3DTexture9* PhotoFxDepthEnd(IDirect3DDevice9* d) {
    if (!g_gameDs) return g_depth = nullptr;
    d->SetDepthStencilSurface(g_gameDs);
    Rel(g_gameDs);
    g_depth = g_intz;
    if (g_consoleFog && !*(volatile uint8_t*)0x7656E4) ConsoleFog(d);
    return g_depth;
}

void PhotoFxRelease() {
    g_scene.Release(); g_scene2.Release(); g_halfA.Release(); g_halfB.Release(); g_ghost.Release(); g_ghost2.Release();
    g_ghostValid = false;
    if (g_rideGameRt && g_dev) g_dev->SetRenderTarget(0, g_rideGameRt);
    Rel(g_rideGameRt);
    g_rideVel.Release(); g_rideVelSoft.Release(); g_litStreak[0].Release(); g_litStreak[1].Release(); g_air.Release(); g_airSoft.Release(); g_rideMask.Release(); for (Rt& r : g_rideMipTmp) r.Release(); Rel(g_rideMip); g_rideMipW = g_rideMipH = 0;
    g_dust.Release(); g_dustUsed = false; Rel(g_dustRt);
    g_dustCover.Release(); g_rideMarks.Release(); Rel(g_psDustCover); Rel(g_psVelMarks);
    g_rideScene.Release(); Rel(g_rideSb); Rel(g_psRideVel); Rel(g_psVelSoft); Rel(g_psLitStreak); Rel(g_psRideComposite); Rel(g_psRideMip0); Rel(g_psFxaa); Rel(g_psPanVel); Rel(g_psRideKeep); Rel(g_psVignette); Rel(g_psRelight); g_lit.Release();
    g_shift.Release(); g_rayA.Release(); g_rayB.Release();
    for (Probe& p : g_probes) { p.rt.Release(); Rel(p.sys); p.age = -1; }
    Rel(g_psWaterMirror); g_mirror[0].Release(); g_mirror[1].Release(); Rel(g_vsWater); Rel(g_vsTrack); Rel(g_psWater); Rel(g_psTrack); Rel(g_psWake); Rel(g_psHaze); for (auto& q : g_psAir) Rel(q); Rel(g_psHazeAir); Rel(g_psAirSoft); Rel(g_psArena); Rel(g_psLampMask); Rel(g_psGlowAdd); Rel(g_vsLamp); Rel(g_psLamp); Rel(g_vsRain); Rel(g_psRain); g_rainSrc.Release(); Rel(g_psDepthProbe); Rel(g_psLens); Rel(g_psSpeck); Rel(g_psAo); Rel(g_psAoBlur); Rel(g_psAoDepth); g_aoZ.Release(); Rel(g_psRelightAo); Rel(g_psDapple); Rel(g_psSunlit); Rel(g_psSunFirst); Rel(g_psSunEdge); Rel(g_psSunlitAll); Rel(g_psSunRider); g_small.Release(); for (auto& q : g_sunFirst) q.Release(); SunMapRelease(); Rel(g_gaps); Rel(g_leaves); g_ao[0].Release(); g_ao[1].Release(); Rel(g_trackDecl); Rel(g_wave); WaterRelease();
    Rel(g_psRayMask); Rel(g_psRayBlur); Rel(g_psRayAdd); Rel(g_psSunProbe);
    Rel(g_psConsoleFog);
    LightingRelease(); DirtRelease(); SunRelease(); RutsRelease();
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
    if (g_test.loadShot) { Log("load test: target %p %ux%u fmt %d usage %lX", rt, rd.Width, rd.Height, rd.Format, rd.Usage); LogFlush(); }
    bool ok = CopyTarget(d, rt, rd, g_scene);
    if (g_test.loadShot) { Log("load test: copied %d", ok); LogFlush(); }
    ok = ok && Grab(d, g_scene);
    rt->Release();
    return ok;
}

bool PhotoFxApply(IDirect3DDevice9* d, const PhotoFxParams& p, bool capture) {
    // Smooth Edges in photo mode too (user 2026-12-21: "for photomode, the edges arent smooth like how the in-game did"):
    // the game's redirect (where riding gets its FXAA) is off in photo mode, so it runs first here, on the picture
    const bool aa = PhotoFxSmoothEdges();
    if (g_dustUsed && !p.pan) {   // no motion blur: the dirt is simply part of the picture
        IDirect3DSurface9* rt = nullptr;
        if (SUCCEEDED(d->GetRenderTarget(0, &rt)) && rt) { DustFlatten(d, rt); rt->Release(); }
    }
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
            PictureConstants(d, br, false, rd.Width, rd.Height);
            SoftFar(d, true);
            Pass(d, g_scene2.surf, rd.Width, rd.Height, g_psFxaa);
            SoftFar(d, false);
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
                DustFlatten(d, g_scene2.surf);
            }
            g_dustUsed = false;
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
            {p.frame, p.topShade, p.punch, 0}};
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

bool PhotoFxDeferBrightness(float factor, float punch) {
    if ((factor == 1.0f && punch <= 0) || !g_rideGameRt) { g_bright = 1.0f; g_punch = 0; return false; }
    g_bright = factor;
    g_punch = punch;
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
        DustFlatten(d, g_rideGameRt);
        if (g_bright != 1.0f) BrightnessBlend(d, g_bright);   // deferred, not drawn yet
    }
    g_bright = 1.0f;
    g_punch = 0;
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
    const float ahead[4] = {p.ahead[0], p.ahead[1], p.ahead[2], aspect};
    d->SetPixelShaderConstantF(28, ahead, 1);
    MaskConstants(d, p.mask);
}
}  // namespace

void PhotoFxSceneEnd(IDirect3DDevice9* d) {
    if (!g_rideGameRt || !d) return;
    // no blur this frame: Smooth Edges and / or the game brightness on the way to the game's target, else a plain copy
    const bool edges = PhotoFxSmoothEdges();
    IDirect3DSurface9* cur = nullptr;
    d->GetRenderTarget(0, &cur);
    const bool ours = cur == g_rideScene.surf;
    if (cur) cur->Release();
    if (!ours || (!edges && g_bright == 1.0f && g_punch <= 0 && !g_dustUsed && !g_litUsed && !g_look.level) || !Shaders(d) ||
        (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        SceneRestore(d, true);
        return;
    }
    D3DSURFACE_DESC rd{};
    g_rideGameRt->GetDesc(&rd);
    SbCapture(g_rideSb);
    BaseStates(d);
    Sampler(d, 0, g_rideScene.tex);
    Sampler(d, 1, nullptr);
    Sampler(d, 3, g_dustUsed ? g_dust.tex : nullptr, false);
    const float fx[4] = {1.0f / rd.Width, 1.0f / rd.Height, 1.0f, 0}, br[4] = {g_bright, g_dustUsed ? 1.0f : 0.0f, LitLevel(), SoftFar(d, true, g_litUsed) ? (float)g_lit.w : 0.0f};
    g_dustUsed = false;
    Sampler(d, 4, g_litUsed ? g_lit.tex : nullptr);
    Sampler(d, 5, g_litUsed && g_relief ? g_shift.tex : nullptr);
    d->SetPixelShaderConstantF(23, fx, 1);
    PictureConstants(d, br, true, rd.Width, rd.Height, true);
    g_bright = 1.0f;
    IDirect3DSurface9* ds = g_litUsed ? RiderStencil(d) : nullptr;
    g_litUsed = false;
    Pass(d, g_rideGameRt, rd.Width, rd.Height, edges ? g_psFxaa : g_psRideKeep);
    if (ds) {   // the riders, without the ground's light
        const float plain[4] = {br[0], br[1], 0, 0};
        SoftFar(d, false);
        RiderMood(d);
        d->SetPixelShaderConstantF(26, plain, 1);
        d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
        Pass(d, g_rideGameRt, rd.Width, rd.Height, edges ? g_psFxaa : g_psRideKeep);
        RiderStencilEnd(d, ds);
    }
    g_punch = 0;
    g_vigDone = true;
    SbApply(g_rideSb);
    d->SetRenderTarget(0, g_rideGameRt);
    d->SetViewport(&g_rideGameVp);
    Rel(g_rideGameRt);
}

namespace {
// Sun Rays into the light texture: the sky round the sun at a sixth of the size, smeared twice, added.
void Rays(IDirect3DDevice9* d, IDirect3DTexture9* src, UINT W, UINT H, const SunView& s) {
    const UINT w = std::max(1u, W / 6), h = std::max(1u, H / 6);
    if (!g_rayA.Make(d, w, h, D3DFMT_A8R8G8B8) || !g_rayB.Make(d, w, h, D3DFMT_A8R8G8B8)) return;
    float c0[4] = {s.uv[0], s.uv[1], (float)W / H, 0};
    const float c1[4] = {s.colour[0] * s.strength, s.colour[1] * s.strength, s.colour[2] * s.strength, s.strength};
    Sampler(d, 0, src);
    Sampler(d, 1, g_depth, false);
    d->SetPixelShaderConstantF(0, c0, 1);
    d->SetPixelShaderConstantF(1, c1, 1);
    Pass(d, g_rayA.surf, w, h, g_psRayMask);
    Sampler(d, 1, nullptr);
    Sampler(d, 0, g_rayA.tex);
    c0[3] = 0.72f / 64;
    d->SetPixelShaderConstantF(0, c0, 1);
    Pass(d, g_rayB.surf, w, h, g_psRayBlur);
    Sampler(d, 0, g_rayB.tex);
    c0[3] = 0.72f / 8;
    d->SetPixelShaderConstantF(0, c0, 1);
    Pass(d, g_rayA.surf, w, h, g_psRayBlur);
    Sampler(d, 0, g_rayA.tex);
    const float add[4] = {1.0f, 1.0f, 1.0f, 0.16f * s.strength};
    d->SetPixelShaderConstantF(1, add, 1);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
    Pass(d, g_lit.surf, g_lit.w, g_lit.h, g_psRayAdd);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
}
// small waves' slopes (xy, 128 = level), repeating, with smaller levels
IDirect3DTexture9* WaveTexture(IDirect3DDevice9* d) {
    if (g_wave) return g_wave;
    if (FAILED(d->CreateTexture(128, 128, 0, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &g_wave, nullptr))) return g_wave = nullptr;
    struct W { int x, y; float a, p; } w[16];
    uint32_t r = 0x9E3779B9;
    auto rnd = [&] { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return (r & 0xFFFF) / 65535.0f; };
    for (int i = 0; i < 16; ++i) {
        const float k = 1.6f + 9.5f * i / 15, th = rnd() * 6.283f;
        w[i] = {(int)std::lround(k * std::cos(th)), (int)std::lround(k * std::sin(th)), 0.36f / (1 + 0.10f * k), rnd() * 6.283f};
    }
    for (DWORD l = 0; l < g_wave->GetLevelCount(); ++l) {
        const int n = 128 >> l;
        D3DLOCKED_RECT lr;
        if (FAILED(g_wave->LockRect(l, &lr, nullptr, 0))) break;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                float sx = 0, sy = 0;
                for (const W& e : w) {
                    const float k = std::sqrt((float)(e.x * e.x + e.y * e.y));
                    if (k * 2.5f > n) continue;   // too small for this level
                    const float c = e.a * std::cos(6.28318f * ((e.x * (x + 0.5f) + e.y * (y + 0.5f)) / n) + e.p) / std::max(k, 1.0f);
                    sx += e.x * c; sy += e.y * c;
                }
                const auto b = [](float v) { return (DWORD)std::clamp((int)std::lround(127.5f + v * 100), 0, 255); };
                ((DWORD*)((uint8_t*)lr.pBits + y * lr.Pitch))[x] = 0xFF000000 | b(sx) << 16 | b(sy) << 8;
            }
        g_wave->UnlockRect(l);
    }
    return g_wave;
}
// Wheel tracks and water, at full size straight onto the picture (in the light layer, a third of the size, one saw its pixels: user 2026-12-27, "dont make
// them horribly low res"), with PS_Relight's constants and depth still set (photo.hlsl)
void OnGround(IDirect3DDevice9* d, const RelightParams& p, const Rt& pic, float aspect) {
    IDirect3DTexture9* src = pic.tex;
    D3DMATRIX wv, wp;
    const std::vector<WaterMesh>& water = WaterNow(wv, wp);
    const TrackVertex* tv = nullptr;
    const int tn = p.tracks ? TracksBuild(p.view, tv) : 0;
    const bool wet = p.water && !water.empty();
    if (!tn && !wet) return;
    if (g_onGroundFail) return;
    if (!g_trackDecl) {
        static const D3DVERTEXELEMENT9 k[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, {0, 28, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1}, D3DDECL_END()};
        if (FAILED(d->CreateVertexShader(kVsWater, &g_vsWater)) || FAILED(d->CreateVertexShader(kVsTrack, &g_vsTrack)) || FAILED(d->CreatePixelShader(kPsWater, &g_psWater)) ||
            FAILED(d->CreatePixelShader(kPsWaterMirror, &g_psWaterMirror)) || FAILED(d->CreatePixelShader(kPsTrack, &g_psTrack)) || FAILED(d->CreatePixelShader(kPsWake, &g_psWake)) || !WaveTexture(d) || FAILED(d->CreateVertexDeclaration(k, &g_trackDecl))) {
            g_onGroundFail = true;
            Log("realistic lighting: no water and wheel tracks on this graphics card");
            return;
        }
    }
    // the world's view (inches, the camera looks along +z) and projection, made from the camera: what the depth is read back with
    const CamView& c = p.view;
    const float* ax[3] = {c.right, c.up, c.fwd};
    float vr[3][4], cl[4][4];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) vr[i][j] = ax[i][j];
        vr[i][3] = -(ax[i][0] * c.pos[0] + ax[i][1] * c.pos[1] + ax[i][2] * c.pos[2]);
    }
    const float zs = p.farZ / (p.farZ - p.nearZ);
    for (int j = 0; j < 4; ++j) {
        cl[0][j] = vr[0][j] / p.tanX;
        cl[1][j] = vr[1][j] * aspect / p.tanX;
        cl[2][j] = vr[2][j] * zs - (j == 3 ? zs * p.nearZ : 0);
        cl[3][j] = vr[2][j];
    }
    float keep[7][4];
    d->GetPixelShaderConstantF(0, &keep[0][0], 7);
    const auto onto = [&](const Rt& t, bool full) {
        d->SetRenderTarget(0, t.surf);
        const D3DVIEWPORT9 vp{0, 0, t.w, t.h, 0.0f, 1.0f};
        d->SetViewport(&vp);
        const float hp[4] = {-1.0f / t.w, 1.0f / t.h, 0, 0}, half[4] = {full ? 0.0f : keep[5][0], full ? 0.0f : keep[5][1], 1.0f / t.w, 1.0f / t.h};
        d->SetVertexShaderConstantF(0, hp, 1);
        d->SetPixelShaderConstantF(5, half, 1);
    };
    d->SetVertexShaderConstantF(1, &cl[0][0], 4);
    d->SetVertexShaderConstantF(5, &vr[0][0], 3);
    Sampler(d, 0, src);
    Sampler(d, 1, g_depth, false);
    Sampler(d, 2, g_wave);
    d->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(2, D3DSAMP_MAXMIPLEVEL, 0);
    d->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    d->SetRenderState(D3DRS_CLIPPING, TRUE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    if (tn) {   // twice the product: 0.5 = as it is
        Sampler(d, 0, nullptr);
        onto(pic, true);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
        d->SetVertexDeclaration(g_trackDecl);
        d->SetVertexShader(g_vsTrack);
        d->SetPixelShader(g_psTrack);
        IDirect3DSurface9* ds = RiderStencil(d);   // not on a wheel that stands in a rut
        for (int at = 0; at < tn; at += 30000) d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)std::min(tn - at, 30000) / 3, tv + at, sizeof(TrackVertex));
        RiderStencilEnd(d, ds);
        ProfMark(d, "tracks");
    }
    if (wet && g_mirror[0].Make(d, g_lit.w, g_lit.h, LightFormat(d)) && g_mirror[1].Make(d, g_lit.w, g_lit.h, LightFormat(d))) {
        WaterRing ring[12];
        float centre[2] = {}, reach = 0, sun[3];
        const int rings = WaterRings(ring, centre, reach);
        const bool painted = SunDirection(sun);
        float ps[17][4] = {{c.right[0], c.right[1], c.right[2], WaterClock()}, {c.up[0], c.up[1], c.up[2], p.rays.on || painted ? 1.6f : 0.5f}, {c.fwd[0], c.fwd[1], c.fwd[2], 0.92f},
                           {p.toSun[0], p.toSun[1], p.toSun[2], p.lite ? 5.0f : 9.0f}, {centre[0], centre[1], reach, rings ? 1.0f : 0.0f}};
        if (painted) for (int i = 0; i < 3; ++i) ps[3][i] = sun[0] * ax[i][0] + sun[1] * ax[i][1] + sun[2] * ax[i][2];
        if (rings) std::memcpy(ps[5], ring, sizeof ring);
        d->SetPixelShaderConstantF(7, &ps[0][0], 17);
        // the riders in the reflection: the nearest three, each an upright picture facing the camera, a little nearer than his middle (his rear wheel)
        float man[5][4] = {}, at[8][3];
        const int men = CameraRiderPositions(at, 8);
        // where they are in this picture: the game's own numbers are a tick or more further on than what it has drawn
        if (D3DMATRIX bw, bv, bp; men && LightingBike(bw, bv, bp)) {
            const float off[3] = {bw._41 - at[0][0], bw._42 - at[0][1], bw._43 - at[0][2]};
            if (std::fabs(off[0]) + std::fabs(off[1]) + std::fabs(off[2]) < 250) for (int i = 0; i < men; ++i) for (int k = 0; k < 3; ++k) at[i][k] += off[k];
        }
        const float fl = std::max(std::hypot(c.fwd[0], c.fwd[2]), 0.05f), to[3] = {c.fwd[0] / fl, 0, c.fwd[2] / fl}, side[3] = {to[2], 0, -to[0]};
        int put = 0;
        for (int i = 0; i < men && put < 3; ++i) {
            float q[3] = {at[i][0] - to[0] * 22 - c.pos[0], at[i][1] - c.pos[1], at[i][2] - to[2] * 22 - c.pos[2]}, y;
            if (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] > 1500.0f * 1500.0f || !(WaterAt(at[i][0], at[i][2], y) || WaterAt(at[i][0] - to[0] * 90, at[i][2] - to[2] * 90, y))) continue;
            for (int k = 0; k < 3; ++k) man[put][k] = q[0] * ax[k][0] + q[1] * ax[k][1] + q[2] * ax[k][2];
            man[put++][3] = 1;
        }
        for (int k = 0; k < 3; ++k) {
            man[3][k] = to[0] * ax[k][0] + to[2] * ax[k][2];
            man[4][k] = side[0] * ax[k][0] + side[2] * ax[k][2];
        }
        man[3][3] = p.lite ? 2.45f : 1.72f;
        man[4][3] = g_dustUsed ? 1.0f : 0.0f;
        d->SetPixelShaderConstantF(28, &man[0][0], 5);
        Sampler(d, 3, g_dustUsed ? g_dust.tex : nullptr);
        float air[2][4] = {};
        SkySeen(air[0], air[1], p.sky);
        d->SetPixelShaderConstantF(35, &air[0][0], 2);
        for (int full = 0; full < 2; ++full) {
        if (!full) {
            Sampler(d, 0, src);
            onto(g_mirror[0], false);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            const auto b = [&](int i) { return (DWORD)std::clamp((air[0][i] + air[1][i]) * 127.5f, 0.0f, 255.0f); };
            d->Clear(0, nullptr, D3DCLEAR_TARGET, b(0) << 16 | b(1) << 8 | b(2), 1.0f, 0);   // beside the water: the sky's light
        } else {   // softened, then the surface onto the picture
            const float down[4] = {0, 0.9f / g_lit.h, 0, 0};
            d->SetVertexShader(g_vs);
            d->SetVertexDeclaration(g_decl);
            Sampler(d, 0, g_mirror[0].tex);
            d->SetPixelShaderConstantF(0, down, 1);
            Pass(d, g_mirror[1].surf, g_lit.w, g_lit.h, g_psBlur);
            d->SetPixelShaderConstantF(0, keep[0], 1);
            Sampler(d, 0, g_mirror[1].tex);
            onto(pic, true);
            d->SetVertexShaderConstantF(1, &cl[0][0], 4);
            d->SetVertexShaderConstantF(5, &vr[0][0], 3);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
        }
        // (the hidden parts left out by a depth test before the shader: no quicker, measured 2026-12-29)
        d->SetVertexShader(g_vsWater);
        d->SetPixelShader(full ? g_psWater : g_psWaterMirror);
        for (const WaterMesh& m : water) {
            d->SetFVF(m.fvf);
            d->SetVertexShader(g_vsWater);   // SetFVF of a fixed vertex format leaves it alone; drivers differ
            d->SetStreamSource(0, m.vb, m.offset, m.stride);
            d->SetIndices(m.ib);
            const WaterKind& w = WaterLooks(m);
            // in the light of the place
            const float day = std::clamp(0.25f + 0.75f * (p.sun[1] * 0.6f + p.sky[1]), 0.35f, 1.1f);
            const float body[2][4] = {{w.rgb[0] * day, w.rgb[1] * day, w.rgb[2] * day, w.pool}, {1 / w.clear, 0, 0, 0}};
            d->SetPixelShaderConstantF(33, &body[0][0], 2);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, 0, 0, m.verts, m.start, m.prims);
        }
        }
        ProfMark(d, "water");
        const TrackVertex* fv = nullptr;
        if (const int fn = WakeBuild(p.view, WaterClock(), fv)) {
            d->SetVertexDeclaration(g_trackDecl);
            d->SetVertexShader(g_vsTrack);
            d->SetPixelShader(g_psWake);
            d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)fn / 3, fv, sizeof(TrackVertex));
        }
    }
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderTarget(0, g_lit.surf);   // the picture is read again from here on
    d->SetPixelShaderConstantF(0, &keep[0][0], 7);
    Sampler(d, 0, src);
    d->SetVertexShader(g_vs);
    d->SetVertexDeclaration(g_decl);
}
// the place's haze over the light just made (PS_Relight's constants and depth still set), with the mist and dust on the ground and the floodlights'
// beams: those two are looked for in a picture of their own, a quarter of the pixels
bool g_beams = false;   // Arena ran this frame and left its constants (c16..c20)
void Haze(IDirect3DDevice9* d, const CamView& cv) {
    FogSet fog;
    bool thick = FogSetup(d, cv, fog);
    const int which = thick ? (g_beams ? 2 : 0) : 1;
    bool air = thick || g_beams;
    if (air) {
        const DWORD* code[3] = {kPsAirFog, kPsAirBeams, kPsAirBoth};
        if ((!g_psAir[which] && FAILED(d->CreatePixelShader(code[which], &g_psAir[which]))) || (!g_psHazeAir && FAILED(d->CreatePixelShader(kPsHazeAir, &g_psHazeAir))) ||
            !g_air.Make(d, std::max(1u, (g_lit.w + 1) / 2), std::max(1u, (g_lit.h + 1) / 2), LightFormat(d))) air = thick = false;
    }
    if (!air && g_look.hazeMost <= 0) return;
    if (thick) {
        d->SetPixelShaderConstantF(9, &fog.k[0][0], 7);
        d->SetPixelShaderConstantF(22, fog.tall, 1);
        IDirect3DTexture9* t[2] = {fog.ground, fog.noise};
        for (int i = 0; i < 2; ++i) {
            Sampler(d, 2 + i, t[i]);
            d->SetSamplerState(2 + i, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            d->SetSamplerState(2 + i, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        }
        d->SetSamplerState(3, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(3, D3DSAMP_MAXMIPLEVEL, 0);
    }
    if (air) {
        const float size[4] = {(float)g_air.w, (float)g_air.h, 1.0f / g_air.w, 1.0f / g_air.h}, none[4] = {};
        d->SetPixelShaderConstantF(21, size, 1);
        const float lit[4] = {g_look.arena > 0 ? 0.0f : 0.30f, 0, 0, 0};
        d->SetPixelShaderConstantF(23, lit, 1);
        if (!g_beams) d->SetPixelShaderConstantF(16, none, 1);
        if (!thick) { const float no[2][4] = {}; d->SetPixelShaderConstantF(12, no[0], 1); d->SetPixelShaderConstantF(14, no[0], 1); }
        Pass(d, g_air.surf, g_air.w, g_air.h, g_psAir[which]);
        Sampler(d, 4, g_air.tex, false);
        if ((g_psAirSoft || SUCCEEDED(d->CreatePixelShader(kPsAirSoft, &g_psAirSoft))) && g_airSoft.Make(d, g_air.w, g_air.h, LightFormat(d))) {
            Pass(d, g_airSoft.surf, g_air.w, g_air.h, g_psAirSoft);
            Sampler(d, 4, g_airSoft.tex, false);
        }
    }
    if (!g_psHaze && FAILED(d->CreatePixelShader(kPsHaze, &g_psHaze))) { g_psHaze = nullptr; return; }
    const float c[2][4] = {{g_look.haze[0], g_look.haze[1], g_look.haze[2], g_look.hazeMost}, {1.0f / std::max(g_look.hazeFar, 100.0f), g_look.hazeSky, g_look.hazeSun, 0}};
    d->SetPixelShaderConstantF(7, &c[0][0], 2);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } k[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, TRUE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_ONE}, {D3DRS_DESTBLEND, D3DBLEND_ONE}, {D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD}, {D3DRS_SRCBLENDALPHA, D3DBLEND_DESTALPHA},
        {D3DRS_DESTBLENDALPHA, D3DBLEND_SRCALPHA}, {D3DRS_COLORWRITEENABLE, 0xF}};
    for (const auto& e : k) d->SetRenderState(e.s, e.v);
    Pass(d, g_lit.surf, g_lit.w, g_lit.h, air ? g_psHazeAir : g_psHaze);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}
// ---- pockets of light (PS_Dapple) ----
constexpr int kGaps = 256;
// (the picture of the gaps covers g_look.wide inches before it repeats)
std::vector<float> g_gapsPic;
void GapsMake() {
    if (!g_gapsPic.empty()) return;
    g_gapsPic.assign(kGaps * kGaps, 0.0f);
    unsigned r = 20271227;
    auto rnd = [&] { r = r * 1664525u + 1013904223u; return (r >> 8) / 16777216.0f; };
    // a few wide openings, each with smaller ones round it: light comes through a crown in groups
    for (int k = 0; k < 13; ++k) {
        const float cx = rnd() * kGaps, cy = rnd() * kGaps;
        const int n = 5 + (int)(rnd() * 5);
        for (int i = 0; i < n; ++i) {
            const float a = rnd() * 6.2832f, away = i ? 10 + rnd() * 26 : 0, x = cx + std::cos(a) * away, y = cy + std::sin(a) * away, rx = i ? 3 + rnd() * 7 : 12 + rnd() * 9, ry = rx * (0.65f + rnd() * 0.5f), t = rnd() * 3.14f, m = i ? 0.45f + rnd() * 0.5f : 1.0f;
            const float ct = std::cos(t), st = std::sin(t);
            for (int v = -28; v <= 28; ++v) for (int u = -28; u <= 28; ++u) {
                const float p = (u * ct + v * st) / rx, q = (v * ct - u * st) / ry, e = std::clamp((1.25f - std::sqrt(p * p + q * q)) * 1.6f, 0.0f, 1.0f);
                float& g = g_gapsPic[(((int)y + v) & (kGaps - 1)) * kGaps + (((int)x + u) & (kGaps - 1))];
                g = std::max(g, e * e * (3 - 2 * e) * m);
            }
        }
    }
}
// Woods: the light through real leaves instead (canopy.h). Worked out once, beside the game (a quarter of a second); until then the picture above.
constexpr int kLeaves = 1024, kLeavesLow = 64;
std::vector<uint32_t> g_leavesPic;   // as the texture holds it
std::vector<float> g_leavesLow;   // ... small, for how much of it falls on the rider
std::atomic<int> g_leavesReady{0};             // 1 at work, 2 there
bool LeavesHere() { return g_look.wide <= 3000; }
std::vector<uint32_t> GapsPixels(const std::vector<float>& pic) {
    std::vector<uint32_t> out(pic.size());
    for (size_t i = 0; i < pic.size(); ++i) out[i] = 0xFF000000u | (uint32_t)(pic[i] * 255) * 0x010101u;
    return out;
}
void LeavesMake() {
    if (int none = 0; !g_leavesReady.compare_exchange_strong(none, 1)) return;
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        const DWORD t = GetTickCount();
        const std::vector<float> pic = canopy::Make(kLeaves);
        g_leavesPic = GapsPixels(pic);
        constexpr int k = kLeaves / kLeavesLow;
        g_leavesLow.assign(kLeavesLow * kLeavesLow, 0.0f);
        for (int y = 0; y < kLeaves; ++y) for (int x = 0; x < kLeaves; ++x) g_leavesLow[y / k * kLeavesLow + x / k] += pic[y * kLeaves + x] / (k * k);
        g_leavesReady = 2;
        float mean = 0;
        for (float v : g_leavesLow) mean += v / g_leavesLow.size();
        Log("light through leaves: made in %lu ms, %.0f %% of the ground in the sun", GetTickCount() - t, mean * 100);
    }).detach();
}
IDirect3DTexture9* GapsTexture(IDirect3DDevice9* d, const std::vector<uint32_t>& pic, int n) {
    IDirect3DTexture9* t = nullptr;
    if (FAILED(d->CreateTexture(n, n, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr))) return nullptr;
    D3DLOCKED_RECT r{};
    if (FAILED(t->LockRect(0, &r, nullptr, 0))) { t->Release(); return nullptr; }
    for (int y = 0; y < n; ++y) std::memcpy((uint8_t*)r.pBits + y * r.Pitch, &pic[(size_t)y * n], n * 4);
    t->UnlockRect(0);
    return t;
}
void GapsAxes(const float toSun[3], float U[3], float V[3]) {   // across the beams; never flatter than about 45 degrees: long streaks are no spots
    float l[3] = {toSun[0], std::max(toSun[1], 0.1f) + 0.55f, toSun[2]};
    float n = 1 / std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
    for (float& x : l) x *= n;
    U[0] = l[1]; U[1] = -l[0]; U[2] = 0;
    n = 1 / std::max(std::hypot(U[0], U[1]), 1e-4f);
    U[0] *= n; U[1] *= n;
    V[0] = l[1] * U[2] - l[2] * U[1]; V[1] = l[2] * U[0] - l[0] * U[2]; V[2] = l[0] * U[1] - l[1] * U[0];
}
float GapsSway(int axis) { const float t = WaterClock(); return (axis ? std::sin(t * 0.43f + 1) : std::sin(t * 0.31f)) * 6.8f / g_look.wide; }   // the crowns move a little
// the gaps' picture bound as sampler 2, and PS_Dapple's and PS_Sunlit's constants
bool Gaps(IDirect3DDevice9* d, const RelightParams& p) {
    static bool fail = false;
    if (fail) return false;
    if (!g_gaps) {
        GapsMake();
        g_gaps = GapsTexture(d, GapsPixels(g_gapsPic), kGaps);
        if (!g_gaps) { fail = true; return false; }
        LeavesMake();
    }
    const bool leaves = LeavesHere();
    if (!g_leaves && g_leavesReady == 2) {   // (on open ground too: under its trees)
        static bool off = false;
        if (!off) { g_leaves = GapsTexture(d, g_leavesPic, kLeaves); off = !g_leaves; }
    }
    const CamView& c = p.view;
    const float* ax[3] = {c.right, c.up, c.fwd};
    float w[2][3], k[4][4] = {}, sun[3];
    // back into the world from the view space of toSun
    for (int i = 0; i < 3; ++i) sun[i] = p.toSun[0] * ax[0][i] + p.toSun[1] * ax[1][i] + p.toSun[2] * ax[2][i];
    GapsAxes(sun, w[0], w[1]);
    for (int a = 0; a < 2; ++a) {
        for (int i = 0; i < 3; ++i) k[a][i] = (ax[i][0] * w[a][0] + ax[i][1] * w[a][1] + ax[i][2] * w[a][2]) / g_look.wide;
        const float at = (c.pos[0] * w[a][0] + c.pos[1] * w[a][1] + c.pos[2] * w[a][2]) / g_look.wide + GapsSway(a);
        k[a][3] = at - std::floor(at);
    }
    const float warm[3] = {1.0f, 0.92f, 0.72f};
    for (int i = 0; i < 3; ++i) k[2][i] = warm[i] * (0.55f + 0.45f * std::min(p.sun[i], 1.2f));
    k[2][3] = g_look.spots;
    std::memcpy(g_gapsSun, k[2], sizeof g_gapsSun);
    k[3][0] = g_look.beams; k[3][1] = 1300; k[3][2] = leaves ? 0.0f : 1.6f; k[3][3] = leaves ? 7500.0f : 12000.0f;
    d->SetPixelShaderConstantF(7, &k[0][0], 4);
    Sampler(d, 2, leaves && g_leaves ? g_leaves : g_gaps);
    d->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(2, D3DSAMP_MAXMIPLEVEL, 0);
    d->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    return true;
}
// the beams in the air
void Dapple(IDirect3DDevice9* d, const RelightParams& p) {
    static bool fail = false;
    if (fail || !Gaps(d, p)) return;
    if (!g_psDapple && FAILED(d->CreatePixelShader(kPsDapple, &g_psDapple))) { g_psDapple = nullptr; fail = true; return; }
    Sampler(d, 1, g_depth, false);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } b[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, TRUE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_ONE}, {D3DRS_DESTBLEND, D3DBLEND_ONE}, {D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD}, {D3DRS_SRCBLENDALPHA, D3DBLEND_DESTALPHA},
        {D3DRS_DESTBLENDALPHA, D3DBLEND_SRCALPHA}, {D3DRS_COLORWRITEENABLE, 0xF}};
    for (const auto& e : b) d->SetRenderState(e.s, e.v);
    Pass(d, g_lit.surf, g_lit.w, g_lit.h, g_psDapple);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}
// ---- shadows of the world and the pockets of light on it (PS_Sunlit), at full size onto the picture ----
bool g_riderLit = false, g_smallNow = false;   // the riders have had the light place by place; g_small is this picture, before our own shadows
void Sunlit(IDirect3DDevice9* d, const RelightParams& p, const Rt& pic, const SunMaps* maps) {
    const UINT sw = g_lit.w, sh = g_lit.h;
    static bool fail = false;
    const bool spots = g_look.level && !p.onlyTracks && g_look.spots > 0 && !TestOff(kOffPockets);
    if (fail || (!maps && !spots)) return;
    if ((!g_psSunlit && FAILED(d->CreatePixelShader(kPsSunlit, &g_psSunlit))) || (!g_psSunFirst && FAILED(d->CreatePixelShader(kPsSunFirst, &g_psSunFirst))) || (!g_psSunEdge && FAILED(d->CreatePixelShader(kPsSunEdge, &g_psSunEdge))) || (!g_psSunlitAll && FAILED(d->CreatePixelShader(kPsSunlitAll, &g_psSunlitAll)))) { fail = true; return; }
    if (!g_sunFirst[0].Make(d, sw, sh, D3DFMT_A8R8G8B8) || !g_sunFirst[1].Make(d, sw, sh, D3DFMT_A8R8G8B8) || !g_small.Make(d, sw, sh, pic.fmt) || FAILED(d->StretchRect(pic.surf, nullptr, g_small.surf, nullptr, D3DTEXF_LINEAR))) return;
    g_smallNow = true;
    if (!Gaps(d, p)) return;
    float sun[4] = {};
    if (spots) std::memcpy(sun, g_gapsSun, sizeof sun);
    else d->SetPixelShaderConstantF(9, sun, 1);
    const bool wood = spots && LeavesHere();   // edges nearly everywhere: worked out for every pixel; elsewhere only round the edges
    float k[13][4] = {};
    if (maps) {
        const CamView& c = p.view;
        const float* ax[3] = {c.right, c.up, c.fwd};
        for (int w = 0; w < 2; ++w) for (int r = 0; r < 3; ++r) {
            const float* m = maps->rows[w][r];
            float* o = k[w * 3 + r];
            for (int i = 0; i < 3; ++i) o[i] = m[0] * ax[i][0] + m[1] * ax[i][1] + m[2] * ax[i][2];
            o[3] = m[0] * c.pos[0] + m[1] * c.pos[1] + m[2] * c.pos[2] + m[3];
        }
        const float left[4] = {0.40f, 0.45f, 0.54f, p.shade * maps->k}, how[4] = {2.6f / maps->size, 1.5f / maps->size, 11800, p.lite && !PhotoActive() ? 0.0f : 1.0f}, bias[4] = {3.2f / maps->depth, 16.0f / maps->depth, 0, 0};
        std::memcpy(k[6], left, 16); std::memcpy(k[7], how, 16); std::memcpy(k[8], bias, 16);
        for (int w = 0; w < 2; ++w) Sampler(d, 3 + w, maps->map[w]);
    }
    k[8][2] = 1.0f / sw; k[8][3] = 1.0f / sh;
    if (g_leaves && !wood && g_look.wide > 0 && !TestOff(kOffTrees)) {   // (woods have their pockets of light everywhere)
        k[9][0] = std::max(1.0f, std::round(g_look.wide / 1300)); k[9][1] = 0.76f;
        Sampler(d, 6, g_leaves);
        d->SetSamplerState(6, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(6, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(6, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    }
    if (float v[3] = {}; !PhotoActive() && CameraRiderVelocity(v)) {   // as fast as he goes the leaves' light runs together on him: else it flickered
        const float way = std::hypot(std::hypot(v[0], v[1]), v[2]) / 60 / 1.7f;
        k[9][2] = std::clamp(std::log2(std::max(way * 0.5f, 1.0f)), 0.0f, 2.6f);
    }
    k[9][3] = wood && g_leaves && maps ? 0.85f : 0.0f;
    k[10][0] = p.riderShade; k[10][1] = spots ? g_look.spots * (LeavesHere() ? 0.95f : 0.5f) : 0.0f; k[10][2] = 2.0f / pic.w; k[10][3] = 2.0f / pic.h;
    for (int i = 0; i < 3; ++i) { k[11][i] = (k[6][i] - 1) * k[6][3] * 0.5f; k[12][i] = (sun[i] + 0.5f) * sun[3]; }   // SunGain's
    d->SetPixelShaderConstantF(11, &k[0][0], 13);
    Sampler(d, 0, g_small.tex);
    Sampler(d, 1, g_depth, false);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    if (!wood) {
        Pass(d, g_sunFirst[0].surf, sw, sh, g_psSunFirst);
        Sampler(d, 5, g_sunFirst[0].tex, false);
        Pass(d, g_sunFirst[1].surf, sw, sh, g_psSunEdge);
        Sampler(d, 5, g_sunFirst[1].tex);
    }
    const struct { D3DRENDERSTATETYPE s; DWORD v; } b[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR}, {D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR}, {D3DRS_COLORWRITEENABLE, 0x7}};
    for (const auto& e : b) d->SetRenderState(e.s, e.v);
    IDirect3DSurface9* ds = RiderStencil(d);   // the riders are lit by themselves
    Pass(d, pic.surf, pic.w, pic.h, wood ? g_psSunlitAll : g_psSunlit);
    static bool noRider = false;
    if (ds && !noRider && !TestOff(kOffRider)) {
        if (!g_psSunRider && FAILED(d->CreatePixelShader(kPsSunRider, &g_psSunRider))) { g_psSunRider = nullptr; noRider = true; }
        else {
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
            Pass(d, pic.surf, pic.w, pic.h, g_psSunRider);
            g_riderLit = true;
        }
    }
    RiderStencilEnd(d, ds);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    for (DWORD s = 2; s < 7; ++s) d->SetTexture(s, nullptr);
    Sampler(d, 0, pic.tex);
}
// ---- floodlights (PS_Arena) ----
constexpr float kLampX = 1500, kLampZ = 1150;   // inches from one to the next; every other row half a step on
void Arena(IDirect3DDevice9* d, const RelightParams& p, IDirect3DTexture9* src, UINT W, UINT H) {
    static bool fail = false;
    if (fail) return;
    if ((!g_psArena && FAILED(d->CreatePixelShader(kPsArena, &g_psArena))) || (!g_psLampMask && FAILED(d->CreatePixelShader(kPsLampMask, &g_psLampMask))) ||
        (!g_psGlowAdd && FAILED(d->CreatePixelShader(kPsGlowAdd, &g_psGlowAdd)))) { fail = true; return; }
    const CamView& c = p.view;
    const auto part = [](float v, float wide) { return v - std::floor(v / wide) * wide; };
    const float k[5][4] = {{g_look.lamp[0], g_look.lamp[1], g_look.lamp[2], g_look.arena}, {c.pos[1] - p.floor, 1 / kLampX, 1 / kLampZ, 0.20f * g_look.beam},
                           {c.right[0], c.right[1], c.right[2], part(c.pos[0], kLampX)}, {c.up[0], c.up[1], c.up[2], p.lite ? 5.0f : 8.0f}, {c.fwd[0], c.fwd[1], c.fwd[2], part(c.pos[2], kLampZ * 2)}};
    d->SetPixelShaderConstantF(16, &k[0][0], 5);
    g_beams = g_look.beam > 0;
    Sampler(d, 0, src);
    Sampler(d, 1, g_depth, false);
    // the lamps' own glow: what is bright high up over the floor, softened, more of it downwards
    const UINT w = std::max(1u, W / 6), h = std::max(1u, H / 6);
    const bool glow = !p.rays.on && g_rayA.Make(d, w, h, D3DFMT_A8R8G8B8) && g_rayB.Make(d, w, h, D3DFMT_A8R8G8B8);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } b[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, TRUE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_ONE}, {D3DRS_DESTBLEND, D3DBLEND_ONE}, {D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD}, {D3DRS_SRCBLENDALPHA, D3DBLEND_DESTALPHA},
        {D3DRS_DESTBLENDALPHA, D3DBLEND_SRCALPHA}, {D3DRS_COLORWRITEENABLE, 0xF}};
    for (const auto& e : b) d->SetRenderState(e.s, e.v);
    Pass(d, g_lit.surf, g_lit.w, g_lit.h, g_psArena);
    if (glow) {
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        Pass(d, g_rayA.surf, w, h, g_psLampMask);
        float c0[4];
        d->GetPixelShaderConstantF(0, c0, 1);
        const float wide[3] = {1.6f, 3.4f, 8.0f};   // close round it, and a wide faint one that fills the hall
        for (int i = 0; i < 3; ++i) {
            const float r = wide[i], a[4] = {r / w, 0, 0, 0}, b[4] = {0, r * 1.5f / h, 0, 0};
            Sampler(d, 0, g_rayA.tex);
            d->SetPixelShaderConstantF(0, a, 1);
            Pass(d, g_rayB.surf, w, h, g_psBlur);
            Sampler(d, 0, g_rayB.tex);
            d->SetPixelShaderConstantF(0, b, 1);
            Pass(d, g_rayA.surf, w, h, g_psBlur);
            if (!i) continue;
            const float much[4] = {i == 1 ? 0.85f : 0.60f, 0, 0, 0};
            d->SetPixelShaderConstantF(21, much, 1);
            Sampler(d, 0, g_rayA.tex);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
            Pass(d, g_lit.surf, g_lit.w, g_lit.h, g_psGlowAdd);
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        }
        d->SetPixelShaderConstantF(0, c0, 1);
    }
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    Sampler(d, 0, src);
}
// ---- the lamps: a glow, a star, and the lens' discs and ring for the brightest (PS_Lamp) ----
void LampFlares(IDirect3DDevice9* d, const RelightParams& p, float aspect) {
    static bool fail = false;
    if (fail || g_look.arena <= 0) return;   // by day they are off, and their meshes needn't be read
    const std::vector<Lamp>& all = LampsHere();
    if (all.empty()) return;
    if ((!g_vsLamp && FAILED(d->CreateVertexShader(kVsLamp, &g_vsLamp))) || (!g_psLamp && FAILED(d->CreatePixelShader(kPsLamp, &g_psLamp)))) { fail = true; return; }
    struct Seen { float x, y, z, r, b; const Lamp* l; };
    static std::vector<Seen> in;
    in.clear();
    const CamView& c = p.view;
    const float tanY = p.tanX / aspect;
    for (const Lamp& l : all) {
        const float v[3] = {l.at[0] - c.pos[0], l.at[1] - c.pos[1], l.at[2] - c.pos[2]}, z = v[0] * c.fwd[0] + v[1] * c.fwd[1] + v[2] * c.fwd[2];
        if (z < 150) continue;
        const float x = (v[0] * c.right[0] + v[1] * c.right[1] + v[2] * c.right[2]) / (z * p.tanX), y = (v[0] * c.up[0] + v[1] * c.up[1] + v[2] * c.up[2]) / (z * tanY);
        if (std::fabs(x) > 1.02f || std::fabs(y) > 1.02f) continue;   // its own place out of the picture: nothing to tell by whether it is hidden
        const float edge = std::min({(1.02f - std::fabs(x)) * 12, (1.02f - std::fabs(y)) * 12, (z - 150) / 250, 1.0f}), r = l.size / (z * tanY);
        in.push_back({x, y, z, r, edge * std::clamp(r * 14, 0.15f, 1.0f), &l});
    }
    std::sort(in.begin(), in.end(), [](const Seen& a, const Seen& b) { return a.r > b.r; });
    struct V { float x, y, z, u, v, kind, none, cu, cv, cz, r, g, b; };
    static std::vector<V> out;
    out.clear();
    int taken = 0;
    const size_t most = p.lite ? 16 : 28;
    // which of them shine, and which show in the lens, comes and goes over a quarter of a second
    static std::vector<float> star, ghost;
    static std::vector<uint8_t> wantStar, wantGhost;
    static DWORD at = 0;
    const DWORD now = GetTickCount();
    const float step = std::min((now - at) / 1000.0f, 0.1f) * 4;
    at = now;
    if (star.size() != all.size()) { star.assign(all.size(), 0.0f); ghost.assign(all.size(), 0.0f); }
    wantStar.assign(all.size(), 0); wantGhost.assign(all.size(), 0);
    static std::vector<Seen> kept;
    kept.clear();
    for (const Seen& s : in) {   // a bank of lamps: one star for those that stand together (one that shines already keeps on a little longer)
        const size_t me = s.l - all.data();
        const float room = star[me] > 0.5f ? 0.8f : 1.0f;
        bool near_ = false;
        for (const Seen& k : kept) near_ = near_ || (std::fabs(k.x - s.x) < 0.030f * room && std::fabs(k.y - s.y) < 0.045f * room);
        if (near_) continue;
        kept.push_back(s);
        wantStar[me] = 1; wantGhost[me] = taken++ < 4;
        if (kept.size() >= most) break;
    }
    float sum = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        star[i] = std::clamp(star[i] + (wantStar[i] ? step : -step), 0.0f, 1.0f);
        ghost[i] = std::clamp(ghost[i] + (wantGhost[i] ? step : -step), 0.0f, 1.0f);
        sum += star[i];
    }
    const float crowd = 1.0f / std::sqrt(std::max(1.0f, sum / 6.0f));   // many at once: each a little less
    const auto quad = [&](const Seen& s, float x, float y, float half, float kind, const float rgb[3]) {
        const float w = half / aspect, cu = s.x * 0.5f + 0.5f, cvv = 0.5f - s.y * 0.5f, near_ = s.z - std::max(s.l->size * 1.5f, 90.0f);
        const float q[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
        for (int i : {0, 1, 2, 2, 1, 3}) out.push_back({x + q[i][0] * w, y + q[i][1] * half, 0, q[i][0], q[i][1], kind, 0, cu, cvv, near_, rgb[0], rgb[1], rgb[2]});
    };
    for (const Seen& s : in) {
        const size_t me = s.l - all.data();
        if (star[me] < 0.01f) continue;
        float rgb[3];
        for (int i = 0; i < 3; ++i) rgb[i] = (0.35f + 0.65f * s.l->rgb[i]) * (g_look.arena > 0 ? 0.5f + 0.5f * g_look.lamp[i] : 1.0f) * s.b * star[me] * crowd * 0.55f;
        quad(s, s.x, s.y, std::clamp(s.r * 3.2f, 0.10f, 0.55f), 0, rgb);
        if (ghost[me] < 0.01f) continue;
        static const struct { float at, size, b, tint[3], kind; } kGhost[] = {{0.42f, 0.045f, 0.16f, {1, 0.9f, 0.7f}, 1}, {0.66f, 0.10f, 0.08f, {0.75f, 1, 0.85f}, 1},
            {1.28f, 0.17f, 0.07f, {0.75f, 0.85f, 1}, 1}, {1.55f, 0.065f, 0.15f, {1, 0.8f, 0.65f}, 1}, {1.95f, 0.42f, 0.07f, {1, 1, 1}, 2}};
        for (const auto& g : kGhost) {
            float t[3];
            for (int i = 0; i < 3; ++i) t[i] = rgb[i] * g.b * g.tint[i] * 1.4f * ghost[me];
            quad(s, s.x * (1 - g.at), s.y * (1 - g.at), g.size, g.kind, t);
        }
    }
    if (g_test.on) { static DWORD at = 0; if (GetTickCount() - at > 3000) { at = GetTickCount(); Log("lamp test: %d ahead, %d drawn", (int)in.size(), (int)kept.size()); } }
    if (out.empty()) return;
    d->SetRenderTarget(0, g_lit.surf);
    Sampler(d, 1, g_depth, false);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } b[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_ONE}, {D3DRS_DESTBLEND, D3DBLEND_ONE}, {D3DRS_COLORWRITEENABLE, 0x7}};
    for (const auto& e : b) d->SetRenderState(e.s, e.v);
    d->SetFVF(D3DFVF_XYZ | D3DFVF_TEX3 | D3DFVF_TEXCOORDSIZE4(0) | D3DFVF_TEXCOORDSIZE3(1) | D3DFVF_TEXCOORDSIZE3(2));
    d->SetVertexShader(g_vsLamp);
    d->SetPixelShader(g_psLamp);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)out.size() / 3, out.data(), sizeof(V));
    d->SetVertexShader(g_vs);
    d->SetVertexDeclaration(g_decl);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
}
bool StateBlock(IDirect3DDevice9* d) {
    if (!d || !Shaders(d)) return false;
    if (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb)) { g_rideSb = nullptr; return false; }
    return true;
}
}  // namespace

float PhotoFxArena(const float at[3]) {   // as LampPool in photo.hlsl
    if (!g_look.level || g_look.arena <= 0 || TestOff(kOffArena)) return 0;
    const float z = at[2] / kLampZ, row = std::floor(z), x = at[0] / kLampX + 0.5f * (row - 2 * std::floor(row / 2)), u = (x - std::floor(x) - 0.5f) * 2, v = (z - row - 0.5f) * 2;
    const float a = 1 - u * u, b = 1 - v * v;
    return a * a * b * b * g_look.arena;
}
bool PhotoFxRiderLit() { return g_riderLit; }
float PhotoFxPocket(const float at[3], const float toSun[3]) {
    if (!g_look.level || g_look.spots <= 0) return 0;
    GapsMake();
    float w[2][3];
    GapsAxes(toSun, w[0], w[1]);
    int t[2];
    for (int a = 0; a < 2; ++a) {
        const float x = (at[0] * w[a][0] + (at[1] + 30) * w[a][1] + at[2] * w[a][2]) / g_look.wide + GapsSway(a);
        t[a] = (int)((x - std::floor(x)) * kGaps) & (kGaps - 1);
    }
    if (LeavesHere() && g_leavesReady == 2)   // (he is as wide as several leaves)
        return std::clamp(g_leavesLow[t[1] * kLeavesLow / kGaps * kLeavesLow + t[0] * kLeavesLow / kGaps] * 1.5f - 0.1f, 0.0f, 1.0f) * std::min(g_look.spots, 1.0f);
    return g_gapsPic[t[1] * kGaps + t[0]] * std::min(g_look.spots, 1.0f);
}

int PhotoFxSunProbe(IDirect3DDevice9* d, const float (*uv)[2], int w, int h, uint32_t* out, int which) {
    Rt& g_probe = g_probes[which].rt;
    IDirect3DSurface9*& g_probeSys = g_probes[which].sys;
    int& g_probeAge = g_probes[which].age;
    if (!uv) {
        if (g_probeAge < 0) return 0;
        if (++g_probeAge < 3 || !g_probeSys || !g_probe.surf) return 1;
        // Never wait for the graphics card here: a frame stood still for up to 48 ms (user 2026-12-27: "i am having dips"). Asked again
        // next frame until the copy, on its way since the drawing, is there.
        D3DLOCKED_RECT lr;
        const HRESULT hr = g_probeSys->LockRect(&lr, nullptr, D3DLOCK_READONLY | D3DLOCK_DONOTWAIT);
        if (hr == D3DERR_WASSTILLDRAWING && g_probeAge < 600) return 1;
        g_probeAge = -1;
        if (FAILED(hr)) return 0;
        for (int y = 0; y < h; ++y) std::memcpy(out + y * w, (const uint8_t*)lr.pBits + y * lr.Pitch, w * 4u);
        g_probeSys->UnlockRect();
        return 2;
    }
    IDirect3DTexture9* src = g_rideGameRt ? g_rideScene.tex : g_scene.tex;   // PhotoFxRelight's copy, just made
    if (!src || !g_depth || !StateBlock(d) || !g_probe.Make(d, w, h, D3DFMT_A8R8G8B8)) return 0;
    if (!g_probeSys && FAILED(d->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &g_probeSys, nullptr))) { g_probeSys = nullptr; return 0; }
    struct V { float x, y, z, u, v; };
    static std::vector<V> v;
    v.clear();
    for (int i = 0; i < w * h; ++i) {
        const float x0 = -1 + 2.0f * (i % w) / w, x1 = x0 + 2.0f / w, y0 = 1 - 2.0f * (i / w) / h, y1 = y0 - 2.0f / h, a = uv[i][0], b = uv[i][1];
        const V q[4] = {{x0, y0, 0, a, b}, {x1, y0, 0, a, b}, {x0, y1, 0, a, b}, {x1, y1, 0, a, b}};
        for (int k : {0, 1, 2, 2, 1, 3}) v.push_back(q[k]);
    }
    IDirect3DSurface9* rt = nullptr;
    D3DVIEWPORT9 vp{};
    d->GetRenderTarget(0, &rt);
    d->GetViewport(&vp);
    SbCapture(g_rideSb);
    BaseStates(d);
    Sampler(d, 0, src);
    Sampler(d, 1, g_depth, false);
    d->SetRenderTarget(0, g_probe.surf);
    const float hp[4] = {-1.0f / w, 1.0f / h, 0, 0};
    d->SetVertexShaderConstantF(0, hp, 1);
    if (which == kProbeDepth) {
        if (!g_psDepthProbe && FAILED(d->CreatePixelShader(kPsDepthProbe, &g_psDepthProbe))) g_psDepthProbe = nullptr;
        float nz = 1, fz = 10000;
        CameraClip(nz, fz);
        const float k[2][4] = {{0, 0, nz * fz, fz}, {0, 0, 0, fz - nz}};
        d->SetPixelShaderConstantF(0, &k[0][0], 2);
    }
    d->SetPixelShader(which == kProbeDepth ? g_psDepthProbe : g_psSunProbe);
    if (which == 1 && g_smallNow) {   // the lower half of the places: as they were before our own shadows and pockets
        d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)v.size() / 6, v.data(), sizeof(V));
        Sampler(d, 0, g_small.tex);
        d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)v.size() / 6, v.data() + v.size() / 2, sizeof(V));
    } else d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)v.size() / 3, v.data(), sizeof(V));
    SbApply(g_rideSb);
    if (rt) { d->SetRenderTarget(0, rt); rt->Release(); }
    d->SetViewport(&vp);
    if (FAILED(d->GetRenderTargetData(g_probe.surf, g_probeSys))) return 0;   // queued behind the drawing, picked up later
    g_probeAge = 0;
    return 1;
}

bool PhotoFxRelight(IDirect3DDevice9* d, const RelightParams& p) {
    g_litUsed = g_riderLit = g_smallNow = false;
    if (!d || !g_depth || !Shaders(d) || (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        return false;
    }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return false;
    rt->Release();   // the device keeps it
    const bool ours = g_rideGameRt && rt == g_rideScene.surf;
    D3DSURFACE_DESC rd{}, zd{};
    rt->GetDesc(&rd);
    g_intzSurf->GetDesc(&zd);
    if (rd.Width != zd.Width || rd.Height != zd.Height || (g_rideGameRt && !ours)) return false;
    // About 360 rows whatever the size of the picture: half of 720p, a third of 1080p. Half of 1080p cost 2.25 times as much for the same look
    // (user 2026-12-27: a race's start at 1080p ran at 41 fps, the card 16 ms a frame).
    const UINT div = std::max(2u, (rd.Height + 180) / 360), hw = std::max(1u, rd.Width / div), hh = std::max(1u, rd.Height / div);
    if (!g_lit.Make(d, hw, hh, LightFormat(d)) || (!ours && !CopyTarget(d, rt, rd, g_scene))) return false;
    SunMaps maps;
    if (!p.onlyTracks) SunMapSeen();
    const bool shade = p.shade > 0.01f && !p.onlyTracks && !TestOff(kOffShade) && SunMapDraw(d, p.view, p.shadeDir, maps);
    D3DVIEWPORT9 vp{};
    d->GetViewport(&vp);
    SbCapture(g_rideSb);
    BaseStates(d);
    Sampler(d, 0, ours ? g_rideScene.tex : g_scene.tex);   // linear: each half-size pixel is the average of its four
    Sampler(d, 1, g_depth, false);
    const float aspect = std::max(vp.Height ? (float)vp.Width / vp.Height : 16.0f / 9.0f, 0.1f), tanY = p.tanX / aspect;
    // the horizon, at the picture's side where it is highest, and a little more for ground that rises: above it nothing to do
    float top = 0;
    if (p.up[1] > 0.3f) top = std::clamp(0.5f + 0.5f * (p.up[2] - std::fabs(p.up[0]) * p.tanX) / (p.up[1] * tanY) - 0.10f, 0.0f, 1.0f);
    const LONG cut = std::min((LONG)(top * hh), (LONG)hh);
    const bool plain = p.plain && (g_psRelightAo || SUCCEEDED(d->CreatePixelShader(kPsRelightAo, &g_psRelightAo)));
    g_relief = !plain && p.relief > 0 && g_shift.Make(d, hw, hh, D3DFMT_A8R8G8B8);
    float ao = p.ao;
    if (ao > 0) {
        if (!g_psAo && FAILED(d->CreatePixelShader(kPsAo, &g_psAo))) g_psAo = nullptr;
        if (!g_psAoBlur && FAILED(d->CreatePixelShader(kPsAoBlur, &g_psAoBlur))) g_psAoBlur = nullptr;
        if (!g_psAoDepth && FAILED(d->CreatePixelShader(kPsAoDepth, &g_psAoDepth))) g_psAoDepth = nullptr;
        if (!g_psAo || !g_psAoBlur || !g_psAoDepth || !g_aoZ.Make(d, hw, hh, D3DFMT_R32F) || !g_ao[0].Make(d, hw, hh, D3DFMT_G16R16F) || !g_ao[1].Make(d, hw, hh, D3DFMT_G16R16F)) ao = 0;
    }
    const float c[7][4] = {{p.tanX, tanY, p.nearZ * p.farZ, p.farZ}, {p.toSun[0], p.toSun[1], p.toSun[2], p.farZ - p.nearZ}, {p.sun[0], p.sun[1], p.sun[2], cut > 0 ? top : -1.0f},
                           {p.sky[0], p.sky[1], p.sky[2], p.relief}, {p.up[0], p.up[1], p.up[2], ao},
                           {div % 2 ? 0.0f : 0.5f / rd.Width, div % 2 ? 0.0f : 0.5f / rd.Height, 1.0f / hw, 1.0f / hh},
                           {(float)rd.Width, (float)rd.Height, div % 2 ? 0.5f / rd.Width : 0.0f, div % 2 ? 0.5f / rd.Height : 0.0f}};
    d->SetPixelShaderConstantF(0, &c[0][0], 7);
    Sunlit(d, p, ours ? g_rideScene : g_scene, shade ? &maps : nullptr);
    {   // the ruts are holes from here on
        const Rt& pic = ours ? g_rideScene : g_scene;
        RutsLight(d, pic.surf, g_intzSurf, pic.w, pic.h, p.view, p.toSun, p.shade);
    }
    if (ao > 0) {
        const UINT aw = g_ao[0].w, ah = g_ao[0].h;
        const float half[4] = {0, 0, 1.0f / aw, 1.0f / ah}, across[4] = {0, 0, 1.0f / aw, 0}, down[4] = {0, 0, 0, 1.0f / ah};
        Pass(d, g_aoZ.surf, aw, ah, g_psAoDepth);
        d->SetTexture(1, g_aoZ.tex);
        d->SetPixelShaderConstantF(5, half, 1);
        Pass(d, g_ao[0].surf, aw, ah, g_psAo);
        d->SetTexture(1, g_depth);
        Sampler(d, 0, g_ao[0].tex, false);
        d->SetPixelShaderConstantF(5, across, 1);
        Pass(d, g_ao[1].surf, aw, ah, g_psAoBlur);
        d->SetPixelShaderConstantF(5, down, 1);
        if (!plain) {   // (else the light's own pass does the second half)
            Sampler(d, 0, g_ao[1].tex, false);
            Pass(d, g_ao[0].surf, aw, ah, g_psAoBlur);
            d->SetPixelShaderConstantF(5, c[5], 1);
        }
        Sampler(d, 0, ours ? g_rideScene.tex : g_scene.tex);
        Sampler(d, 2, g_ao[plain ? 1 : 0].tex, !plain);
    }
    // the whole picture, not only below the horizon: houses and trees stand above it
    d->SetRenderTarget(0, g_lit.surf);
    if (g_relief) { d->SetRenderTarget(1, g_shift.surf); d->SetRenderState(D3DRS_COLORWRITEENABLE1, 0xF); }
    if (plain && ao <= 0) d->Clear(0, nullptr, D3DCLEAR_TARGET, 0x80000000, 1.0f, 0);
    else Pass(d, g_lit.surf, hw, hh, plain ? g_psRelightAo : g_psRelight);
    d->SetPixelShaderConstantF(5, c[5], 1);
    if (g_relief) d->SetRenderTarget(1, nullptr);
    if (p.water || p.tracks) OnGround(d, p, ours ? g_rideScene : g_scene, aspect);
    if (g_look.level && !p.onlyTracks && g_look.beams > 0 && !TestOff(kOffPockets)) Dapple(d, p);
    g_beams = false;
    if (g_look.level && !p.onlyTracks && g_look.arena > 0 && !TestOff(kOffArena)) Arena(d, p, ours ? g_rideScene.tex : g_scene.tex, rd.Width, rd.Height);
    if (g_look.level && !p.onlyTracks && (g_look.hazeMost > 0 || g_beams)) Haze(d, p.view);
    if (!p.onlyTracks && !TestOff(kOffArena)) LampFlares(d, p, aspect);
    if (p.rays.on) Rays(d, ours ? g_rideScene.tex : g_scene.tex, rd.Width, rd.Height, p.rays);
    g_litUsed = true;
    if (!ours) {   // photo mode: onto the picture now
        g_litUsed = false;
        Sampler(d, 0, g_scene.tex, false);
        Sampler(d, 1, nullptr);
        Sampler(d, 4, g_lit.tex);
        Sampler(d, 5, g_relief ? g_shift.tex : nullptr);
        const float br[4] = {1, 0, g_relief ? 2.0f : 1.0f, SoftFar(d, false, true) ? (float)g_lit.w : 0.0f}, fx[4] = {1.0f / rd.Width, 1.0f / rd.Height, 0, 0};
        if (g_relief) Sampler(d, 0, g_scene.tex);
        d->SetPixelShaderConstantF(23, fx, 1);
        PictureConstants(d, br, true, rd.Width, rd.Height);
        IDirect3DSurface9* ds = RiderStencil(d);
        Pass(d, rt, rd.Width, rd.Height, g_psRideKeep);
        if (ds && g_look.level) {   // the riders, in the track's mood only
            const float plain[4] = {1, 0, 0, 0};
            RiderMood(d);
            d->SetPixelShaderConstantF(26, plain, 1);
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
            Pass(d, rt, rd.Width, rd.Height, g_psRideKeep);
        }
        RiderStencilEnd(d, ds);
    }
    SbApply(g_rideSb);
    d->SetRenderTarget(0, rt);
    d->SetViewport(&vp);
    return true;
}

namespace {
void SpriteStates(IDirect3DDevice9* d, bool z, bool add, IDirect3DTexture9* tex) {
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } k[] = {{D3DRS_LIGHTING, FALSE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE},
        {D3DRS_ZENABLE, z}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_ZFUNC, D3DCMP_LESSEQUAL}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
        {D3DRS_ALPHABLENDENABLE, add}, {D3DRS_BLENDOP, D3DBLENDOP_ADD}, {D3DRS_SRCBLEND, D3DBLEND_ONE}, {D3DRS_DESTBLEND, D3DBLEND_ONE},
        {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_SPECULARENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, add ? 0x7u : 0u}};
    for (const auto& e : k) d->SetRenderState(e.s, e.v);
    Sampler(d, 0, tex);
    static const DWORD ts[][2] = {{D3DTSS_COLOROP, D3DTOP_MODULATE}, {D3DTSS_COLORARG1, D3DTA_TEXTURE}, {D3DTSS_COLORARG2, D3DTA_DIFFUSE}, {D3DTSS_ALPHAOP, D3DTOP_SELECTARG1},
        {D3DTSS_ALPHAARG1, D3DTA_DIFFUSE}, {D3DTSS_TEXCOORDINDEX, 0}, {D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE}};
    for (const auto& e : ts) d->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)e[0], e[1]);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}
}  // namespace

void PhotoFxLook(const PlaceLook* look) { g_look = look ? *look : PlaceLook{}; }

void PhotoFxSunCover(IDirect3DDevice9* d, float x, float y, float r) {
    if (!StateBlock(d)) return;
    SbCapture(g_rideSb);
    SpriteStates(d, true, false, nullptr);
    const FlareVertex q[4] = {{x - r, y - r, 0.999995f, 1, 0, 0, 0}, {x + r, y - r, 0.999995f, 1, 0, 0, 0}, {x - r, y + r, 0.999995f, 1, 0, 0, 0}, {x + r, y + r, 0.999995f, 1, 0, 0, 0}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(FlareVertex));
    SbApply(g_rideSb);
}

void PhotoFxFlareDraw(IDirect3DDevice9* d, const FlareVertex* v, int tris, IDirect3DTexture9* tex) {
    if (tris <= 0 || !StateBlock(d)) return;
    SbCapture(g_rideSb);
    SpriteStates(d, false, true, tex);
    const bool layer = PhotoFxParticlesBegin(d, true);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)tris, v, sizeof(FlareVertex));
    if (layer) PhotoFxParticlesEnd(d);
    SbApply(g_rideSb);
}

void PhotoFxDirtDraw(IDirect3DDevice9* d, const DirtVertex* v, int tris, IDirect3DTexture9* tex, const D3DMATRIX& view, const D3DMATRIX& proj) {
    if (!d || tris <= 0 || !Shaders(d) || (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        return;
    }
    SbCapture(g_rideSb);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    D3DMATRIX id{};
    id._11 = id._22 = id._33 = id._44 = 1;
    d->SetTransform(D3DTS_WORLD, &id);
    d->SetTransform(D3DTS_VIEW, &view);
    d->SetTransform(D3DTS_PROJECTION, &proj);
    static const struct { D3DRENDERSTATETYPE s; DWORD v; } k[] = {{D3DRS_LIGHTING, FALSE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE},
        {D3DRS_ZENABLE, TRUE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_ZFUNC, D3DCMP_LESSEQUAL}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
        {D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD}, {D3DRS_SRCBLEND, D3DBLEND_SRCALPHA}, {D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA},
        {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_SPECULARENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0x7}};
    for (const auto& e : k) d->SetRenderState(e.s, e.v);
    Sampler(d, 0, tex);
    static const DWORD ts[][2] = {{D3DTSS_COLOROP, D3DTOP_MODULATE}, {D3DTSS_COLORARG1, D3DTA_TEXTURE}, {D3DTSS_COLORARG2, D3DTA_DIFFUSE}, {D3DTSS_ALPHAOP, D3DTOP_MODULATE},
        {D3DTSS_ALPHAARG1, D3DTA_TEXTURE}, {D3DTSS_ALPHAARG2, D3DTA_DIFFUSE}, {D3DTSS_TEXCOORDINDEX, 0}, {D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE}};
    for (const auto& e : ts) d->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)e[0], e[1]);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    const bool layer = PhotoFxParticlesBegin(d, false);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)tris, v, sizeof(DirtVertex));
    if (layer) PhotoFxParticlesEnd(d);
    SbApply(g_rideSb);
}

bool PhotoFxExpose(IDirect3DDevice9* d, float factor, float punch) {
    if (!d || g_rideGameRt || !Shaders(d) ||
        (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        return false;
    }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    const bool ok = CopyTarget(d, rt, rd, g_scene);
    if (ok) {
        D3DVIEWPORT9 vp{};
        d->GetViewport(&vp);
        SbCapture(g_rideSb);
        BaseStates(d);
        Sampler(d, 0, g_scene.tex);
        Sampler(d, 1, nullptr);
        const float br[4] = {factor, 0, 0, 0};
        g_punch = punch;
        PictureConstants(d, br, false, rd.Width, rd.Height);
        g_punch = 0;
        Pass(d, rt, rd.Width, rd.Height, g_psRideKeep);
        SbApply(g_rideSb);
        d->SetRenderTarget(0, rt);
        d->SetViewport(&vp);
    }
    rt->Release();
    return ok;
}

void PhotoFxVignetteWant(float sides, float top) { g_vigSides = sides; g_vigTop = top; g_vigDone = false; }
bool PhotoFxVignetteDone() { return g_vigDone; }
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
    SbCapture(g_rideSb);
    BaseStates(d);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);   // picture x factor
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    const float reach = 0.5f;
    const float v[4] = {sides, top, (float)rd.Width / rd.Height, reach};
    d->SetPixelShaderConstantF(0, v, 1);
    const D3DVIEWPORT9 whole{0, 0, rd.Width, rd.Height, 0.0f, 1.0f};
    d->SetViewport(&whole);
    // the top shade only: the lower part of the picture isn't drawn at all
    const RECT part{0, 0, (LONG)rd.Width, sides <= 0 ? std::min((LONG)std::ceil(rd.Height * reach), (LONG)rd.Height) : (LONG)rd.Height};
    PassPart(d, rd.Width, rd.Height, part, g_psVignette);
    SbApply(g_rideSb);
    d->SetRenderTarget(0, rt);
    rt->Release();
}

void PhotoFxLens(IDirect3DDevice9* d, float fringe, const float* specks, int n) {
    if (!d || (fringe <= 0 && n <= 0) || g_rideGameRt || !Shaders(d) || (!g_rideSb && (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_rideSb)) || !g_rideSb))) {
        if (!g_rideSb) g_rideSb = nullptr;
        return;
    }
    static IDirect3DDevice9* failed = nullptr;
    if (failed == d) return;
    if (!g_psLens && FAILED(d->CreatePixelShader(kPsLens, &g_psLens))) { g_psLens = nullptr; failed = d; return; }
    if (!g_psSpeck && FAILED(d->CreatePixelShader(kPsSpeck, &g_psSpeck))) { g_psSpeck = nullptr; failed = d; return; }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    const LONG W = (LONG)rd.Width, H = (LONG)rd.Height;
    const float c0[4] = {fringe, (float)W / H, 0, 0};
    const bool copied = fringe > 0 && CopyTarget(d, rt, rd, g_scene);
    SbCapture(g_rideSb);
    BaseStates(d);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    d->SetPixelShaderConstantF(0, c0, 1);
    const auto part = [&](RECT r, IDirect3DPixelShader9* ps) {
        r = {std::max(r.left, 0L), std::max(r.top, 0L), std::min(r.right, W), std::min(r.bottom, H)};
        if (r.left >= r.right || r.top >= r.bottom) return;
        PassPart(d, rd.Width, rd.Height, r, ps);
    };
    d->SetRenderTarget(0, rt);
    const D3DVIEWPORT9 vp{0, 0, rd.Width, rd.Height, 0.0f, 1.0f};
    d->SetViewport(&vp);
    if (copied) {   // in the middle it is less than half a pixel: only round it
        Sampler(d, 0, g_scene.tex);
        const LONG l = W * 24 / 100, r = W - l, o = H * 27 / 100, u = H - o;
        part({0, 0, W, o}, g_psLens);
        part({0, u, W, H}, g_psLens);
        part({0, o, l, u}, g_psLens);
        part({r, o, W, u}, g_psLens);
    }
    if (n > 0) {
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        for (int i = 0; i < n; ++i) {
            const float* k = specks + i * 4;
            const LONG x = (LONG)(k[0] * W), y = (LONG)(k[1] * H), h = (LONG)(k[2] * H * 1.7f) + 1;
            d->SetPixelShaderConstantF(1, k, 1);
            part({x - h, y - h, x + h, y + h}, g_psSpeck);
        }
    }
    SbApply(g_rideSb);
    d->SetRenderTarget(0, rt);
    rt->Release();
}

// Each drop is a small lens: the picture upside down and small in it, darker towards its rim.
void PhotoFxRain(IDirect3DDevice9* d, const RainDrop* drops, int n) {
    static IDirect3DDevice9* failed = nullptr;
    if (n <= 0 || failed == d || g_rideGameRt || !StateBlock(d)) return;
    if ((!g_vsRain && FAILED(d->CreateVertexShader(kVsRain, &g_vsRain))) || (!g_psRain && FAILED(d->CreatePixelShader(kPsRain, &g_psRain)))) { failed = d; return; }
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(d->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    // (a drop shows a third of the picture on a few pixels: a small copy is all it needs)
    const bool ok = rd.MultiSampleType == D3DMULTISAMPLE_NONE && g_rainSrc.Make(d, std::max(rd.Width / 4, 1u), std::max(rd.Height / 4, 1u), rd.Format) && SUCCEEDED(d->StretchRect(rt, nullptr, g_rainSrc.surf, nullptr, D3DTEXF_LINEAR));
    if (!ok) { rt->Release(); return; }
    struct V { float p[3], q[4], c[4]; };
    static V v[256 * 6];
    const float aspect = (float)rd.Width / rd.Height;
    int k = 0;
    for (int i = 0; i < std::min(n, 256); ++i) {
        const RainDrop& o = drops[i];
        V e[4];
        for (int j = 0; j < 4; ++j) {
            const float a = j & 1 ? 1.08f : -1.08f, b = j & 2 ? 1.08f : -1.08f, l = a * o.r * o.longer, s = b * o.r;
            const float x = o.x + (o.dx * l - o.dy * s) / aspect, y = o.y + o.dy * l + o.dx * s;
            e[j] = {{x * 2 - 1, 1 - y * 2, 0}, {a, b, o.a, o.seed}, {x, y, o.dx, o.dy}};
            e[j].c[0] = o.x; e[j].c[1] = o.y; e[j].p[2] = std::min((o.longer - 1) * 0.6f, 1.0f);
        }
        for (int j : {0, 1, 2, 2, 1, 3}) v[k++] = e[j];
    }
    SbCapture(g_rideSb);
    BaseStates(d);
    d->SetRenderTarget(0, rt);
    const D3DVIEWPORT9 vp{0, 0, rd.Width, rd.Height, 0.0f, 1.0f};
    d->SetViewport(&vp);
    Sampler(d, 0, g_rainSrc.tex);
    const struct { D3DRENDERSTATETYPE s; DWORD v; } b[] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
        {D3DRS_SRCBLEND, D3DBLEND_SRCALPHA}, {D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA}, {D3DRS_COLORWRITEENABLE, 0x7}, {D3DRS_CULLMODE, D3DCULL_NONE}};
    for (const auto& e : b) d->SetRenderState(e.s, e.v);
    const float c0[4] = {aspect, 0, 0, 0};
    d->SetPixelShaderConstantF(0, c0, 1);
    d->SetFVF(D3DFVF_XYZ | D3DFVF_TEX2 | D3DFVF_TEXCOORDSIZE4(0) | D3DFVF_TEXCOORDSIZE4(1));
    d->SetVertexShader(g_vsRain);
    d->SetPixelShader(g_psRain);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)k / 3, v, sizeof(V));
    SbApply(g_rideSb);
    d->SetRenderTarget(0, rt);
    rt->Release();
    ProfMark(d, "rain on the camera");
}

bool PhotoFxSmoothEdges() {
    if (TestOff(kOffEdges)) return false;
    if (g_test.on && g_test.smoothEdges >= 0) return g_test.smoothEdges > 0;
    return g_cfg.smoothEdges;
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
        d->SetRenderState(D3DRS_STENCILMASK, 0x01);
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
        d->Clear(1, &cr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);   // (the whole of it instead: no quicker, measured 2026-12-29)
        d->SetRenderState(D3DRS_STENCILENABLE, TRUE);
        d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        Sampler(d, 0, src, false);
        const float c0[4] = {0, 0, 0, 0};   // PS_Logo at opacity 0: alpha 0
        d->SetPixelShaderConstantF(0, c0, 1);
        PassPart(d, W, H, box, g_psLogo);   // once, over all their boxes: a scissor rectangle for each didn't hold (see above), it was the whole screen up to 8 times
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    }
    const float rect[4] = {boxed ? (float)box.left / W : 2.0f, boxed ? (float)box.top / H : 2.0f,
                           boxed ? (float)box.right / W : -1.0f, boxed ? (float)box.bottom / H : -1.0f};
    d->SetPixelShaderConstantF(25, rect, 1);
    if (marks && marks[0]) marks[0]->Issue(D3DISSUE_END);
    // the soft copy: level 0 from the picture and the mask, then each level the average of the one above
    IDirect3DSurface9* lvl = nullptr;
    const bool marked = mask && velPs == g_psRideVel;   // riding, with the riders' own pixels marked
    const float taps[4] = {maxTaps, marked ? 0.0f : 1.0f, 1.0f / W, 1.0f / H};
    d->SetPixelShaderConstantF(24, taps, 1);
    Sampler(d, 0, src);   // (linear: PS_RideMip0 reads four pixels at once away from the riders)
    Sampler(d, 1, g_rideMask.tex);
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
    Sampler(d, 2, g_rideMask.tex, false);   // (only looked at inside c25's box)
    velSetup(vw, vh);
    if (marked) {
        // no ellipsoids round the riders as well (taps[1]; PanRider). In the air theirs has no cut at the ground, so just before a landing it kept
        // a patch of ground behind the wheel sharp. Photo mode keeps them: its live view has to match the saved photo, which has no other mask.
        const float none[4] = {0, -1e7f, 0, 1e6f};   // w: the distance without a depth buffer
        d->SetPixelShaderConstantF(2, none, 1);
    }
    d->SetPixelShaderConstantF(24, taps, 1);
    Pass(d, g_rideVel.surf, vw, vh, velPs);
    // riding: from one motion to the next over a few of these small pixels: a hard edge there showed as stairs beside trees at speed
    bool soft = velPs == g_psRideVel && !(g_test.on && g_test.hardVel) && g_rideVelSoft.Make(d, vw, vh, g_rideVelFmt);
    if (soft && !g_psVelSoft && FAILED(d->CreatePixelShader(kPsVelSoft, &g_psVelSoft))) { g_psVelSoft = nullptr; soft = false; }
    if (soft) {
        Sampler(d, 0, g_rideVel.tex);
        Pass(d, g_rideVelSoft.surf, vw, vh, g_psVelSoft);
    }
    // the light of Realistic Lighting along the same streaks
    IDirect3DTexture9* lit = g_litUsed ? g_lit.tex : nullptr;
    if (lit && !(g_test.on && g_test.hardVel) && (g_psLitStreak || SUCCEEDED(d->CreatePixelShader(kPsLitStreak, &g_psLitStreak))) &&
        g_litStreak[0].Make(d, g_lit.w, g_lit.h, g_lit.fmt) && g_litStreak[1].Make(d, g_lit.w, g_lit.h, g_lit.fmt)) {
        Sampler(d, 1, soft ? g_rideVelSoft.tex : g_rideVel.tex);
        for (int i = 0; i < 2; ++i) {
            const float k[4] = {i ? 0.125f : 1.0f, i ? 0.0625f : 0.0156f, (float)g_lit.w, (float)g_lit.h};   // (under 1/8 of a texel, then 1/4)
            Sampler(d, 0, lit);
            d->SetPixelShaderConstantF(0, k, 1);
            Pass(d, g_litStreak[i].surf, g_lit.w, g_lit.h, g_psLitStreak);
            lit = g_litStreak[i].tex;
        }
    }
    if (marks && marks[1]) marks[1]->Issue(D3DISSUE_END);
    if (ok) {
        // one full-size pass: the riders sharp (stencil), everything else along its streak
        Sampler(d, 0, src);   // linear: Smooth Edges samples between pixels (at their centres it's the same)
        Sampler(d, 1, soft ? g_rideVelSoft.tex : g_rideVel.tex);
        Sampler(d, 2, g_rideMip);
        d->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(2, D3DSAMP_MAXMIPLEVEL, 0);
        d->SetSamplerState(2, D3DSAMP_MIPMAPLODBIAS, 0);
        const float fx[4] = {1.0f / W, 1.0f / H, fxaa ? 1.0f : 0.0f, debug ? 1.0f : 0.0f}, br[4] = {bright, g_dustUsed ? 1.0f : 0.0f, LitLevel(), SoftFar(d, fxaa, g_litUsed) ? (float)g_lit.w : 0.0f};
        Sampler(d, 4, lit);
        Sampler(d, 5, g_litUsed && g_relief ? g_shift.tex : nullptr);
        g_litUsed = false;
        Sampler(d, 3, g_dustUsed ? g_dust.tex : nullptr);   // linear: the smear samples between pixels
        d->SetPixelShaderConstantF(23, fx, 1);
        const bool vig = g_picture && !PhotoActive();
        PictureConstants(d, br, !PhotoActive() && g_picture, W, H, vig);
        if (static bool fail = false; soft && div <= 4 && !fail && !PhotoActive() && !TestOld(kOldMarks) && LightFormat(d) == D3DFMT_A16B16G16R16F) {
            fail = (!g_psDustCover && FAILED(d->CreatePixelShader(kPsDustCover, &g_psDustCover))) || (!g_psVelMarks && FAILED(d->CreatePixelShader(kPsVelMarks, &g_psVelMarks))) ||
                   !g_dustCover.Make(d, vw, vh, D3DFMT_A8R8G8B8) || !g_rideMarks.Make(d, vw, vh, D3DFMT_A16B16G16R16F);
            if (!fail) {
                if (g_dustUsed) {
                    Sampler(d, 0, g_dust.tex);
                    Pass(d, g_dustCover.surf, vw, vh, g_psDustCover);
                }
                Sampler(d, 0, g_rideVelSoft.tex);
                Sampler(d, 1, g_dustUsed ? g_dustCover.tex : nullptr);
                Pass(d, g_rideMarks.surf, vw, vh, g_psVelMarks);
                Sampler(d, 0, src);
                Sampler(d, 1, g_rideMarks.tex);
            }
        }
        g_dustUsed = false;
        if (mask) {
            d->SetRenderState(D3DRS_STENCILENABLE, TRUE);
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL);
        }
        Pass(d, out, W, H, g_psRideComposite);
        SoftFar(d, false);
        if (mask) {
            const float plain[4] = {br[0], br[1], 0, 0};   // the riders without the ground's light
            RiderMood(d);
            d->SetPixelShaderConstantF(26, plain, 1);
            d->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
            Pass(d, out, W, H, fxaa ? g_psFxaa : g_psRideKeep);
            d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        }
        if (vig) g_vigDone = true;
        Sampler(d, 1, nullptr);
        Sampler(d, 2, nullptr);
        Sampler(d, 3, nullptr);
        Sampler(d, 4, nullptr);
        Sampler(d, 5, nullptr);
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
    g_picture = redirected;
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
        SbCapture(g_rideSb);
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
        SbApply(g_rideSb);
    }
    if (redirected) {
        // the game's target back (Apply put ours back as the current one); unblurred copy if a step failed
        d->SetRenderTarget(0, g_rideGameRt);
        d->SetViewport(&g_rideGameVp);
        if (!ok) {
            d->StretchRect(g_rideScene.surf, nullptr, g_rideGameRt, nullptr, D3DTEXF_NONE);
            DustFlatten(d, g_rideGameRt);
            if (g_bright != 1.0f) BrightnessBlend(d, g_bright);   // deferred, not drawn yet
        }
        g_bright = 1.0f;
        g_punch = 0;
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