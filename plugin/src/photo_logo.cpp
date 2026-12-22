// Photo mode watermark pictures (user 2026-12-21: the MTX Mototrax logo or the Better MTX logo, small, in a corner).
//  * MTX Mototrax: the game's own main menu logo (data\images\TPPMXSPRITES\NewShell\MainMenu\MTXLogoZimg, read
//    from the player's game: game files are never shipped). An 8-bit paletted sprite in the Xbox swizzled layout
//    (tools\img_extract.py has the format), drawn at twice its size with a white outline like the Better MTX
//    logo's, so the two look alike (user 2026-12-21).
//  * Better MTX: plugin resource 101 (res\watermark_bettermtx.png), decoded with WIC.
#include "photo_logo.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "log.h"

namespace {

PhotoLogoImage g_img[2];
bool g_tried[2] = {};

struct Rgba { float r, g, b, a; };   // premultiplied while being worked on

std::vector<uint8_t> ReadFile(const std::wstring& path) {
    std::vector<uint8_t> out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        out.resize((size_t)size.QuadPart);
        DWORD got = 0;
        if (!::ReadFile(f, out.data(), (DWORD)out.size(), &got, nullptr) || got != out.size()) out.clear();
    }
    CloseHandle(f);
    return out;
}

// Index into swizzled (Morton / Z-order) data for (x, y) in a w x h power-of-two texture (img_extract.morton_table).
uint32_t Morton(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t o = 0, bit = 0;
    for (uint32_t sx = 1, sy = 1; sx < w || sy < h; sx <<= 1, sy <<= 1) {
        if (sx < w) { if (x & sx) o |= 1u << bit; ++bit; }
        if (sy < h) { if (y & sy) o |= 1u << bit; ++bit; }
    }
    return o;
}

// The game's sprite -> premultiplied pixels (top-down, the used part only, trimmed to what isn't transparent).
bool DecodeGameSprite(const std::vector<uint8_t>& b, std::vector<Rgba>& out, int& ow, int& oh) {
    if (b.size() < 0x20) return false;
    auto u32 = [&](size_t o) { return *(const uint32_t*)(b.data() + o); };
    auto u16 = [&](size_t o) { return *(const uint16_t*)(b.data() + o); };
    const uint32_t w = u32(8), h = u32(12), pal = u32(0x1C);
    const uint32_t uw = u16(0x18), uh = u16(0x1A);
    if (!w || !h || w > 4096 || h > 4096 || (w & (w - 1)) || (h & (h - 1))) return false;
    if (pal != 1024 || b.size() < 0x20 + pal + (size_t)w * h || !uw || !uh || uw > w || uh > h) return false;
    const uint8_t* palette = b.data() + 0x20;
    const uint8_t* idx = b.data() + 0x20 + pal;
    int maxA = 0;
    for (int i = 0; i < 256; ++i) maxA = std::max(maxA, (int)palette[i * 4 + 3]);
    const float aK = maxA > 0 && maxA <= 128 ? 1.0f / 128.0f : 1.0f / 255.0f;   // Xbox-style alpha (0x80 = opaque)
    std::vector<Rgba> full((size_t)uw * uh);
    for (uint32_t y = 0; y < uh; ++y)
        for (uint32_t x = 0; x < uw; ++x) {
            const uint32_t sy = h - 1 - y;   // stored bottom-up
            const uint8_t* c = palette + idx[Morton(x, sy, w, h)] * 4;   // B G R A
            const float a = std::min(1.0f, c[3] * aK);
            full[(size_t)y * uw + x] = {c[2] / 255.0f * a, c[1] / 255.0f * a, c[0] / 255.0f * a, a};
        }
    int x0 = (int)uw, y0 = (int)uh, x1 = -1, y1 = -1;
    for (int y = 0; y < (int)uh; ++y)
        for (int x = 0; x < (int)uw; ++x)
            if (full[(size_t)y * uw + x].a > 0.03f) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (x1 < x0) return false;
    ow = x1 - x0 + 1;
    oh = y1 - y0 + 1;
    out.resize((size_t)ow * oh);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) out[(size_t)y * ow + x] = full[(size_t)(y + y0) * uw + x + x0];
    return true;
}

// Twice the size (bilinear on premultiplied colour), then a white outline `r` pixels wide around everything solid,
// `pad` pixels of room on each side.
void OutlineX2(const std::vector<Rgba>& src, int sw, int sh, PhotoLogoImage& out) {
    const int r = 5, pad = r + 2;
    const int lw = sw * 2, lh = sh * 2;
    std::vector<Rgba> big((size_t)lw * lh);
    auto at = [&](int x, int y) -> const Rgba& {
        x = std::clamp(x, 0, sw - 1); y = std::clamp(y, 0, sh - 1);
        return src[(size_t)y * sw + x];
    };
    for (int y = 0; y < lh; ++y)
        for (int x = 0; x < lw; ++x) {
            const float fx = (x + 0.5f) / 2 - 0.5f, fy = (y + 0.5f) / 2 - 0.5f;
            const int ix = (int)std::floor(fx), iy = (int)std::floor(fy);
            const float tx = fx - ix, ty = fy - iy;
            const Rgba &a = at(ix, iy), &b = at(ix + 1, iy), &c = at(ix, iy + 1), &d = at(ix + 1, iy + 1);
            auto mix = [&](float Rgba::*m) { return (a.*m * (1 - tx) + b.*m * tx) * (1 - ty) + (c.*m * (1 - tx) + d.*m * tx) * ty; };
            // pixels outside the sprite count as transparent
            const bool in = fx >= -0.5f && fy >= -0.5f && fx <= sw - 0.5f && fy <= sh - 0.5f;
            big[(size_t)y * lw + x] = in ? Rgba{mix(&Rgba::r), mix(&Rgba::g), mix(&Rgba::b), mix(&Rgba::a)} : Rgba{0, 0, 0, 0};
        }
    out.w = lw + pad * 2;
    out.h = lh + pad * 2;
    out.px.assign((size_t)out.w * out.h, 0x00FFFFFFu);
    // offsets within the outline, nearest first
    struct Off { int dx, dy; float d; };
    std::vector<Off> offs;
    for (int dy = -r - 1; dy <= r + 1; ++dy)
        for (int dx = -r - 1; dx <= r + 1; ++dx) {
            const float d = std::sqrt((float)(dx * dx + dy * dy));
            if (d <= r + 1.0f) offs.push_back({dx, dy, d});
        }
    std::sort(offs.begin(), offs.end(), [](const Off& a, const Off& b) { return a.d < b.d; });
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x) {
            const int lx = x - pad, ly = y - pad;
            Rgba l{0, 0, 0, 0};
            if (lx >= 0 && ly >= 0 && lx < lw && ly < lh) l = big[(size_t)ly * lw + lx];
            float dist = 1e9f;
            for (const Off& o : offs) {
                const int sx = lx + o.dx, sy = ly + o.dy;
                if (sx < 0 || sy < 0 || sx >= lw || sy >= lh) continue;
                if (big[(size_t)sy * lw + sx].a >= 0.5f) { dist = o.d; break; }
            }
            const float ol = std::clamp(r + 0.5f - dist, 0.0f, 1.0f);
            // the logo over the white outline
            const float a = l.a + ol * (1 - l.a);
            if (a <= 0.002f) continue;
            const float R = (l.r + ol * (1 - l.a)) / a, G = (l.g + ol * (1 - l.a)) / a, B = (l.b + ol * (1 - l.a)) / a;
            auto q = [](float v) { return (uint32_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); };
            out.px[(size_t)y * out.w + x] = q(a) << 24 | q(R) << 16 | q(G) << 8 | q(B);
        }
}

bool LoadGameLogo(PhotoLogoImage& out) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    const std::wstring path = dir + L"data\\images\\TPPMXSPRITES\\NewShell\\MainMenu\\MTXLogoZimg";
    std::vector<uint8_t> b = ReadFile(path);
    std::vector<Rgba> px;
    int w = 0, h = 0;
    if (b.empty() || !DecodeGameSprite(b, px, w, h)) {
        Log("photo mode: the game's MTX Mototrax logo (data\\images\\...\\MTXLogoZimg) couldn't be read");
        return false;
    }
    OutlineX2(px, w, h, out);
    Log("photo mode: MTX Mototrax logo %dx%d (with outline %dx%d)", w, h, out.w, out.h);
    return true;
}

bool LoadResourcePng(int id, PhotoLogoImage& out) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&LoadResourcePng, &self);
    HRSRC rs = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));   // RT_RCDATA
    HGLOBAL g = rs ? LoadResource(self, rs) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = rs ? SizeofResource(self, rs) : 0;
    if (!data || !size) { Log("photo mode: logo resource %d missing", id); return false; }
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // S_FALSE / changed mode: COM is already up
    bool ok = false;
    IWICImagingFactory* f = nullptr;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE*)data, size)) &&
        SUCCEEDED(f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        cv->GetSize(&w, &h);
        if (w && h && w <= 4096 && h <= 4096) {
            out.w = (int)w;
            out.h = (int)h;
            out.px.resize((size_t)w * h);
            ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)out.px.data()));
            for (uint32_t& p : out.px)
                if (!(p >> 24)) p = 0x00FFFFFFu;
        }
    }
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    if (f) f->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) Log("photo mode: logo resource %d couldn't be decoded", id);
    return ok;
}

}  // namespace

const PhotoLogoImage* PhotoLogo(int which) {
    if (which < 0 || which > 1) return nullptr;
    if (!g_tried[which]) {
        g_tried[which] = true;
        if (!(which == 0 ? LoadGameLogo(g_img[0]) : LoadResourcePng(101, g_img[1]))) g_img[which] = {};
    }
    return g_img[which].w ? &g_img[which] : nullptr;
}
