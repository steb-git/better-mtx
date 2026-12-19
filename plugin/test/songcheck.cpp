// songcheck <in.bmtxsong> <out.wav>: decodes a Better MTX song file (psp_import.h) to a 48 kHz 16-bit WAV, for checks.
#include <opus.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) return 1;
    std::vector<uint8_t> b;
    uint8_t chunk[65536];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) b.insert(b.end(), chunk, chunk + n);
    std::fclose(f);
    auto u32 = [&](size_t o) { return *(const uint32_t*)&b[o]; };
    if (b.size() < 36 || std::memcmp(b.data(), "BMTXSONG", 8)) return 1;
    uint32_t skip = u32(20), packets = u32(32);
    uint64_t left = u32(24) | (uint64_t)u32(28) << 32;
    int err;
    OpusDecoder* d = opus_decoder_create(48000, 2, &err);
    std::vector<int16_t> pcm;
    size_t at = 36;
    for (uint32_t p = 0; p < packets && left; ++p) {
        size_t n = b[at] | (size_t)b[at + 1] << 8;
        float x[960 * 2];
        int got = opus_decode_float(d, &b[at + 2], (opus_int32)n, x, 960, 0);
        at += 2 + n;
        int from = 0;
        if (skip) { from = (int)(skip < (uint32_t)got ? skip : got); skip -= from; }
        int take = (int)((uint64_t)(got - from) < left ? got - from : left);
        left -= take;
        for (int i = from * 2; i < (from + take) * 2; ++i) pcm.push_back((int16_t)std::lround(std::fmax(-1.f, std::fmin(1.f, x[i])) * 32767));
    }
    FILE* o = std::fopen(argv[2], "wb");
    uint32_t data = (uint32_t)pcm.size() * 2, riff = 36 + data, fmt = 16, rate = 48000, bps = 192000;
    uint16_t tag = 1, ch = 2, align = 4, bits = 16;
    std::fwrite("RIFF", 1, 4, o); std::fwrite(&riff, 4, 1, o); std::fwrite("WAVEfmt ", 1, 8, o); std::fwrite(&fmt, 4, 1, o);
    std::fwrite(&tag, 2, 1, o); std::fwrite(&ch, 2, 1, o); std::fwrite(&rate, 4, 1, o); std::fwrite(&bps, 4, 1, o);
    std::fwrite(&align, 2, 1, o); std::fwrite(&bits, 2, 1, o); std::fwrite("data", 1, 4, o); std::fwrite(&data, 4, 1, o);
    std::fwrite(pcm.data(), 2, pcm.size(), o);
    std::fclose(o);
    std::printf("%zu samples, %.2f s\n", pcm.size() / 2, pcm.size() / 2 / 48000.0);
    return 0;
}
