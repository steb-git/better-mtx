// Rider mask for Speed Blur: the riders' and bikes' own pixels, exactly (user 2026-12-21: "the underside of the vehicle
// (lower half of wheels, boots) arent supposed to blur"). The depth-based ellipsoid with its ground cut can't tell a
// wheel's lower half from the ground beside it, so the riders' draws mark the stencil while the world is drawn into our
// readable depth (INTZ, 24-bit depth + 8-bit stencil), and the composite leaves stencil-marked pixels sharp.
// Which draws: a draw probe (test option drawprobe=N, below) showed the world drawn pre-transformed (world matrix
// identity, no normals: FVF 0x142 / 0x242) and the riders and bikes lit with normals (FVF 0x152 / 0x252 / 0x352) under a
// world matrix at the rider's position. So: an indexed draw with normals whose world translation is within 100 in of a
// rider (player 1 and the race's other riders). The game draws its world with the stencil off (st 0 in every draw);
// each marked draw gets its own stencil states, the game's put back after it.
#include "rider_mask.h"

#include <windows.h>
#include <d3d9.h>
#include <cstdint>

#include "camera.h"
#include "log.h"
#include "photo_fx.h"
#include "test.h"

namespace {

using DrawIdx_t = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
DrawIdx_t g_realDrawIdx = nullptr;
void** g_vt = nullptr;
bool g_marking = false;    // this world pass marks the riders
int g_marked = 0;          // draws marked this frame
int g_playerDraws = 0;     // of them, the player's (rider and bike: within 60 in of rider 0)
bool g_ready = false;      // the last world pass marked the riders (for the composite)
float g_riders[8][3];
int g_riderN = 0;
// the stencil states a marked draw changes (in this order), put back after it
const D3DRENDERSTATETYPE kStates[] = {D3DRS_STENCILENABLE, D3DRS_STENCILFUNC, D3DRS_STENCILPASS, D3DRS_STENCILFAIL,
                                      D3DRS_STENCILZFAIL, D3DRS_STENCILREF, D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK,
                                      D3DRS_TWOSIDEDSTENCILMODE};
// probe
int g_probe = 0;   // 0 waiting, 1 logging this frame's world, 2 done
int g_lines = 0;

// a draw whose origin is within  in of rider i
bool Near(const D3DMATRIX& w, int i, float r) {
    const float dx = w._41 - g_riders[i][0], dy = w._42 - g_riders[i][1], dz = w._43 - g_riders[i][2];
    return dx * dx + dy * dy + dz * dz < r * r;
}
bool NearRider(const D3DMATRIX& w) {
    for (int i = 0; i < g_riderN; ++i)
        if (Near(w, i, 100.0f)) return true;
    return false;
}

void Describe(IDirect3DDevice9* d, UINT nv, UINT prims, bool marked) {
    if (g_lines >= 900) return;
    ++g_lines;
    IDirect3DVertexShader9* vs = nullptr;
    DWORD fvf = 0;
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    D3DMATRIX w{};
    d->GetVertexShader(&vs);
    d->GetFVF(&fvf);
    d->GetStreamSource(0, &vb, &off, &stride);
    d->GetTransform(D3DTS_WORLD, &w);
    Log("drawprobe: %u/%u vs %p fvf %lX stride %u world %.0f %.0f %.0f%s", nv, prims, (void*)vs, fvf, stride, w._41, w._42,
        w._43, marked ? " RIDER" : "");
    if (vs) vs->Release();
    if (vb) vb->Release();
}

HRESULT __stdcall DrawIdxHook(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims) {
    if (!g_marking) return g_realDrawIdx(d, t, base, minIdx, nv, start, prims);
    DWORD fvf = 0;
    bool rider = false;
    if (SUCCEEDED(d->GetFVF(&fvf)) && (fvf & D3DFVF_NORMAL)) {
        D3DMATRIX w;
        if (SUCCEEDED(d->GetTransform(D3DTS_WORLD, &w))) {
            rider = NearRider(w);
            if (rider && Near(w, 0, 60.0f)) ++g_playerDraws;
        }
    }
    if (g_probe == 1) Describe(d, nv, prims, rider);
    if (!rider) return g_realDrawIdx(d, t, base, minIdx, nv, start, prims);
    // Every stencil state for this one draw, the game's put back after it (user 2026-12-21, a Supercross race: the
    // player's bike was gone. Setting them once at the world's start left them to the game, which can change them
    // during the world; the bike's draws then failed our stencil test). A draw that uses the stencil itself is left
    // alone.
    DWORD was[sizeof(kStates) / sizeof(kStates[0])];
    for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); ++i) d->GetRenderState(kStates[i], &was[i]);
    static const DWORD kMark[] = {TRUE, D3DCMP_ALWAYS, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP, 1, 0xFF, 0xFF, FALSE};
    static int told = 0;   // what the game had, the first few times it isn't the default
    if (told < 3 && (was[0] || was[1] != D3DCMP_ALWAYS)) {
        ++told;
        Log("rider mask: the game's stencil at a rider draw: on %lu, func %lu, pass %lu, fail %lu, zfail %lu, ref %lu, mask %lX, write %lX%s",
            was[0], was[1], was[2], was[3], was[4], was[5], was[6], was[7], was[0] ? " (in use: not marked)" : "");
    }
    if (was[0]) return g_realDrawIdx(d, t, base, minIdx, nv, start, prims);
    for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); ++i) d->SetRenderState(kStates[i], kMark[i]);
    const HRESULT hr = g_realDrawIdx(d, t, base, minIdx, nv, start, prims);
    for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); ++i) d->SetRenderState(kStates[i], was[i]);
    ++g_marked;
    return hr;
}

bool Hook(IDirect3DDevice9* d) {
    void** vt = *(void***)d;
    if (vt[82] == (void*)&DrawIdxHook) return g_vt == vt;
    DWORD old;
    if (!VirtualProtect(&vt[82], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    g_realDrawIdx = (DrawIdx_t)vt[82];
    vt[82] = (void*)&DrawIdxHook;
    VirtualProtect(&vt[82], sizeof(void*), old, &old);
    g_vt = vt;
    return true;
}

}  // namespace

void RiderMaskWorldBegin(IDirect3DDevice9* d) {
    g_marking = false;
    g_marked = 0;
    g_playerDraws = 0;
    if (!d || !PhotoFxDepthBound()) return;   // the stencil is only ours (and read back) with our readable depth
    g_riderN = CameraRiderPositions(g_riders, 8);
    if (g_riderN <= 0 || !Hook(d)) return;
    g_marking = true;
    if (g_probe == 0 && g_test.on && g_test.drawProbeAt > 0 && (GetTickCount() - g_test.t0) / 1000 >= (DWORD)g_test.drawProbeAt) {
        g_probe = 1;
        Log("drawprobe: world begins, rider %.0f %.0f %.0f, %d riders", g_riders[0][0], g_riders[0][1], g_riders[0][2], g_riderN);
    }
}

void RiderMaskWorldEnd(IDirect3DDevice9* d) {
    g_ready = false;
    if (!g_marking || !d) return;
    g_marking = false;
    g_ready = g_marked > 0;
    if (g_probe == 1) {
        g_probe = 2;
        Log("drawprobe: world ends (%d draws logged, %d rider draws)", g_lines, g_marked);
    }
    // once, and again whenever the number of riders changes (a new race): how many draws the riders and the player
    // have (user 2026-12-21: the player's bike went missing in a race; a bike the game doesn't draw shows up here as
    // fewer player draws than the usual)
    static int loggedRiders = -1;
    if (g_ready && g_riderN != loggedRiders) {
        loggedRiders = g_riderN;
        Log("speed blur: riders kept sharp by their own pixels (%d draws, %d riders; the player's %d)", g_marked, g_riderN,
            g_playerDraws);
    }
}

bool RiderMaskReady() { return g_ready; }

