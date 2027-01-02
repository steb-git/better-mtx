// Original PS2: the game's dust, dirt and smoke as thin as the PS2 draws them (PS_GsSprite in photo.hlsl).
// 0x5A5F10 draws a system of sprites with plain texture stages: colour and alpha are texture * sprite * 2, the PS2's / 128 in full precision.
#include "ps2_particles.h"

#include <windows.h>
#include <d3d9.h>

#include <cstring>

#include "config.h"
#include "log.h"
#include "shaders/photo_shaders.h"

namespace {

constexpr uintptr_t kDraw = 0x5A5F10, kDrawSlot = 0x63531C, kNoShaderCall = 0x5A600F;
const auto SetGameShader = (void(__cdecl*)(IDirect3DPixelShader9*))0x5BB240;   // the game remembers what is set
IDirect3DPixelShader9* g_ps = nullptr;

IDirect3DPixelShader9* Shader(IDirect3DDevice9* d) {
    static IDirect3DDevice9* dev = nullptr;
    if (dev != d) {
        if (g_ps) g_ps->Release();
        g_ps = nullptr;
        dev = d;
        if (FAILED(d->CreatePixelShader(kPsGsSprite, &g_ps))) g_ps = nullptr;
        Log("PS2 particles: shader %s", g_ps ? "ready" : "not available");
    }
    return g_ps;
}

// instead of "no shader", just after the material has set its blend
void __cdecl ParticleShader(IDirect3DPixelShader9* none) {
    auto* d = *(IDirect3DDevice9**)0x79CC4C;
    IDirect3DPixelShader9* ps = none;
    if (d && g_cfg.lighting == Config::Lighting::PS2) {
        DWORD src = 0, dst = 0, op = 0;
        d->GetRenderState(D3DRS_SRCBLEND, &src);
        d->GetRenderState(D3DRS_DESTBLEND, &dst);
        d->GetRenderState(D3DRS_BLENDOP, &op);
        if (src == D3DBLEND_SRCALPHA && (dst == D3DBLEND_INVSRCALPHA || dst == D3DBLEND_ONE) && op == D3DBLENDOP_ADD) ps = Shader(d);
    }
    SetGameShader(ps);
}

void __fastcall DrawHook(void* self, void*) {
    ((void(__thiscall*)(void*))kDraw)(self);
    if (g_ps && *(IDirect3DPixelShader9**)0x76585C == g_ps) SetGameShader(nullptr);
}

void Write(uintptr_t at, const void* data, size_t n) {
    DWORD old;
    VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)at, data, n);
    VirtualProtect((void*)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, n);
}

}  // namespace

void InstallPs2Particles() {
    const int32_t was = (int32_t)(0x5BB240 - (kNoShaderCall + 5)), now = (int32_t)((uintptr_t)&ParticleShader - (kNoShaderCall + 5));
    if (*(uintptr_t*)kDrawSlot != kDraw || *(uint8_t*)kNoShaderCall != 0xE8 || std::memcmp((void*)(kNoShaderCall + 1), &was, 4)) {
        Log("PS2 particles: unexpected bytes, left out");
        return;
    }
    Write(kNoShaderCall + 1, &now, 4);
    const auto hook = (uintptr_t)&DrawHook;
    Write(kDrawSlot, &hook, 4);
}
