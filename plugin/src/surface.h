#pragma once
#include <d3d9.h>

// Surface Detail ([Display] SurfaceDetail, 1.6, part of Lighting: Better; user 2026-12-27: "displacement/normal and roughness maps (generated
// auto so it can be cross compat with mods) on some textures ... not only the environment ... the character and its cosmetics too. metallic
// maps as well for metal structures and structures that should show a sheen of light"). See surface.cpp.
bool SurfaceOn();                                   // this world's draws have it
void SurfacePS2Bias(IDirect3DDevice9* d, bool world); // independent of the rider mask and readable depth
void SurfaceWorldBegin(IDirect3DDevice9* d);        // after LightingWorldBegin
void SurfaceWorldEnd(IDirect3DDevice9* d);
// Before the game's own indexed draw: our shader in place of the game's, with the maps of the draw's textures. False: the game's own stays.
bool SurfaceWorld(IDirect3DDevice9* d, const unsigned char* mesh);
// a rider's or bike's part and the light it stands in
struct SurfacePart {
    float sun, reflect, rim, bump; float sunCol[3], sky[3];
    bool bike = false;
    float coat = 0, smooth = 0.4f;                       // a clear coat; how smooth (the bike's: from each texture)
    float ground[3] = {};                                // the light the ground sends back
    float mud = 0, wet = 0, mudCol[3] = {0.4f, 0.3f, 0.2f};   // on the bike (dirt.h)
    float byTexture = 0;                                 // how much the mud's pattern goes by the texture: a wheel's, the rider's
    float space[3][4] = {};                              // view space -> the mud's pattern (u, v) and how low down (cSfBike)
};
bool SurfaceRider(IDirect3DDevice9* d, const SurfacePart& part);
void SurfaceDrop(IDirect3DDevice9* d);              // before any other draw: the game's shader again
void SurfaceTextureChanged(const void* texture);    // the game writes to it: its map and its sharper version are old
struct SurfacePicture;
// What the game's texture shows: soil (0..1: dirt one rides on), made (0..1: by people). False: not known yet, or it has no map.
struct SurfaceStats;
float SurfaceIsSoil(const SurfaceStats& s);          // 0..1: looks like dirt one rides on (metal aside)
bool SurfaceSoil(const IDirect3DBaseTexture9* t, float& soil, float& made, float& damp);   // false: not known (yet)
bool SurfaceRead(IDirect3DTexture9* t, int most, SurfacePicture& out);   // a texture's picture, from the first of its sizes that is no larger than most
void SurfaceFrame();                                // each picture of the world, before anything else
void SurfaceIdle(IDirect3DDevice9* d);              // before each Present: a loading track's textures
void SurfaceRelease();                              // device reset

void SurfaceProbe(IDirect3DDevice9* d, const unsigned char* mesh, unsigned prims, bool world, bool rider);   // background test matprobe=N
void SurfaceProbeEnd();