#pragma once
#include <d3d9.h>

#include "camera.h"   // RiderMask

// Photo mode filters (photo_fx.cpp): one post-process over the 3D picture, before the game's 2D drawing.
struct PhotoFxParams {
    float exposure = 1.0f;         // multiplier
    float contrast = 1.0f;
    float saturation = 1.0f;
    float vignette = 0.0f;         // 0..1, the race vignette's curve (darker towards the corners)
    float topShade = 0.0f;         // 0..1, the race vignette's top shade
    float matrix[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};   // colour filter rows (rgb weights + offset)
    float grain = 0.0f;            // 0..1
    // focus blur
    int focusMode = 0;             // 0 off, 1 sharp around a point on screen, 2 sharp at a depth (needs the depth buffer)
    float focusAmount = 0.0f;      // 0..1 (how blurred the out-of-focus parts get)
    float focusU = 0.5f, focusV = 0.5f;   // point (0..1 across / down)
    float focusRadius = 0.18f;     // sharp area around the point, in picture heights
    float focusDist = 10.0f, focusRange = 2.0f, nearZ = 0.1f, farZ = 1000.0f;   // depth mode
    float blurRadius = 1.0f;       // blur width, 0.5..3
    // motion blur (picture of earlier frames mixed in)
    float ghost = 0.0f;            // 0..1
    // radial speed blur (zoom streaks out from the focus point)
    float speedBlur = 0.0f;        // 0..1
    // panning motion blur (Forza-style shutter): the rider sharp, the rest smeared along the bike's travel
    bool pan = false;
    float panTan[2] = {1, 1};      // tan(half fov) across / down
    float panHalf[3] = {};         // half the bike's travel during the exposure, view space (inches)
    float panCentre[3] = {};       // rider centre, view space
    float panAxes[3][3] = {};      // ellipsoid axes / radii, view space
    float panRadii[3] = {64, 56, 34};   // those radii (in): along the travel, up, across
    RiderMask panMask = {{0, 0, 0, 1e6f}};   // ground cut and nearby riders (camera.h)
    float panMax = 0.2f;           // longest streak (picture heights)
    float panScreen[2] = {};       // Background Blur: one streak for everything off the rider (uv, whole length)
    float letterbox = 0.0f;        // bar height (0..0.5 of the picture)
    float frame = 0.0f;            // white frame width (picture heights), 0 none
    bool debugDepth = false;       // background test: show the depth buffer
    bool any() const;
};

// Watermark: a small logo in a corner of the picture (drawn after the filters, so it is in the photo).
struct PhotoWatermark {
    int style = 0;            // 0 none, 1 full colour, 2 monochrome
    int logo = 0;             // 0 MTX Mototrax, 1 Better MTX (photo_logo.h)
    int corner = 3;           // 0 top left, 1 top right, 2 bottom left, 3 bottom right
    float letterbox = 0.0f;   // bar height (0..0.5 of the picture): the logo stays inside the picture
    float frame = 0.0f;       // white frame width (picture heights): and inside the frame
};
void PhotoFxWatermark(IDirect3DDevice9* dev, const PhotoWatermark& w);

// Runs the filters on the bound render target (render thread, inside the frame). capture: also copy the filtered
// picture and hand it to photo_save (full resolution of the render target). Returns false if nothing was done.
bool PhotoFxApply(IDirect3DDevice9* dev, const PhotoFxParams& p, bool capture);
// Copies the bound render target as it is (no filters) for a photo. Returns false on failure.
bool PhotoFxCapture(IDirect3DDevice9* dev);
// Frees the GPU resources (device reset, photo mode left).
void PhotoFxRelease();
// Depth for the photo filters: at the start of the world render an INTZ texture (readable depth) replaces the depth
// buffer (without anti-aliasing only); after the world it goes back. End returns the texture with this frame's
// depth, or null (not captured: the motion blur then uses the rider's distance everywhere, focus works on the picture).
// Speed Blur: the readable depth (with stencil) is bound for the world now
bool PhotoFxDepthBound();
void PhotoFxDepthBegin(IDirect3DDevice9* dev);
IDirect3DTexture9* PhotoFxDepthEnd(IDirect3DDevice9* dev);

// Speed Blur while riding (ride_blur.cpp): camera motion blur by reprojection, the rider sharp. Uses this frame's
// depth (PhotoFxDepthBegin / End).
struct RideBlurParams {
    float tan[2] = {1, 1};     // tan(half fov) across / down
    float nearZ = 1, farZ = 1000;
    float toPrev[3][4] = {};   // current view space -> the previous frame's view space (rows, translation last)
    float prevTan[2] = {1, 1}; // the previous frame's tan(half fov)
    float scale = 0.5f;        // exposure time / frame time
    float centre[3] = {};      // rider centre, view space
    float axes[3][3] = {};     // rider ellipsoid axes / radii, view space
    float radii[3] = {96, 88, 48};   // those radii (in): along the travel, up, across
    float riderUv[2] = {0.5f, 0.5f}, riderRadius = 0;   // the rider on screen (uv, picture heights), 0 = not on screen
    RiderMask mask = {{0, 0, 0, 1e6f}};   // ground cut and nearby riders (camera.h)
    float maxLen = 0.05f;      // longest streak (picture heights; streaks taper towards it)
    int quality = 0;           // 0 normal (6 x 4 taps), 1 fewer taps (4 x 3); the size is fixed (about 270 rows)
};
// Redirect: at the start of the world the game's render target is swapped for a texture (no anti-aliasing only);
// PhotoFxRideBlur then writes the blurred picture to the game's target, PhotoFxSceneEnd puts it back unchanged (call
// it every frame before the 2D: a no-op when nothing is redirected). Begin is false when not redirected.
bool PhotoFxSceneBegin(IDirect3DDevice9* dev);
// The game brightness (factor, 1 = none) for the redirect's last pass to multiply in; false (and nothing kept) if the
// world isn't redirected this frame, so the caller blends it itself.
bool PhotoFxDeferBrightness(float factor);
void PhotoFxSceneEnd(IDirect3DDevice9* dev);
// Smooth Edges (Advanced Display, [Display] SmoothEdges): FXAA on the world picture, before the HUD. It rides on the
// redirect above: in the Speed Blur's one composite pass, or in place of the plain copy when the frame isn't blurred.
bool PhotoFxSmoothEdges();
// Race vignette (vignette.cpp): darkens the 3D picture's sides (photo mode's vignette) and / or its top, strengths 0..1,
// on the game's target before the HUD. Call after PhotoFxSceneEnd.
void PhotoFxVignette(IDirect3DDevice9* d, float sides, float top);
// marks (background tests, may be null): two timestamp queries issued after the shrink and after the streaks.
bool PhotoFxRideBlur(IDirect3DDevice9* dev, const RideBlurParams& p, IDirect3DQuery9* const* marks = nullptr);