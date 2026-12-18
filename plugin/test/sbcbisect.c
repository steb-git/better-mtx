#include <stdio.h>
#include <math.h>
#include "../../third_party/libsbc/src/sbc.c"
int main(void) {
    struct sbc sbc; struct sbc_frame fr = {0};
    fr.freq = SBC_FREQ_32K; fr.mode = SBC_MODE_DUAL_CHANNEL; fr.bam = SBC_BAM_LOUDNESS; fr.nblocks = 16; fr.nsubbands = 8; fr.bitpool = 25;
    sbc_reset(&sbc);
    int16_t pcm[128]; uint8_t out[112];
    for (int i = 0; i < 128; ++i) pcm[i] = (int16_t)(10000 * sin(i * 0.17));
    int16_t sb[2][SBC_MAX_SAMPLES];
    printf("analyze\n"); fflush(stdout);
    analyze(&sbc.estates[0], &fr, pcm, 1, sb[0]);
    analyze(&sbc.estates[1], &fr, pcm, 1, sb[1]);
    printf("encode_frame\n"); fflush(stdout);
    sbc_bits_t bits;
    sbc_setup_bits(&bits, SBC_BITS_WRITE, out + 4, 108);
    encode_frame(&bits, &fr, sb);
    printf("flush\n"); fflush(stdout);
    sbc_flush_bits(&bits);
    printf("header\n"); fflush(stdout);
    sbc_setup_bits(&bits, SBC_BITS_WRITE, out, 4);
    encode_header(&bits, &fr);
    sbc_flush_bits(&bits);
    printf("crc\n"); fflush(stdout);
    put_crc(&fr, out, 112);
    printf("ok %02X %02X %02X\n", out[0], out[1], out[2]);
    return 0;
}
