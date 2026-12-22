#pragma once
struct IDirect3DDevice9;
// Speed Blur: the riders' draws mark the stencil of our readable depth during the world (rider_mask.cpp).
void RiderMaskWorldBegin(IDirect3DDevice9* d);   // after PhotoFxDepthBegin
void RiderMaskWorldEnd(IDirect3DDevice9* d);     // the world is done (before PhotoFxDepthEnd)
// The last world pass marked the riders: the stencil of our depth holds 1 on their pixels.
bool RiderMaskReady();
