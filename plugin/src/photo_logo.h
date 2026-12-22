#pragma once
#include <cstdint>
#include <vector>

// Photo mode watermark pictures (photo_logo.cpp): BGRA, straight alpha, rows top-down. Fully transparent pixels
// are white (the outline colour), so filtering at the edges blends into the outline.
struct PhotoLogoImage {
    int w = 0, h = 0;
    std::vector<uint32_t> px;
};
// 0: the game's MTX Mototrax logo (its main menu sprite, read from the player's game, given a white outline like
// the Better MTX logo's); 1: the Better MTX logo (in the plugin). Loaded once; null if it can't be loaded.
const PhotoLogoImage* PhotoLogo(int which);
