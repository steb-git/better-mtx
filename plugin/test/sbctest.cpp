#include <cstdio>
#include <cmath>
#include <cstdint>
extern "C" {
#include "sbc.h"
}
int main() {
    printf("sizeof sbc_t=%u frame=%u\n", (unsigned)sizeof(sbc_t), (unsigned)sizeof(sbc_frame));
    sbc_t sbc{}; sbc_frame fr{};
    fr.freq = SBC_FREQ_32K; fr.mode = SBC_MODE_DUAL_CHANNEL; fr.bam = SBC_BAM_LOUDNESS; fr.nblocks = 16; fr.nsubbands = 8; fr.bitpool = 25;
    sbc_reset(&sbc);
    int16_t pcm[128]; uint8_t out[112];
    for (int i = 0; i < 128; ++i) pcm[i] = (int16_t)(10000 * sin(i * 0.17));
    printf("size=%u\n", sbc_get_frame_size(&fr)); fflush(stdout);
    int r = sbc_encode(&sbc, pcm, 1, pcm, 1, &fr, out, sizeof out);
    printf("r=%d hdr=%02X %02X %02X\n", r, out[0], out[1], out[2]);
}
