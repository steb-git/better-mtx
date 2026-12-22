// Photo mode overlay: settings panel (left), button hints (bottom), messages (top), shutter flash.
// Each part is drawn with GDI+ (anti-aliased text and shapes, real transparency) into a bitmap the size it covers
// on screen, uploaded to a texture only when its content changes, and drawn as one quad (premultiplied alpha).
// Sizes follow the picture height (designed at 1080 lines). The button symbols are drawn here, in the controller's
// own colours: the game's button icons are its art and can't be shipped.
#include "photo_ui.h"

#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

#include "log.h"

namespace {

using namespace Gdiplus;

ULONG_PTR g_gdipToken = 0;
bool g_gdipFailed = false;
std::wstring g_fontName;

bool GdipReady() {
    if (g_gdipToken) return true;
    if (g_gdipFailed) return false;
    GdiplusStartupInput in;
    if (GdiplusStartup(&g_gdipToken, &in, nullptr) != Ok) { g_gdipFailed = true; Log("photo mode: GDI+ not available, no overlay"); return false; }
    for (const wchar_t* f : {L"Bahnschrift", L"Segoe UI", L"Arial"}) {
        FontFamily fam(f);
        if (fam.IsAvailable()) { g_fontName = f; break; }
    }
    return true;
}

std::wstring W(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// ---- one overlay part: bitmap -> texture ----------------------------------------------------------------
struct Layer {
    IDirect3DTexture9* tex = nullptr;
    int w = 0, h = 0;
    std::string key;   // what was drawn last (content + size); redrawn when it changes
    void Release() { if (tex) tex->Release(); tex = nullptr; key.clear(); }
};
Layer g_panel, g_hints, g_msg;

const Color kPanelBg(200, 14, 14, 16), kAccent(255, 242, 140, 0), kText(255, 240, 240, 240), kDim(255, 150, 150, 150);

template <class F>
bool Render(IDirect3DDevice9* dev, Layer& L, int w, int h, const std::string& key, F draw) {
    if (w <= 0 || h <= 0) return false;
    if (L.tex && L.key == key && L.w == w && L.h == h) return true;
    if (L.tex && (L.w != w || L.h != h)) L.Release();
    if (!L.tex && FAILED(dev->CreateTexture((UINT)w, (UINT)h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &L.tex, nullptr))) {
        L.tex = nullptr;
        return false;
    }
    L.w = w; L.h = h; L.key = key;
    Bitmap bmp(w, h, PixelFormat32bppPARGB);
    {
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.Clear(Color(0, 0, 0, 0));
        draw(g);
    }
    BitmapData bd;
    Rect r(0, 0, w, h);
    if (bmp.LockBits(&r, ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Ok) return false;
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(L.tex->LockRect(0, &lr, nullptr, 0))) {
        for (int y = 0; y < h; ++y)
            std::memcpy((uint8_t*)lr.pBits + y * lr.Pitch, (const uint8_t*)bd.Scan0 + y * bd.Stride, (size_t)w * 4);
        L.tex->UnlockRect(0);
    }
    bmp.UnlockBits(&bd);
    return true;
}

// ---- button symbols ------------------------------------------------------------------------------------
void RoundRect(GraphicsPath& p, float x, float y, float w, float h, float r) {
    r = std::min(r, std::min(w, h) / 2);
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
}

float TextW(Graphics& g, const std::wstring& t, const Font& f) {
    RectF out;
    g.MeasureString(t.c_str(), (INT)t.size(), &f, PointF(0, 0), StringFormat::GenericTypographic(), &out);
    return out.Width;
}

void CenterText(Graphics& g, const std::wstring& t, const Font& f, const Brush& b, float cx, float cy) {
    RectF out;
    g.MeasureString(t.c_str(), (INT)t.size(), &f, PointF(0, 0), StringFormat::GenericTypographic(), &out);
    g.DrawString(t.c_str(), (INT)t.size(), &f, PointF(cx - out.Width / 2, cy - out.Height / 2), StringFormat::GenericTypographic(), &b);
}

// Draws one button at (x, y), height h; returns its width.
float Button(Graphics& g, const std::string& b, float x, float y, float h, PromptStyle st) {
    const float r = h / 2, cx = x + r, cy = y + r;
    FontFamily fam(g_fontName.c_str());
    SolidBrush dark(Color(255, 30, 30, 34)), white(Color(255, 245, 245, 245));
    Pen rim(Color(255, 200, 200, 200), std::max(1.0f, h * 0.06f));
    auto circle = [&](Color fill) {
        SolidBrush f(fill);
        g.FillEllipse(&f, x, y, h, h);
        g.DrawEllipse(&rim, x + h * 0.03f, y + h * 0.03f, h * 0.94f, h * 0.94f);
    };
    auto pill = [&](const std::wstring& t, float minW) {
        Font f(&fam, h * 0.46f, FontStyleBold, UnitPixel);
        float w = std::max(minW, TextW(g, t, f) + h * 0.5f);
        GraphicsPath p;
        RoundRect(p, x, y + h * 0.08f, w, h * 0.84f, h * 0.22f);
        g.FillPath(&dark, &p);
        g.DrawPath(&rim, &p);
        CenterText(g, t, f, white, x + w / 2, cy);
        return w;
    };
    if (st == PromptStyle::Keyboard) {
        static const struct { const char* b; const wchar_t* k; } kKeys[] = {
            {"A", L"Space"}, {"B", L"Esc"}, {"X", L"R"}, {"Y", L"H"}, {"LB", L"Z"}, {"RB", L"X"}, {"LT", L"Q"}, {"RT", L"E"},
            {"LS", L"WASD"}, {"RS", L"Mouse"}, {"RMB", L"Right Mouse"}, {"DPAD_UD", L"\u2191\u2193"}, {"DPAD_LR", L"\u2190\u2192"},
            {"L3", L"C"}, {"R3", L"V"}};
        for (auto& k : kKeys)
            if (b == k.b) return pill(k.k, h * 1.1f);
        return pill(W(b), h * 1.1f);
    }
    const bool ps = st == PromptStyle::PlayStation;
    if (b == "A" || b == "B" || b == "X" || b == "Y") {
        if (!ps) {
            Color c = b == "A" ? Color(255, 96, 196, 40) : b == "B" ? Color(255, 228, 48, 48) : b == "X" ? Color(255, 40, 128, 232) : Color(255, 244, 196, 0);
            circle(Color(255, 30, 30, 34));
            Font f(&fam, h * 0.56f, FontStyleBold, UnitPixel);
            SolidBrush tb(c);
            CenterText(g, W(b), f, tb, cx, cy + h * 0.02f);
            return h;
        }
        circle(Color(255, 30, 30, 34));
        const float s = h * 0.22f, pw = std::max(1.5f, h * 0.09f);
        if (b == "A") {   // cross
            Pen p(Color(255, 124, 178, 232), pw);
            g.DrawLine(&p, cx - s, cy - s, cx + s, cy + s);
            g.DrawLine(&p, cx - s, cy + s, cx + s, cy - s);
        } else if (b == "B") {   // circle
            Pen p(Color(255, 255, 102, 102), pw);
            g.DrawEllipse(&p, cx - s, cy - s, 2 * s, 2 * s);
        } else if (b == "X") {   // square
            Pen p(Color(255, 231, 154, 208), pw);
            g.DrawRectangle(&p, cx - s * 0.9f, cy - s * 0.9f, 1.8f * s, 1.8f * s);
        } else {   // triangle
            Pen p(Color(255, 64, 226, 160), pw);
            PointF t[3] = {PointF(cx, cy - s * 1.05f), PointF(cx + s * 1.1f, cy + s * 0.8f), PointF(cx - s * 1.1f, cy + s * 0.8f)};
            g.DrawPolygon(&p, t, 3);
        }
        return h;
    }
    if (b == "LB") return pill(ps ? L"L1" : L"LB", h * 1.3f);
    if (b == "RB") return pill(ps ? L"R1" : L"RB", h * 1.3f);
    if (b == "LT") return pill(ps ? L"L2" : L"LT", h * 1.3f);
    if (b == "RT") return pill(ps ? L"R2" : L"RT", h * 1.3f);
    if (b == "L3" || b == "R3" || b == "LS" || b == "RS") {
        circle(Color(255, 30, 30, 34));
        Font f(&fam, h * 0.42f, FontStyleBold, UnitPixel);
        std::wstring t = b == "L3" ? L"L3" : b == "R3" ? L"R3" : b == "LS" ? L"L" : L"R";
        CenterText(g, t, f, white, cx, cy + h * 0.02f);
        return h;
    }
    if (b == "DPAD_UD" || b == "DPAD_LR") {
        const float a = h * 0.3f, l = h * 0.46f;
        SolidBrush on(Color(255, 245, 245, 245)), off(Color(255, 90, 90, 96));
        bool ud = b == "DPAD_UD";
        g.FillRectangle(ud ? &on : &off, cx - a / 2, cy - l, a, l * 0.9f);   // up
        g.FillRectangle(ud ? &on : &off, cx - a / 2, cy + l * 0.1f, a, l * 0.9f);   // down
        g.FillRectangle(ud ? &off : &on, cx - l, cy - a / 2, l * 0.9f, a);   // left
        g.FillRectangle(ud ? &off : &on, cx + l * 0.1f, cy - a / 2, l * 0.9f, a);   // right
        return h;
    }
    return pill(W(b), h * 1.1f);
}

// ---- the parts ---------------------------------------------------------------------------------------
void DrawQuad(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float x, float y, float w, float h, float alpha) {
    struct V { float x, y, z, rhw; D3DCOLOR c; float u, v; };
    D3DCOLOR c = D3DCOLOR_ARGB((int)(alpha * 255), (int)(alpha * 255), (int)(alpha * 255), (int)(alpha * 255));
    V q[4] = {{x - 0.5f, y - 0.5f, 0, 1, c, 0, 0}, {x + w - 0.5f, y - 0.5f, 0, 1, c, 1, 0},
              {x - 0.5f, y + h - 0.5f, 0, 1, c, 0, 1}, {x + w - 0.5f, y + h - 0.5f, 0, 1, c, 1, 1}};
    dev->SetTexture(0, tex);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
}

std::string PanelKey(const PhotoUiState& s, int w, int h) {
    std::string k = std::to_string(w) + "x" + std::to_string(h) + "|" + std::to_string(s.selected) + "|" + std::to_string((int)s.style) +
                    "|" + std::to_string(s.tab);
    for (auto& t : s.tabs) k += "|" + t;
    for (auto& r : s.rows) k += "|" + r.name + "=" + r.value + (r.header ? "#" : "");
    return k;
}

}  // namespace

void PhotoUiRelease() {
    g_panel.Release();
    g_hints.Release();
    g_msg.Release();
}

void PhotoUiDraw(IDirect3DDevice9* dev, const PhotoUiState& s) {
    if (!dev || !GdipReady()) return;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d{};
    rt->GetDesc(&d);
    rt->Release();
    const float H = (float)d.Height, Wd = (float)d.Width, k = H / 1080.0f;

    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    D3DVIEWPORT9 vp{0, 0, d.Width, d.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);           // premultiplied
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    const PromptStyle st = s.style;
    if (s.panel) {
        // settings panel, bottom left, above the hints
        const int rowH = (int)std::lround(38 * k), headH = (int)std::lround(34 * k), titleH = (int)std::lround(58 * k);
        const int tabH = s.tabs.empty() ? 0 : (int)std::lround(42 * k);
        int ph = titleH + tabH + (int)std::lround(10 * k);
        for (auto& r : s.rows) ph += r.header ? headH : rowH;
        const int pw = (int)std::lround(500 * k);
        const int px = (int)std::lround(48 * k), py = (int)(H - 104 * k) - ph;
        if (Render(dev, g_panel, pw, ph, PanelKey(s, pw, ph), [&](Graphics& g) {
                FontFamily fam(g_fontName.c_str());
                Font title(&fam, 30 * k, FontStyleBold, UnitPixel), row(&fam, 23 * k, FontStyleRegular, UnitPixel),
                    rowB(&fam, 23 * k, FontStyleBold, UnitPixel), head(&fam, 17 * k, FontStyleBold, UnitPixel);
                SolidBrush bg(kPanelBg), acc(kAccent), txt(kText), dim(kDim), black(Color(255, 16, 16, 16));
                GraphicsPath box;
                RoundRect(box, 0, 0, (float)pw, (float)ph, 10 * k);
                g.FillPath(&bg, &box);
                // title with the menus' orange tab
                g.FillRectangle(&acc, 0.0f, 14 * k, 8 * k, titleH - 28 * k);
                g.DrawString(L"PHOTO MODE", -1, &title, PointF(24 * k, (titleH - 34 * k) / 2), StringFormat::GenericTypographic(), &txt);
                float y = (float)titleH;
                if (!s.tabs.empty()) {   // section tabs: the current one in orange with a line under it
                    float x = 24 * k;
                    for (size_t t = 0; t < s.tabs.size(); ++t) {
                        std::wstring name = W(s.tabs[t]);
                        std::transform(name.begin(), name.end(), name.begin(), ::towupper);
                        const bool cur = (int)t == s.tab;
                        float tw = TextW(g, name, head);
                        g.DrawString(name.c_str(), -1, &head, PointF(x, y + 6 * k), StringFormat::GenericTypographic(), cur ? (const Brush*)&acc : (const Brush*)&dim);
                        if (cur) g.FillRectangle(&acc, x, y + 30 * k, tw, 3 * k);
                        x += tw + 26 * k;
                    }
                    y += tabH;
                }
                for (size_t i = 0; i < s.rows.size(); ++i) {
                    const auto& r = s.rows[i];
                    if (r.header) {
                        std::wstring t = W(r.name);
                        std::transform(t.begin(), t.end(), t.begin(), ::towupper);
                        g.DrawString(t.c_str(), -1, &head, PointF(24 * k, y + headH - 24 * k), StringFormat::GenericTypographic(), &dim);
                        y += headH;
                        continue;
                    }
                    const bool sel = (int)i == s.selected;
                    if (sel) {
                        GraphicsPath hl;
                        RoundRect(hl, 12 * k, y + 2 * k, pw - 24 * k, rowH - 4 * k, 6 * k);
                        g.FillPath(&acc, &hl);
                    }
                    const Brush& fg = sel ? (const Brush&)black : (const Brush&)txt;
                    const float ty = y + (rowH - 26 * k) / 2;
                    g.DrawString(W(r.name).c_str(), -1, sel ? &rowB : &row, PointF(26 * k, ty), StringFormat::GenericTypographic(), &fg);
                    std::wstring v = W(r.value);
                    if (sel) v = L"\u25C2  " + v + L"  \u25B8";
                    float vw = TextW(g, v, sel ? rowB : row);
                    g.DrawString(v.c_str(), -1, sel ? &rowB : &row, PointF(pw - 26 * k - vw, ty), StringFormat::GenericTypographic(), &fg);
                    y += rowH;
                }
            }))
            DrawQuad(dev, g_panel.tex, (float)px, (float)py, (float)pw, (float)ph, 1.0f);

        // button hints along the bottom
        const int hh = (int)std::lround(56 * k), hw = (int)Wd;
        std::string key = std::to_string(hw) + "x" + std::to_string(hh) + "|" + std::to_string((int)st);
        for (auto& h : s.hints) { key += "|" + h.label; for (auto& b : h.buttons) key += "," + b; }
        if (Render(dev, g_hints, hw, hh, key, [&](Graphics& g) {
                FontFamily fam(g_fontName.c_str());
                Font f(&fam, 22 * k, FontStyleRegular, UnitPixel);
                SolidBrush bg(Color(170, 10, 10, 12)), txt(kText);
                g.FillRectangle(&bg, 0, 0, hw, hh);
                const float bh = 36 * k, gap = 34 * k;
                // measure, then centre the row
                float total = 0;
                for (auto& h : s.hints) {
                    for (auto& b : h.buttons) total += (b.size() <= 2 && (b == "A" || b == "B" || b == "X" || b == "Y" || b == "LS" || b == "RS" || b == "L3" || b == "R3") ? bh : bh * 1.6f) + 4 * k;
                    total += 8 * k + TextW(g, W(h.label), f) + gap;
                }
                float x = std::max(24 * k, (hw - total) / 2);
                for (auto& h : s.hints) {
                    for (auto& b : h.buttons) x += Button(g, b, x, (hh - bh) / 2, bh, st) + 4 * k;
                    x += 8 * k;
                    std::wstring t = W(h.label);
                    g.DrawString(t.c_str(), -1, &f, PointF(x, (hh - 24 * k) / 2), StringFormat::GenericTypographic(), &txt);
                    x += TextW(g, t, f) + gap;
                }
            }))
            DrawQuad(dev, g_hints.tex, 0, H - hh - 24 * k, (float)hw, (float)hh, 1.0f);
    }

    if (s.messageAlpha > 0.01f && !s.message.empty()) {
        const int mh = (int)std::lround(52 * k);
        int mw = (int)std::lround((80 + 12.5 * s.message.size()) * k);
        mw = std::min(mw, (int)Wd);
        if (Render(dev, g_msg, mw, mh, s.message, [&](Graphics& g) {
                FontFamily fam(g_fontName.c_str());
                Font f(&fam, 24 * k, FontStyleBold, UnitPixel);
                SolidBrush bg(kPanelBg), acc(kAccent), txt(kText);
                GraphicsPath box;
                RoundRect(box, 0, 0, (float)mw, (float)mh, 10 * k);
                g.FillPath(&bg, &box);
                g.FillRectangle(&acc, 0.0f, 12 * k, 6 * k, mh - 24 * k);
                CenterText(g, W(s.message), f, txt, mw / 2.0f, mh / 2.0f);
            }))
            DrawQuad(dev, g_msg.tex, (Wd - mw) / 2, 40 * k, (float)mw, (float)mh, s.messageAlpha);
    }

    if (s.flash > 0.01f) {   // shutter: white over everything, fading
        struct V { float x, y, z, rhw; D3DCOLOR c; float u, v; };
        const int a = (int)(std::min(1.0f, s.flash) * 255);
        D3DCOLOR c = D3DCOLOR_ARGB(a, a, a, a);
        V q[4] = {{-0.5f, -0.5f, 0, 1, c, 0, 0}, {Wd - 0.5f, -0.5f, 0, 1, c, 1, 0}, {-0.5f, H - 0.5f, 0, 1, c, 0, 1}, {Wd - 0.5f, H - 0.5f, 0, 1, c, 1, 1}};
        dev->SetTexture(0, nullptr);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    }
    sb->Apply();
    sb->Release();
}
