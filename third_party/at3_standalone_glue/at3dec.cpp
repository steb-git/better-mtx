// Better MTX: a small DLL around the ATRAC3plus decoder (FFmpeg's, as separated out by PPSSPP in
// ext/at3_standalone; LGPL-2.1-or-later). Kept apart from the MIT-licensed setup so the LGPL part can be replaced or
// rebuilt on its own. Setup loads it only when importing songs from a PSP disc image.
#include <cstdint>

#include "at3_decoders.h"

extern "C" {
__declspec(dllexport) void* __cdecl bmtx_at3p_open(int channels, int blockAlign) {
    int align = blockAlign;
    return atrac3p_alloc(channels, &align);
}
__declspec(dllexport) void __cdecl bmtx_at3p_close(void* ctx) { atrac3p_free((ATRAC3PContext*)ctx); }
// One frame (blockAlign bytes) -> up to 2048 float samples per channel in left / right. Returns bytes used, < 0 on error.
__declspec(dllexport) int __cdecl bmtx_at3p_decode(void* ctx, const uint8_t* frame, int bytes, float* left, float* right,
                                                   int* samples) {
    float* out[2] = {left, right};
    return atrac3p_decode_frame((ATRAC3PContext*)ctx, out, samples, frame, bytes);
}
}
