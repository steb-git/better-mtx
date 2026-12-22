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
#include <cstdint>
#include <cstring>

#include "config.h"
#include "log.h"
#include "test.h"
#include "shaders/photo_shaders.h"

namespace {

using DrawUp_t = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);

IDirect3DDevice9* g_dev = nullptr;
IDirect3DPixelShader9* g_ps = nullptr;
bool g_failed = false, g_logged = false;

int Level() {
    if (g_test.on && g_test.shadowAB) return (GetTickCount() / 1000) % 2 ? 2 : 0;
    if (g_test.on && g_test.softShadows >= 0) return std::clamp(g_test.softShadows, 0, 2);
    return std::clamp(g_cfg.softShadows, 0, 2);
}

HRESULT __stdcall ShadowDrawHook(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT count, const void* verts, UINT stride) {
    const DrawUp_t draw = (DrawUp_t)(*(void***)d)[83];
    const int level = Level();
    if (level <= 0 || g_failed) return draw(d, type, count, verts, stride);
    if (d != g_dev) {
        // first use, or a new device after a display change: the old shader went with the old device
        g_ps = nullptr;
        g_dev = d;
        if (FAILED(d->CreatePixelShader(kPsSoftShadow, &g_ps))) {
            g_ps = nullptr;
            g_failed = true;
            Log("soft shadows: no pixel shader 2.0 here, shadows left as they are");
            return draw(d, type, count, verts, stride);
        }
    }
    DWORD tf = 0xFFA0A0A0;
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
    const float c[8] = {((tf >> 16) & 0xFF) / 255.0f, ((tf >> 8) & 0xFF) / 255.0f, (tf & 0xFF) / 255.0f, 1.0f, r, r, 0, 0};
    d->SetPixelShader(g_ps);
    d->SetPixelShaderConstantF(0, c, 2);
    const HRESULT hr = draw(d, type, count, verts, stride);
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
