// Original PS2 palettes: which colours are scaled, and that a change of texture alone sends them again.
#include "../src/ps2_palette.h"
#include "../src/ps2_palette_table.h"
#include "../src/config.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
Config g_cfg;
void Log(const char*, ...) {}
static float g_got[5][4];
static UINT g_count;
static HRESULT __stdcall Set(void*, UINT, const float* c, UINT n) { std::memcpy(g_got, c, n * 16); g_count = n; return D3D_OK; }
#define CHECK(x) do { if (!(x)) { std::printf("failed, line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
int main() {
    CHECK(std::is_sorted(std::begin(kPs2Palette16), std::end(kPs2Palette16)));
    CHECK(std::adjacent_find(std::begin(kPs2Palette16), std::end(kPs2Palette16)) == std::end(kPs2Palette16));
    void* table[128] = {};
    table[109] = (void*)&Set;
    void** object = table;
    auto* dev = (IDirect3DDevice9*)&object;
    uint32_t sixteen[8] = {kPs2Palette16[7]}, other[8] = {kPs2Palette16[7] + 1};
    CHECK(!std::binary_search(std::begin(kPs2Palette16), std::end(kPs2Palette16), other[0]));
    alignas(4) uint8_t mat[0x120] = {};
    auto tex = [&](int i, void* t) { std::memcpy(mat + 0x38 + i * 4, &t, 4); };
    *(uint32_t*)(mat + 0x10) = 2;
    tex(0, other); tex(1, sixteen); tex(2, sixteen);   // the third isn't used: two layers
    float c[5][4];
    for (auto& r : c) for (float& v : r) v = 0.5f;
    const float want = 0.5f * 248 / 255;
    g_cfg.lighting = Config::Lighting::PS2;
    CHECK(Ps2PaletteSubmit(mat, 0));   // same colours, but another kind of texture
    Ps2PaletteUpload(dev, 0, c[0], 5);
    CHECK(g_count == 5 && g_got[0][0] == 0.5f && g_got[2][0] == 0.5f && g_got[4][0] == 0.5f);
    for (int k = 0; k < 3; ++k) CHECK(std::fabs(g_got[1][k] - want) < 1e-6f);
    CHECK(g_got[1][3] == 0.5f);        // alpha: a fixed blend
    CHECK(!Ps2PaletteSubmit(mat, 0));  // nothing new
    CHECK(Ps2PaletteSubmit(mat, 1));
    for (auto l : {Config::Lighting::Classic, Config::Lighting::Better}) {
        g_cfg.lighting = Config::Lighting::PS2; Ps2PaletteSubmit(mat, 0); Ps2PaletteUpload(dev, 0, c[0], 2);
        g_cfg.lighting = l;
        CHECK(Ps2PaletteSubmit(mat, 0));   // the preset changed: the game's own colours again
        Ps2PaletteUpload(dev, 0, c[0], 2);
        CHECK(g_count == 2 && !std::memcmp(g_got, c, 32));
        CHECK(!Ps2PaletteSubmit(mat, 0));
    }
    g_cfg.lighting = Config::Lighting::PS2;
    tex(1, nullptr);
    CHECK(!Ps2PaletteSubmit(mat, 0));      // no texture
    *(uint32_t*)(mat + 0x10) = 9;          // never more than four
    tex(3, sixteen);
    CHECK(Ps2PaletteSubmit(mat, 0));
    std::puts("ps2 palette: ok");
}
