// Original PS2: the brightness of its 16-bit palettes.
// About half of the PS2's textures have a palette of 5 bits a channel, which the GS widens as v << 3: white is 248. The PC has the same pictures as
// DXT1, widened to v * 255 / 31. So those are 248/255 as bright on the PS2, and the ones with 32-bit palettes are the same on both.
// The game's world shaders multiply each texture by its material's colour (c0..c3, kept at 0x765860): the factor goes in there, on its way to the card.
#include "ps2_palette.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "config.h"
#include "log.h"
#include "ps2_palette_table.h"

namespace {

unsigned g_now = 0, g_sent = 0;   // which of the four textures have a 16-bit palette: the material set up last, the colours on the card

bool Matches(uintptr_t a, const char* b, size_t n) { return !std::memcmp((void*)a, b, n); }
void WriteCall(uintptr_t site, void* fn, size_t len) {
    uint8_t b[6] = {0xE8, 0, 0, 0, 0, 0x90};
    const int32_t rel = (int32_t)((uintptr_t)fn - (site + 5));
    std::memcpy(b + 1, &rel, 4);
    DWORD old;
    VirtualProtect((void*)site, len, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy((void*)site, b, len);
    VirtualProtect((void*)site, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, len);
}

// 0x5B2D0C, for mov al, [0x7658B0]: do the colours have to be sent? ebp: the material
__declspec(naked) void SubmitStub() {
    __asm {
        push ecx
        push edx
        mov eax, 0x7658B0
        movzx eax, byte ptr [eax]
        push eax
        push ebp
        call Ps2PaletteSubmit
        add esp, 8
        mov edx, 0x7658B0
        mov byte ptr [edx], al
        pop edx
        pop ecx
        ret
    }
}

}  // namespace

bool __cdecl Ps2PaletteSubmit(const uint8_t* material, unsigned dirty) {
    g_now = 0;
    if (g_cfg.lighting == Config::Lighting::PS2) {
        const unsigned layers = std::min(*(const uint32_t*)(material + 0x10), 4u);
        const uint32_t* const* textures = (const uint32_t* const*)(material + 0x38);   // each record starts with the checksum
        for (unsigned i = 0; i < layers; ++i)
            if (textures[i] && std::binary_search(std::begin(kPs2Palette16), std::end(kPs2Palette16), *textures[i])) g_now |= 1u << i;
    }
    return dirty || g_now != g_sent;   // the game compares colours only
}

HRESULT __stdcall Ps2PaletteUpload(IDirect3DDevice9* d, UINT first, const float* colours, UINT count) {
    g_sent = g_now;
    if (!g_now) return d->SetPixelShaderConstantF(first, colours, count);
    float c[5][4];
    count = std::min<UINT>(count, 5);
    std::memcpy(c, colours, count * sizeof c[0]);
    for (UINT i = 0; i < std::min<UINT>(count, 4); ++i) if (g_now >> i & 1) for (int k = 0; k < 3; ++k) c[i][k] *= 248.0f / 255.0f;
    return d->SetPixelShaderConstantF(first, c[0], count);
}

void InstallPs2Palette() {
    // both senders of the colours: push 0x765860, push ebx, push eax, call [edx+0x1B4]
    const char kSend[] = "\x68\x60\x58\x76\x00\x53\x50\xFF\x92\xB4\x01\x00\x00";
    if (!Matches(0x5B2D0C, "\xA0\xB0\x58\x76\x00", 5) || !Matches(0x5BB28D, kSend, 13) || !Matches(0x5BB300, kSend, 13)) {
        Log("PS2 palettes: unexpected bytes, left out");
        return;
    }
    WriteCall(0x5B2D0C, (void*)&SubmitStub, 5);
    WriteCall(0x5BB294, (void*)&Ps2PaletteUpload, 6);
    WriteCall(0x5BB307, (void*)&Ps2PaletteUpload, 6);
    Log("PS2 palettes: %zu textures known", std::size(kPs2Palette16));
}
