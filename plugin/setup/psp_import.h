// Console extras (1.4 PSP, 1.5 PS2 / Xbox): read from the player's own disc images of MTX Mototrax for PSP
// (ULUS-10138), PS2 (SLUS-20399) or Xbox. Nothing from the console versions ships with Better MTX; setup reads it from
// the images on the player's PC.
//   * Songs: all three discs have the same 36 songs (the PC's 31 + 5 more), in the same playlist. The PC's Bink copies
//     stop at ~12 kHz; PSP: ATRAC3plus 44.1 kHz, treble to 15.5 kHz; PS2: PlayStation ADPCM 48 kHz, to ~20 kHz and the
//     cleanest; Xbox: Xbox IMA ADPCM 48 kHz, to ~20 kHz but more hiss. Songs come from the best disc given (PS2, then
//     PSP, then Xbox). Each is decoded, (PSP: resampled to 48 kHz) and encoded to Opus at 256 kbps in a Better MTX song
//     file, data\bettermtx-psp\music\<checksum>.bmtxsong: raw Opus packets in our own container, which no media player
//     opens or lists as music. <checksum> is the game's own name for the song (checksum of the file name without
//     folder, the same as its .bik), so the plugin plays it in place of data\streams\music\<checksum>.bik. The folder
//     keeps its 1.4.0 name whatever the disc; source.txt says which disc the songs came from (none = PSP, 1.4.0).
//   * Race tracks (PSP only: they were made for the PSP version and are on no other disc): the 32 "MTX Racing Track"
//     layouts, buildtracks\*.prk in datap.wad (text files of Track Editor pieces the PC also has), copied to
//     data\buildtracks.
//   * Playlist: playlist_tracks (scripts\game\skater\skater_sfx.qb; identical on all three discs), kept as
//     data\bettermtx-psp\playlist.qbs for the qb.pre patch.
// This file is included into setup.cpp's namespace (it uses Say / Fail / Bytes / ParsePre ...).

// (opus.h, <atomic>, <mutex>, <thread>, <commdlg.h>: included at the top of setup.cpp)
#include "psp_block.h"

// A step that takes a while: "├─ ....  label  n of total", redrawn in place until done (plain output: nothing).
void Progress(const char* label, const std::atomic<int>& done, int total) {
    for (;;) {
        const int d = done;
        if (g_fancy) {
            if (!g_section) { std::printf("   " C_DIM "\u2502" C_RESET "\n"); g_section = true; }
            std::printf("\r\x1b[2K   " C_DIM "\u251C\u2500" C_RESET " " C_INFO "%-4s" C_RESET "  " C_BOLD "%-14s" C_RESET "  %d of %d",
                        "work", label, d, total);
            std::fflush(stdout);
        }
        if (d >= total) break;
        Sleep(250);
    }
    if (g_fancy) std::printf("\r\x1b[2K");
}

// ---- disc image ----------------------------------------------------------------------------------------------------
struct IsoImage {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t size = 0;
    ~IsoImage() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    bool Open(const std::string& path) {
        h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        LARGE_INTEGER li{};
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &li)) return false;
        size = (uint64_t)li.QuadPart;
        return size >= 17 * 2048;
    }
    bool Read(uint64_t off, uint32_t n, Bytes& out) const {
        out.resize(n);
        if (off + n > size) return false;
        OVERLAPPED ov{};
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        return n == 0 || (ReadFile(h, out.data(), n, &got, &ov) && got == n);
    }
    // Xbox discs use their own file system (XDVDFS). Its volume descriptor is 32 sectors into the game partition: at the
    // start of a trimmed image, further in on a full dump (in front of it: an empty ISO 9660 header and the video
    // partition).
    bool xdvd = false;
    uint64_t xbase = 0;
    uint32_t xroot = 0, xrootSize = 0;
    bool OpenXdvd() {
        for (uint64_t base : {0ull, 0x18300000ull, 0x2080000ull, 0xFD90000ull}) {
            Bytes vd;
            if (Read(base + 32 * 2048, 2048, vd) && !std::memcmp(vd.data(), "MICROSOFT*XBOX*MEDIA", 20)) {
                xdvd = true;
                xbase = base;
                xroot = *(uint32_t*)&vd[20];
                xrootSize = *(uint32_t*)&vd[24];
                return true;
            }
        }
        return false;
    }
    // A directory is a binary tree of entries: u16 left, u16 right (in dwords), u32 sector, u32 size, u8 attributes
    // (0x10 = folder), u8 name length, name.
    bool FindXdvd(const std::string& path, uint64_t& off, uint32_t& len) const {
        uint32_t sec = xroot, bytes = xrootSize;
        bool dir = true;
        for (size_t at = 0; at < path.size();) {
            size_t end = path.find('/', at);
            if (end == std::string::npos) end = path.size();
            const std::string part = path.substr(at, end - at);
            at = end + 1;
            Bytes t;
            if (!dir || !bytes || bytes > (16u << 20) || !Read(xbase + (uint64_t)sec * 2048, bytes, t)) return false;
            std::vector<uint32_t> todo{0};
            std::vector<bool> seen(t.size() / 4 + 1);
            bool found = false;
            while (!todo.empty() && !found) {
                const uint32_t o = todo.back();
                todo.pop_back();
                const size_t p = (size_t)o * 4;
                if (p + 14 > t.size() || seen[o]) continue;
                seen[o] = true;
                const uint16_t l = *(uint16_t*)&t[p], r = *(uint16_t*)&t[p + 2];
                if (l == 0xFFFF) continue;
                const uint8_t nl = t[p + 13];
                if (p + 14 + nl > t.size()) continue;
                if (nl == part.size() && !_strnicmp((const char*)&t[p + 14], part.c_str(), nl)) {
                    sec = *(uint32_t*)&t[p + 4];
                    bytes = *(uint32_t*)&t[p + 8];
                    dir = (t[p + 12] & 0x10) != 0;
                    found = true;
                }
                if (l) todo.push_back(l);
                if (r) todo.push_back(r);
            }
            if (!found) return false;
        }
        off = xbase + (uint64_t)sec * 2048;
        len = bytes;
        return true;
    }
    // Path lookup ("PSP_GAME/USRDIR/datap.wad"): byte offset and size of the file.
    bool Find(const std::string& path, uint64_t& off, uint32_t& len) const {
        if (xdvd) return FindXdvd(path, off, len);
        Bytes pvd;
        if (!Read(16 * 2048, 2048, pvd) || std::memcmp(&pvd[1], "CD001", 5)) return false;
        uint32_t lba = *(uint32_t*)&pvd[156 + 2], dirSize = *(uint32_t*)&pvd[156 + 10];
        size_t at = 0;
        while (at < path.size()) {
            size_t end = path.find('/', at);
            if (end == std::string::npos) end = path.size();
            const std::string part = path.substr(at, end - at);
            at = end + 1;
            Bytes dir;
            if (dirSize > (16u << 20) || !Read((uint64_t)lba * 2048, dirSize, dir)) return false;
            bool found = false;
            for (size_t i = 0; i < dir.size();) {
                const uint8_t l = dir[i];
                if (l == 0) { i = (i / 2048 + 1) * 2048; continue; }
                if (i + 33 > dir.size() || i + l > dir.size()) break;
                const uint8_t nl = dir[i + 32];
                std::string name((const char*)&dir[i + 33], nl);
                name = name.substr(0, name.find(';'));
                if (nl > 1 && !_stricmp(name.c_str(), part.c_str())) {
                    lba = *(uint32_t*)&dir[i + 2];
                    dirSize = *(uint32_t*)&dir[i + 10];
                    found = true;
                    break;
                }
                i += l;
            }
            if (!found) return false;
        }
        off = (uint64_t)lba * 2048;
        len = dirSize;
        return true;
    }
    bool ReadPath(const std::string& path, Bytes& out) const {
        uint64_t off;
        uint32_t len;
        return Find(path, off, len) && len < (64u << 20) && Read(off, len, out);
    }
};

// A THUG .hed index: u32 offset, u32 size, name (NUL, padded to 4). Names lower-cased, e.g. "\music\at3\afi-thenephilim.at3".
struct HedEntry { uint32_t off, size; std::string name; };
std::vector<HedEntry> ParseHed(const Bytes& h) {
    std::vector<HedEntry> out;
    for (size_t i = 0; i + 9 <= h.size();) {
        const uint32_t off = *(const uint32_t*)&h[i], size = *(const uint32_t*)&h[i + 4];
        size_t e = i + 8;
        while (e < h.size() && h[e]) ++e;
        if (e == i + 8 || e >= h.size()) break;
        std::string name((const char*)&h[i + 8], e - i - 8);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)tolower(c); });
        out.push_back({off, size, name});
        i = (e + 1 + 3) & ~(size_t)3;
    }
    return out;
}

// Which version of MTX Mototrax a disc image is. Songs: PS2 sounds best, then PSP, then Xbox (see the top).
enum class Disc { None, Xbox, Psp, Ps2 };
int SongRank(Disc d) { return d == Disc::Ps2 ? 3 : d == Disc::Psp ? 2 : d == Disc::Xbox ? 1 : 0; }
const char* DiscName(Disc d) { return d == Disc::Ps2 ? "PS2" : d == Disc::Psp ? "PSP" : d == Disc::Xbox ? "Xbox" : "?"; }

// By its files (any region): the game files we read, plus the Track Editor's menu icon, which only MTX has (other
// games on this engine, such as the Tony Hawk's ones, keep their files the same way). id: the disc's product code.
Disc Identify(IsoImage& iso, std::string& id) {
    uint64_t o;
    uint32_t n;
    Bytes b;
    if (iso.Find("PSP_GAME/PARAM.SFO", o, n) && iso.Find("PSP_GAME/USRDIR/Music/musicp.hed", o, n) &&
        iso.Find("PSP_GAME/USRDIR/datap.hed", o, n)) {
        if (iso.ReadPath("PSP_GAME/PARAM.SFO", b) && std::string(b.begin(), b.end()).find("ULUS10138") != std::string::npos) id = "ULUS-10138";
        return Disc::Psp;
    }
    if (iso.ReadPath("SYSTEM.CNF", b) && iso.Find("MUSIC/MUSIC.HED", o, n) && iso.Find("MUSIC/MUSIC.WAD", o, n) &&
        iso.Find("MTX.WAD", o, n)) {
        const std::string cnf(b.begin(), b.end());
        const size_t s = cnf.find(":\\"), e = cnf.find(';', s);
        if (s != std::string::npos && e != std::string::npos && e - s < 20) id = cnf.substr(s + 2, e - s - 2);
        Bytes hed;
        if (!iso.ReadPath("MTX.HED", hed)) return Disc::None;
        const std::string icon = "\\images\\tppmxsprites\\newshell\\menuicons\\icontrackeditor.img.ps2";
        for (const HedEntry& e2 : ParseHed(hed))
            if (e2.name == icon) return Disc::Ps2;
        return Disc::None;
    }
    if (iso.OpenXdvd() && iso.Find("data/streams/pcm/music_pcm.dat", o, n) && iso.Find("data/streams/pcm/music_pcm.wad", o, n) &&
        iso.Find("data/pre/qb.prx", o, n) && iso.Find("data/images/TPPMXSPRITES/NewShell/MenuIcons/IconTrackEditor.img.xbx", o, n))
        return Disc::Xbox;
    return Disc::None;
}

// The game's checksum of a name (THPS: CRC-32 of the lower-cased name, not inverted at the end).
uint32_t QbChecksum(const std::string& s) {
    uint32_t c = 0xFFFFFFFF;
    for (unsigned char ch : s) {
        c ^= (uint8_t)tolower(ch);
        for (int k = 0; k < 8; ++k) c = c & 1 ? (c >> 1) ^ 0xEDB88320 : c >> 1;
    }
    return c;
}

// ---- compiled QB scripts -------------------------------------------------------------------------------------------
// Size of the token at b[i] (with its operands), 0 when unknown or cut off. Same table as tools\qbdis.py.
size_t QbTokenSize(const Bytes& b, size_t i) {
    if (i >= b.size()) return 0;
    const uint8_t t = b[i];
    auto u32 = [&](size_t at) { return at + 4 <= b.size() ? *(const uint32_t*)&b[at] : 0xFFFFFFFFu; };
    size_t n = 1;
    switch (t) {
        case 0x02: case 0x16: case 0x17: case 0x1A: case 0x2E: n = 5; break;
        case 0x1B: case 0x1C: { const uint32_t l = u32(i + 1); if (l > b.size()) return 0; n = 5 + l; break; }
        case 0x1E: n = 13; break;
        case 0x1F: n = 9; break;
        case 0x2B: { size_t k = i + 5; while (k < b.size() && b[k]) ++k; n = k + 1 - i; break; }
        case 0x47: case 0x48: case 0x49: n = 3; break;
        case 0x40: case 0x41: { const uint32_t c = u32(i + 1); if (c > 0x10000) return 0; n = 5 + c * 6; break; }
        default: if (t > 0x49) return 0;
    }
    return i + n <= b.size() ? n : 0;
}

// The "playlist_tracks = [ ... ]" definition: from its name token to the closing bracket.
bool FindPlaylist(const Bytes& b, size_t& from, size_t& to) {
    const uint32_t key = QbChecksum("playlist_tracks");
    bool lineStart = true;
    for (size_t i = 0; i < b.size();) {
        const size_t n = QbTokenSize(b, i);
        if (!n) return false;
        if (lineStart && b[i] == 0x16 && *(const uint32_t*)&b[i + 1] == key && i + 7 <= b.size() && b[i + 5] == 0x07 && b[i + 6] == 0x05) {
            int depth = 0;
            for (size_t k = i + 6; k < b.size();) {
                const size_t m = QbTokenSize(b, k);
                if (!m) return false;
                if (b[k] == 0x05) ++depth;
                if (b[k] == 0x06 && --depth == 0) { from = i; to = k + 1; return true; }
                k += m;
            }
            return false;
        }
        lineStart = b[i] == 0x01 || b[i] == 0x02;
        i += n;
    }
    return false;
}
bool ExtractPlaylist(const Bytes& sfx, Bytes& out) {
    size_t a, z;
    if (!FindPlaylist(sfx, a, z)) return false;
    out.assign(sfx.begin() + a, sfx.begin() + z);
    return out.size() > 64;
}

// ---- song conversion -----------------------------------------------------------------------------------------------
using At3Open_t = void*(__cdecl*)(int, int);
using At3Close_t = void(__cdecl*)(void*);
using At3Decode_t = int(__cdecl*)(void*, const uint8_t*, int, float*, float*, int*);
struct At3Dll { At3Open_t open = nullptr; At3Close_t close = nullptr; At3Decode_t decode = nullptr; };

// 44.1 -> 48 kHz: polyphase windowed sinc (160 / 147), 48 taps, Kaiser beta 9, cut-off 21 kHz.
struct Resampler {
    static constexpr int kUp = 160, kDown = 147, kTaps = 48;
    std::vector<float> table;   // [phase][tap]
    Resampler() {
        table.resize(kUp * kTaps);
        auto bessel0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        const double beta = 9.0, fc = 21000.0 / 44100.0, pi = 3.14159265358979323846;
        for (int p = 0; p < kUp; ++p) {
            const double frac = (double)p / kUp;
            double sum = 0;
            for (int k = 0; k < kTaps; ++k) {
                const double x = (k - (kTaps / 2 - 1)) - frac;   // distance from the output point, in input samples
                const double sinc = std::fabs(x) < 1e-9 ? 2 * fc : std::sin(2 * pi * fc * x) / (pi * x);
                const double r = x / (kTaps / 2.0);
                const double win = std::fabs(r) >= 1 ? 0 : bessel0(beta * std::sqrt(1 - r * r)) / bessel0(beta);
                table[p * kTaps + k] = (float)(sinc * win);
                sum += sinc * win;
            }
            for (int k = 0; k < kTaps; ++k) table[p * kTaps + k] = (float)(table[p * kTaps + k] / sum);
        }
    }
    // in: interleaved stereo at 44.1 kHz; out: interleaved stereo at 48 kHz, (n * 160 / 147) frames.
    void Run(const std::vector<float>& in, std::vector<float>& out) const {
        const int64_t n = (int64_t)in.size() / 2, m = n * kUp / kDown;
        out.assign((size_t)m * 2, 0.0f);
        for (int64_t o = 0; o < m; ++o) {
            const int64_t pos = o * kDown;
            const int64_t i = pos / kUp;
            const int p = (int)(pos % kUp);
            const float* h = &table[p * kTaps];
            float l = 0, r = 0;
            for (int k = 0; k < kTaps; ++k) {
                const int64_t s = i + k - (kTaps / 2 - 1);
                if (s < 0 || s >= n) continue;
                l += h[k] * in[(size_t)s * 2];
                r += h[k] * in[(size_t)s * 2 + 1];
            }
            out[(size_t)o * 2] = l;
            out[(size_t)o * 2 + 1] = r;
        }
    }
};

// Better MTX song file (.bmtxsong), little endian:
//   "BMTXSONG" | u32 version 1 | u32 channels 2 | u32 rate 48000 | u32 pre-skip | u64 samples (per channel, after
//   the pre-skip) | u32 packets | then per packet: u16 bytes, Opus packet (20 ms, 960 samples per channel).
constexpr int kSongFrame = 960;

// 48 kHz interleaved stereo -> .bmtxsong (s48 is padded in place). Returns "" or what went wrong.
std::string EncodeSong(std::vector<float>& s48, const std::string& outPath) {
    int err = 0;
    OpusEncoder* enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &err);
    if (!enc || err != OPUS_OK) return "Opus encoder could not start";
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(256000));
    opus_encoder_ctl(enc, OPUS_SET_VBR(1));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(10));
    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    opus_int32 lookahead = 0;
    opus_encoder_ctl(enc, OPUS_GET_LOOKAHEAD(&lookahead));
    const uint64_t samples = s48.size() / 2;
    // pre-skip worth of silence is not needed: the decoder drops the first <lookahead> samples it outputs
    const size_t need = (size_t)(samples + lookahead + kSongFrame - 1) / kSongFrame * kSongFrame;
    s48.resize(need * 2, 0.0f);
    Bytes out;
    auto put32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) out.push_back((uint8_t)(v >> (8 * k))); };
    out.insert(out.end(), {'B', 'M', 'T', 'X', 'S', 'O', 'N', 'G'});
    put32(1); put32(2); put32(48000); put32((uint32_t)lookahead);
    put32((uint32_t)samples); put32((uint32_t)(samples >> 32));
    put32((uint32_t)(need / kSongFrame));
    uint8_t pkt[4000];
    for (size_t f = 0; f < need; f += kSongFrame) {
        const opus_int32 n = opus_encode_float(enc, &s48[f * 2], kSongFrame, pkt, sizeof pkt);
        if (n < 0) { opus_encoder_destroy(enc); return "Opus encoding failed"; }
        out.push_back((uint8_t)n);
        out.push_back((uint8_t)(n >> 8));
        out.insert(out.end(), pkt, pkt + n);
    }
    opus_encoder_destroy(enc);
    return WriteFileAll(outPath, out) ? "" : "could not write " + outPath;
}

// Drops the digital silence after the end (the consoles pad their last block with it).
void TrimSilence(std::vector<float>& s) {
    size_t n = s.size() / 2;
    while (n && s[n * 2 - 2] == 0.0f && s[n * 2 - 1] == 0.0f) --n;
    s.resize(n * 2);
}

// PS2: headerless PlayStation ADPCM, 48 kHz stereo. 16-byte frames (byte 0: filter << 4 | shift, byte 1: flags, then
// 28 4-bit samples). The channels alternate in 0x18000-byte blocks, left first; the file ends wherever the music ends,
// so the last block of either channel can be short. Each channel's first frame is all zeros.
constexpr size_t kPs2Block = 0x18000;
std::string ConvertPs2Song(const Bytes& d, const std::string& outPath) {
    if (d.size() < 2 * kPs2Block) return "too short";
    for (size_t k = 0; k < 16; ++k)
        if (d[k] || d[kPs2Block + k]) return "unexpected format";
    static const int f0[5] = {0, 60, 115, 98, 122}, f1[5] = {0, 0, -52, -55, -60};
    size_t frames[2] = {};
    for (int c = 0; c < 2; ++c)
        for (size_t b = c * kPs2Block; b < d.size(); b += 2 * kPs2Block) frames[c] += (std::min(b + kPs2Block, d.size()) - b) / 16;
    const size_t n = std::max(frames[0], frames[1]) * 28;
    std::vector<float> s;
    s.reserve(n * 2 + 4096);   // + EncodeSong's padding without a second copy
    s.assign(n * 2, 0.0f);
    for (int c = 0; c < 2; ++c) {
        int s1 = 0, s2 = 0;
        size_t o = (size_t)c;
        for (size_t b = c * kPs2Block; b < d.size(); b += 2 * kPs2Block) {
            const size_t end = std::min(b + kPs2Block, d.size());
            for (size_t p = b; p + 16 <= end; p += 16) {
                const int shift = d[p] & 15, filt = std::min(d[p] >> 4, 4);
                for (int k = 2; k < 16; ++k) {
                    for (int nib : {d[p + k] & 15, d[p + k] >> 4}) {
                        const int v = nib >= 8 ? nib - 16 : nib;
                        int x = ((v * 4096) >> shift) + ((s1 * f0[filt] + s2 * f1[filt] + 32) >> 6);
                        x = std::clamp(x, -32768, 32767);
                        s2 = s1;
                        s1 = x;
                        s[o] = x / 32768.0f;
                        o += 2;
                    }
                }
            }
        }
    }
    TrimSilence(s);
    return EncodeSong(s, outPath);
}

// Xbox: RIFF WAV, format 0x69 (Xbox IMA ADPCM), 48 kHz stereo. Blocks of 36 bytes per channel: a 4-byte header per
// channel (s16 sample, u8 step index, pad), then 8 rounds of 4 bytes per channel = 64 samples per channel (the header
// sample only seeds the decoder; ffmpeg outputs it as a 65th sample, which plays the song 1.6 % slow).
std::string ConvertXboxSong(const Bytes& riff, const std::string& outPath) {
    if (riff.size() < 12 || std::memcmp(riff.data(), "RIFF", 4) || std::memcmp(&riff[8], "WAVE", 4)) return "not a RIFF WAVE file";
    int tag = 0, channels = 0, rate = 0, align = 0;
    const uint8_t* data = nullptr;
    uint32_t dataLen = 0;
    for (size_t i = 12; i + 8 <= riff.size();) {
        uint32_t len = *(const uint32_t*)&riff[i + 4];
        const uint8_t* c = &riff[i + 8];
        if (!std::memcmp(&riff[i], "data", 4)) len = (uint32_t)std::min<size_t>(len, riff.size() - i - 8);
        if (i + 8 + len > riff.size()) break;
        if (!std::memcmp(&riff[i], "fmt ", 4) && len >= 16) {
            tag = *(const uint16_t*)c;
            channels = *(const uint16_t*)(c + 2);
            rate = (int)*(const uint32_t*)(c + 4);
            align = *(const uint16_t*)(c + 12);
        } else if (!std::memcmp(&riff[i], "data", 4)) {
            data = c;
            dataLen = len;
        }
        i += 8 + len + (len & 1);
    }
    if (tag != 0x69 || channels != 2 || rate != 48000 || align != 72 || !data) return "unexpected format";
    static const int steps[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
        73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
        724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
        4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385,
        24623, 27086, 29794, 32767};
    static const int moves[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    const size_t blocks = dataLen / 72;
    std::vector<float> s;
    s.reserve(blocks * 128 + 4096);
    s.assign(blocks * 128, 0.0f);
    for (size_t b = 0; b < blocks; ++b) {
        const uint8_t* q = data + b * 72;
        for (int c = 0; c < 2; ++c) {
            int pred = *(const int16_t*)(q + 4 * c), idx = std::min<int>(q[4 * c + 2], 88);
            size_t o = b * 128 + c;
            for (int k = 0; k < 8; ++k) {
                const uint8_t* w = q + 8 + (k * 2 + c) * 4;
                for (int j = 0; j < 4; ++j) {
                    for (int nib : {w[j] & 15, w[j] >> 4}) {
                        const int step = steps[idx];
                        int diff = step >> 3;
                        if (nib & 1) diff += step >> 2;
                        if (nib & 2) diff += step >> 1;
                        if (nib & 4) diff += step;
                        pred = std::clamp(nib & 8 ? pred - diff : pred + diff, -32768, 32767);
                        idx = std::clamp(idx + moves[nib & 7], 0, 88);
                        s[o] = pred / 32768.0f;
                        o += 2;
                    }
                }
            }
        }
    }
    TrimSilence(s);
    return EncodeSong(s, outPath);
}

// One .at3 (RIFF) -> .bmtxsong. Returns "" or what went wrong.
std::string ConvertSong(const At3Dll& at3, const Resampler& rs, const Bytes& riff, const std::string& outPath) {
    if (riff.size() < 12 || std::memcmp(riff.data(), "RIFF", 4) || std::memcmp(&riff[8], "WAVE", 4)) return "not a RIFF WAVE file";
    int channels = 0, rate = 0, align = 0;
    uint32_t total = 0, skip = 0;
    const uint8_t* data = nullptr;
    uint32_t dataLen = 0;
    for (size_t i = 12; i + 8 <= riff.size();) {
        const uint32_t len = *(const uint32_t*)&riff[i + 4];
        const uint8_t* c = &riff[i + 8];
        if (i + 8 + len > riff.size()) break;
        if (!std::memcmp(&riff[i], "fmt ", 4) && len >= 16) {
            channels = *(const uint16_t*)(c + 2);
            rate = (int)*(const uint32_t*)(c + 4);
            align = *(const uint16_t*)(c + 12);
        } else if (!std::memcmp(&riff[i], "fact", 4) && len >= 8) {
            total = *(const uint32_t*)c;
            skip = *(const uint32_t*)(c + 4);
        } else if (!std::memcmp(&riff[i], "data", 4)) {
            data = c;
            dataLen = len;
        }
        i += 8 + len + (len & 1);
    }
    if (channels != 2 || rate != 44100 || align <= 0 || !data) return "unexpected format";
    // decode
    void* dec = at3.open(channels, align);
    if (!dec) return "decoder could not start";
    std::vector<float> pcm;
    pcm.reserve((size_t)dataLen / align * 2048 * 2);
    float l[2048], r[2048];
    for (uint32_t at = 0; at + (uint32_t)align <= dataLen; at += align) {
        int n = 0;
        if (at3.decode(dec, data + at, align, l, r, &n) < 0) n = 2048, std::memset(l, 0, sizeof l), std::memset(r, 0, sizeof r);
        for (int k = 0; k < n; ++k) { pcm.push_back(l[k]); pcm.push_back(r[k]); }
    }
    at3.close(dec);
    // trim the encoder delay and the padding at the end (fact chunk: samples, delay)
    const size_t frames = pcm.size() / 2;
    const size_t from = std::min<size_t>(skip, frames), count = total ? std::min<size_t>(total, frames - from) : frames - from;
    pcm.erase(pcm.begin(), pcm.begin() + from * 2);
    pcm.resize(count * 2);
    std::vector<float> s48;
    rs.Run(pcm, s48);
    pcm.clear();
    pcm.shrink_to_fit();
    return EncodeSong(s48, outPath);
}

// ---- the import ----------------------------------------------------------------------------------------------------
std::string PspDir(const std::string& game) { return game + "\\data\\bettermtx-psp"; }
bool HasPspContent(const std::string& game) { return Exists(PspDir(game) + "\\playlist.qbs"); }
bool HasPspTracks(const std::string& game) {
    for (const char* t : kPspTrackFiles)
        if (!Exists(game + "\\data\\buildtracks\\" + t)) return false;
    return true;
}
// The disc the imported songs came from (None: no songs; no source.txt: a 1.4.0 import, PSP).
Disc SongSource(const std::string& game) {
    if (!HasPspContent(game)) return Disc::None;
    Bytes b;
    ReadFileAll(PspDir(game) + "\\source.txt", b);
    const std::string s(b.begin(), b.end());
    return s.rfind("PS2", 0) == 0 ? Disc::Ps2 : s.rfind("Xbox", 0) == 0 ? Disc::Xbox : Disc::Psp;
}

void RemovePspContent(const std::string& game, bool quiet = false);
std::string PspMarker(const std::string& qbPath);

int DeleteSongs(const std::string& folder) {
    int n = 0;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((folder + "\\*.bmtxsong").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do n += DeleteFileA((folder + "\\" + fd.cFileName).c_str()) ? 1 : 0; while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    return n;
}

struct DiscImage { std::string path, file, id; Disc kind = Disc::None; IsoImage iso; };

// A file inside a .hed/.wad pair on the disc.
bool ReadWadFile(const IsoImage& iso, const char* hed, const char* wad, const std::string& name, Bytes& out) {
    Bytes h;
    uint64_t wo = 0;
    uint32_t wl = 0;
    if (!iso.ReadPath(hed, h) || !iso.Find(wad, wo, wl)) return false;
    for (const HedEntry& e : ParseHed(h))
        if (e.name == name) return e.off + (uint64_t)e.size <= wl && iso.Read(wo + e.off, e.size, out);
    return false;
}

// playlist_tracks from the disc's scripts\game\skater\skater_sfx.qb (the same on all three discs).
bool DiscPlaylist(const DiscImage& d, Bytes& playlist) {
    Bytes sfx;
    if (d.kind == Disc::Ps2) {
        ReadWadFile(d.iso, "MTX.HED", "MTX.WAD", "\\scripts\\game\\skater\\skater_sfx.qb", sfx);   // loose on PS2
    } else {
        Bytes pre;
        if (d.kind == Disc::Xbox) d.iso.ReadPath("data/pre/qb.prx", pre);
        else ReadWadFile(d.iso, "PSP_GAME/USRDIR/datap.hed", "PSP_GAME/USRDIR/datap.wad", "\\pre\\qb.pre", pre);
        uint16_t ver = 0;
        std::vector<PreEntry> es;
        if (pre.empty() || !ParsePre(pre, ver, es)) return false;
        for (auto& e : es)
            if (EndsWith(e.name, "\\skater_sfx.qb")) sfx = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
    }
    return !sfx.empty() && ExtractPlaylist(sfx, playlist);
}

// The songs on a disc: where each is, and the game's name for it (the checksum its .bik is named after).
struct SongJob { uint64_t off; uint32_t size, name; std::string label; };
bool DiscSongs(const DiscImage& d, std::vector<SongJob>& jobs) {
    if (d.kind == Disc::Xbox) {   // music_pcm.dat: u32 count, then (checksum, offset, size) per song
        Bytes dat;
        uint64_t wo = 0;
        uint32_t wl = 0;
        if (!d.iso.ReadPath("data/streams/pcm/music_pcm.dat", dat) || dat.size() < 4 ||
            !d.iso.Find("data/streams/pcm/music_pcm.wad", wo, wl))
            return false;
        const uint32_t n = *(uint32_t*)&dat[0];
        if (n > 200 || 4 + n * 12 > dat.size()) return false;
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t* e = (const uint32_t*)&dat[4 + i * 12];
            if (e[1] + (uint64_t)e[2] > wl) return false;
            char label[16];
            std::snprintf(label, sizeof label, "%08x", e[0]);
            jobs.push_back({wo + e[1], e[2], e[0], label});
        }
        return n > 0;
    }
    const bool ps2 = d.kind == Disc::Ps2;
    Bytes h;
    uint64_t wo = 0;
    uint32_t wl = 0;
    if (!d.iso.ReadPath(ps2 ? "MUSIC/MUSIC.HED" : "PSP_GAME/USRDIR/Music/musicp.hed", h) ||
        !d.iso.Find(ps2 ? "MUSIC/MUSIC.WAD" : "PSP_GAME/USRDIR/Music/musicp.wad", wo, wl))
        return false;
    for (const HedEntry& e : ParseHed(h)) {
        if (ps2 ? e.name.rfind("\\music\\vag\\", 0) != 0 : !EndsWith(e.name, ".at3")) continue;
        if (e.off + (uint64_t)e.size > wl) return false;
        std::string base = e.name.substr(e.name.find_last_of('\\') + 1);
        if (!ps2) base.resize(base.size() - 4);
        jobs.push_back({wo + e.off, e.size, QbChecksum(base), base});
    }
    return !jobs.empty();
}

// All songs from one disc, into music.new first: a failure leaves the songs that were there.
bool ImportSongs(const std::string& game, const std::string& self, const DiscImage& d) {
    Bytes playlist;
    std::vector<SongJob> songs;
    if (!DiscPlaylist(d, playlist)) { Fail("the %s version's playlist was not found on %s", DiscName(d.kind), d.file.c_str()); return false; }
    if (!DiscSongs(d, songs)) { Fail("the %s version's songs were not found on %s", DiscName(d.kind), d.file.c_str()); return false; }
    HMODULE dll = nullptr;
    At3Dll at3;
    if (d.kind == Disc::Psp) {
        dll = LoadLibraryA((self + "\\BetterMTX-at3.dll").c_str());
        if (dll) {
            at3.open = (At3Open_t)GetProcAddress(dll, "bmtx_at3p_open");
            at3.close = (At3Close_t)GetProcAddress(dll, "bmtx_at3p_close");
            at3.decode = (At3Decode_t)GetProcAddress(dll, "bmtx_at3p_decode");
        }
        if (!at3.open || !at3.close || !at3.decode) {
            if (dll) FreeLibrary(dll);
            Fail("BetterMTX-at3.dll is missing next to setup; copy it from the Better MTX zip");
            return false;
        }
    }
    const std::string dir = PspDir(game), tmp = dir + "\\music.new", music = dir + "\\music";
    const bool had = HasPspContent(game);
    CreateDirectoryA((game + "\\data").c_str(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
    DeleteSongs(tmp);
    CreateDirectoryA(tmp.c_str(), nullptr);

    const Resampler rs;
    std::atomic<int> next{0}, done{0}, failed{0};
    std::mutex errLock;
    std::string firstErr;
    auto work = [&] {
        for (int i; (i = next++) < (int)songs.size();) {
            const SongJob& j = songs[i];
            char name[32];
            std::snprintf(name, sizeof name, "%08x.bmtxsong", j.name);
            const std::string out = tmp + "\\" + name;
            Bytes raw;
            std::string err = !d.iso.Read(j.off, j.size, raw) ? "could not read it"
                            : d.kind == Disc::Ps2 ? ConvertPs2Song(raw, out)
                            : d.kind == Disc::Xbox ? ConvertXboxSong(raw, out)
                            : ConvertSong(at3, rs, raw, out);
            if (!err.empty()) {
                ++failed;
                std::lock_guard<std::mutex> l(errLock);
                if (firstErr.empty()) firstErr = j.label + ": " + err;
            }
            ++done;
        }
    };
    // ~200 MB per song in flight (a 32-bit program): at most 4 at once
    const int threads = (int)std::max(1u, std::min(std::thread::hardware_concurrency(), 4u));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(work);
    Progress("songs", done, (int)songs.size());
    for (auto& t : pool) t.join();
    if (dll) FreeLibrary(dll);
    auto undo = [&] {
        DeleteSongs(tmp);
        RemoveDirectoryA(tmp.c_str());
        if (!had) RemovePspContent(game, true);
    };
    if (failed) { Fail("%d of %d songs could not be converted (%s)", (int)failed, (int)songs.size(), firstErr.c_str()); undo(); return false; }
    // swap in the new songs
    DeleteSongs(music);
    RemoveDirectoryA(music.c_str());
    if (!MoveFileExA(tmp.c_str(), music.c_str(), MOVEFILE_WRITE_THROUGH)) {
        Fail("could not move the new songs into %s: %s", music.c_str(), ErrText(GetLastError()).c_str());
        undo();
        return false;
    }
    const std::string src = DiscName(d.kind);
    if (!WriteFileAll(dir + "\\playlist.qbs", playlist) || !WriteFileAll(dir + "\\source.txt", Bytes(src.begin(), src.end()))) {
        Fail("could not write %s\\playlist.qbs", dir.c_str());
        RemovePspContent(game, true);
        return false;
    }
    Say("  songs: %d songs from the %s disc converted to Better MTX song files (Opus, 256 kbps)", (int)songs.size(), src.c_str());
    return true;
}

// The 32 race tracks (PSP only) into data\buildtracks.
bool ImportTracks(const std::string& game, const DiscImage& d) {
    Bytes h;
    uint64_t wo = 0;
    uint32_t wl = 0;
    if (!d.iso.ReadPath("PSP_GAME/USRDIR/datap.hed", h) || !d.iso.Find("PSP_GAME/USRDIR/datap.wad", wo, wl)) {
        Fail("the PSP version's race tracks were not found on %s", d.file.c_str());
        return false;
    }
    CreateDirectoryA((game + "\\data").c_str(), nullptr);
    CreateDirectoryA((game + "\\data\\buildtracks").c_str(), nullptr);
    int tracks = 0;
    for (const HedEntry& e : ParseHed(h)) {
        if (e.name.rfind("\\buildtracks\\", 0) != 0 || !EndsWith(e.name, ".prk")) continue;
        Bytes prk;
        if (d.iso.Read(wo + e.off, e.size, prk) && WriteFileAll(game + "\\data\\buildtracks\\" + e.name.substr(13), prk)) ++tracks;
    }
    if (tracks < 32 || !HasPspTracks(game)) {
        Fail("only %d of the 32 race tracks could be copied", tracks);
        for (const char* t : kPspTrackFiles) DeleteFileA((game + "\\data\\buildtracks\\" + t).c_str());
        RemoveDirectoryA((game + "\\data\\buildtracks").c_str());   // only if empty
        return false;
    }
    Say("  race tracks: %d MTX Racing Track layouts added", tracks);
    return true;
}

// Reads the disc images (any of PSP / PS2 / Xbox, any number) and adds what they bring: the songs from the best one
// (unless the game already has them from one as good), the race tracks from the PSP one. self: setup's folder (for
// BetterMTX-at3.dll). Returns false when something failed.
bool ImportDiscs(const std::string& game, const std::string& self, const std::vector<std::string>& paths) {
    Say("Adding the console versions' extras");
    std::vector<std::unique_ptr<DiscImage>> discs;
    bool bad = false;
    for (const std::string& p : paths) {
        auto d = std::make_unique<DiscImage>();
        d->path = p;
        d->file = p.substr(p.find_last_of("\\/") + 1);
        if (!d->iso.Open(p)) { Fail("could not open the disc image %s", p.c_str()); bad = true; continue; }
        d->kind = Identify(d->iso, d->id);
        if (d->kind == Disc::None) { Fail("%s is not a disc image of MTX Mototrax for PSP, PS2 or Xbox", d->file.c_str()); bad = true; continue; }
        Say("  disc: %s: MTX Mototrax for %s%s%s%s", d->file.c_str(), DiscName(d->kind), d->id.empty() ? "" : " (",
            d->id.c_str(), d->id.empty() ? "" : ")");
        discs.push_back(std::move(d));
    }
    if (bad || discs.empty()) return false;
    const DiscImage* best = nullptr;
    const DiscImage* psp = nullptr;
    for (auto& d : discs) {
        if (!best || SongRank(d->kind) > SongRank(best->kind)) best = d.get();
        if (d->kind == Disc::Psp && !psp) psp = d.get();
    }
    const Disc have = SongSource(game);
    if (SongRank(best->kind) > SongRank(have)) {
        if (!ImportSongs(game, self, *best)) return false;
    } else {
        Say("  songs: already from the %s disc%s, kept", DiscName(have), have == Disc::Ps2 ? " (the best-sounding copies)" : "");
    }
    if (HasPspTracks(game)) {
        if (psp) Say("  race tracks: already added");
    } else if (psp) {
        if (!ImportTracks(game, *psp)) return false;
        DeleteFileA(PspMarker(game + "\\data\\pre\\qb.pre").c_str());   // the qb.pre layer gets the track menu now
    } else {
        Say("  race tracks: only on the PSP disc, so not added (add your PSP disc image later to get them)");
    }
    return true;
}

// ---- the qb.pre layer ----------------------------------------------------------------------------------------------
// Applied on top of setup's own patch whenever imported songs are in the game folder: the console playlist, and with
// the PSP race tracks also their Track Editor list and the Exhibition item. The result's hash goes to qb.pre.mtxe-psp,
// so a rerun sees "already applied" and uninstall knows the file as ours (adding the tracks later deletes the marker,
// so the layer is applied again with them).
std::string PspMarker(const std::string& qbPath) { return qbPath + ".mtxe-psp"; }

template <size_t N> bool Contains(const Bytes& b, const unsigned char (&s)[N]) {
    return std::search(b.begin(), b.end(), s, s + N) != b.end();
}
template <size_t N> size_t Count(const Bytes& b, const unsigned char (&s)[N]) {
    size_t n = 0;
    for (auto it = b.begin(); (it = std::search(it, b.end(), s, s + N)) != b.end(); ++it) ++n;
    return n;
}
template <size_t A, size_t B> void ReplaceOnce(Bytes& b, const unsigned char (&from)[A], const unsigned char (&to)[B]) {
    auto it = std::search(b.begin(), b.end(), from, from + A);
    const size_t at = (size_t)(it - b.begin());
    b.erase(b.begin() + at, b.begin() + at + A);
    b.insert(b.begin() + at, to, to + B);
}

void ApplyPspLayer(const std::string& game) {
    const std::string path = game + "\\data\\pre\\qb.pre", marker = PspMarker(path);
    Bytes b, playlist;
    if (!ReadFileAll(path, b)) { Fail("cannot read data\\pre\\qb.pre"); return; }
    if (!ReadFileAll(PspDir(game) + "\\playlist.qbs", playlist) || playlist.size() < 64) { Fail("the console playlist is missing; add the console extras again"); return; }
    const bool tracks = HasPspTracks(game);
    const char* what = tracks ? "console playlist and PSP track menu" : "console playlist";
    if (Exists(marker)) {
        Bytes m;
        if (ReadFileAll(marker, m) && std::string(m.begin(), m.end()) == Sha256(b)) { Say("  qb.pre: %s already applied", what); return; }
    }
    uint16_t ver;
    std::vector<PreEntry> es;
    if (!ParsePre(b, ver, es)) { Fail("qb.pre could not be read"); return; }
    int te = 0, menu = 0, sfx = 0;
    for (auto& e : es) {
        const bool isTe = EndsWith(e.name, "\\trackeditor.qb"), isMain = EndsWith(e.name, "\\motoxmenusmain.qb"),
                   isSfx = EndsWith(e.name, "\\skater_sfx.qb");
        if (!isSfx && (!tracks || (!isTe && !isMain))) continue;
        Bytes d = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
        bool changed = false;
        if (isTe) {
            if (Contains(d, kPspForeachNew)) te = 1;
            else if (Count(d, kPspForeachOld) == 1 && Count(d, kPspTitleOld) == 1 && !d.empty() && d.back() == 0) {
                ReplaceOnce(d, kPspForeachOld, kPspForeachNew);
                ReplaceOnce(d, kPspTitleOld, kPspTitleNew);
                d.insert(d.end() - 1, kPspListDef, kPspListDef + sizeof kPspListDef);
                te = changed = true;
            }
        } else if (isMain) {
            if (Contains(d, kPspExhItem)) menu = 1;
            else {
                auto s = std::search(d.begin(), d.end(), kPspExhScript, kPspExhScript + sizeof kPspExhScript);
                auto a = s == d.end() ? d.end() : std::search(s, d.end(), kPspExhAnchor, kPspExhAnchor + sizeof kPspExhAnchor);
                if (a != d.end() && a - s < 0x400) {
                    d.insert(a, kPspExhItem, kPspExhItem + sizeof kPspExhItem);
                    menu = changed = true;
                }
            }
        } else {
            size_t from, to;
            if (FindPlaylist(d, from, to)) {
                if (to - from != playlist.size() || !std::equal(playlist.begin(), playlist.end(), d.begin() + from)) {
                    d.erase(d.begin() + from, d.begin() + to);
                    d.insert(d.begin() + from, playlist.begin(), playlist.end());
                    changed = true;
                }
                sfx = 1;
            }
        }
        if (changed) { e.raw = d; e.size = (uint32_t)d.size(); e.csize = 0; }
    }
    if ((tracks && (!te || !menu)) || !sfx) {
        Say("  qb.pre: this version's %s was not recognised; %s skipped", !sfx ? "playlist" : !te ? "Track Editor" : "Exhibition menu",
            !sfx ? "console playlist" : "PSP track menu");
        return;
    }
    Bytes out = BuildPre(ver, es);
    uint16_t v2;
    std::vector<PreEntry> chk;
    if (!ParsePre(out, v2, chk) || chk.size() != es.size()) { Fail("qb.pre result failed verification; left unchanged"); return; }
    if (!Exists(path + ".mtxe-backup") && !Backup(path, b)) return;
    if (out != b && !WriteFileAll(path, out)) { Fail("cannot write qb.pre: %s", ErrText(g_lastErr).c_str()); return; }
    const std::string hs = Sha256(out);
    if (!WriteFileAll(marker, Bytes(hs.begin(), hs.end()))) { Fail("could not write %s", marker.c_str()); return; }
    if (out == b) Say("  qb.pre: %s already applied", what);
    else Say(tracks ? "  qb.pre: Exhibition > MTX Racing Track and the console playlist added" : "  qb.pre: the console playlist added (36 songs)");
}

// Uninstall: the songs, playlist and the race tracks the import added (other files in data\buildtracks stay).
void RemovePspContent(const std::string& game, bool quiet) {
    const std::string dir = PspDir(game);
    if (!Exists(dir)) return;
    const int songs = DeleteSongs(dir + "\\music");
    DeleteSongs(dir + "\\music.new");   // left by an import that was cut off
    int tracks = 0;
    for (const char* t : kPspTrackFiles) tracks += DeleteFileA((game + "\\data\\buildtracks\\" + t).c_str()) ? 1 : 0;
    DeleteFileA((dir + "\\playlist.qbs").c_str());
    DeleteFileA((dir + "\\source.txt").c_str());
    RemoveDirectoryA((dir + "\\music").c_str());
    RemoveDirectoryA((dir + "\\music.new").c_str());
    RemoveDirectoryA(dir.c_str());
    RemoveDirectoryA((game + "\\data\\buildtracks").c_str());   // only if empty
    if (!quiet) Say("  console extras: removed (%d songs, %d race tracks)", songs, tracks);
}

// ---- asking for the disc images --------------------------------------------------------------------------------------
std::vector<std::string> PickIsos() {
    std::vector<char> buf(32768, 0);
    OPENFILENAMEA o{sizeof o};
    o.lpstrFilter = "Disc images (*.iso)\0*.iso\0All files\0*.*\0";
    o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size();
    o.lpstrTitle = "Your disc image(s) of MTX Mototrax for PS2, Xbox or PSP (Ctrl+click to pick more than one)";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    std::vector<std::string> out;
    if (!GetOpenFileNameA(&o)) return out;
    // one file: its full path; several: the folder, then each name (NUL separated, ends with two NULs)
    const std::string first = buf.data();
    for (const char* p = buf.data() + first.size() + 1; *p; p += std::strlen(p) + 1) out.push_back(first + "\\" + p);
    if (out.empty()) out.push_back(first);
    return out;
}

bool AskYes() {
    std::fflush(stdout);
    char line[16] = {};
    const bool yes = std::fgets(line, sizeof line, stdin) && (line[0] == 'y' || line[0] == 'Y');
    if (!yes) std::printf(g_fancy ? "\n" : "");
    return yes;
}

void PromptBox(const char* title, const std::vector<std::string>& lines, const char* question) {
    CloseSection();
    if (g_fancy) {
        std::printf("\n   " C_BOLD "%s" C_RESET C_DIM "  (optional)" C_RESET "\n   " C_DIM "\u2502" C_RESET "\n", title);
        for (const std::string& l : lines) std::printf("   " C_DIM "\u2502" C_RESET "  %s\n", l.c_str());
        std::printf("   " C_DIM "\u2502" C_RESET "\n   " C_DIM "\u2570\u2500" C_RESET " %s " C_DIM "[y/N]" C_RESET " ", question);
    } else {
        std::printf("\n%s (optional)\n", title);
        for (const std::string& l : lines) std::printf("  %s\n", l.c_str());
        std::printf("%s [y/N] ", question);
    }
}

// After the install: add the console extras (images given with /disc:<file>, or asked for). Asks while something is
// still to be had: no songs yet, songs not from the PS2 (the best copies), or no race tracks.
void ConsoleStep(const std::string& game, const std::string& self, std::vector<std::string> isos) {
    if (isos.empty()) {
        const Disc have = SongSource(game);
        const bool tracks = HasPspTracks(game);
        if (g_quiet || (have == Disc::Ps2 && tracks)) return;
        if (have == Disc::None) {
            PromptBox("Console extras", {
                "MTX Mototrax for PS2, Xbox and PSP has 5 songs the PC version lacks, and",
                "better-sounding copies of the other 31. The PSP version also has 32 extra",
                "race tracks. Better MTX can add them from your own disc image (.iso) of any",
                "of them. Nothing is downloaded.",
                "",
                "  PS2   all 36 songs, the best-sounding copies",
                "  PSP   all 36 songs, and the 32 race tracks",
                "  Xbox  all 36 songs (a little more hiss than the PS2 and PSP copies)",
                "",
                "The race tracks were made for the PSP version and are only on its disc: a PS2",
                "or Xbox image alone works too, you just get the songs without the tracks. You",
                "can pick more than one image (PS2 + PSP: the PS2 songs and the PSP tracks),",
                "now or later by running setup again."}, "Add them now?");
        } else {
            std::vector<std::string> l;
            l.push_back(std::string("The songs from your ") + DiscName(have) + " disc image are in" + (tracks ? ", and the 32 race tracks." : "."));
            if (have != Disc::Ps2) l.push_back("A PS2 disc image would give the best-sounding copies of the songs.");
            if (!tracks) l.push_back("The 32 race tracks are only on the PSP disc: add a PSP image to get them.");
            PromptBox("Console extras", l, "Add a disc image now?");
        }
        if (!AskYes()) return;
        isos = PickIsos();
        std::printf("\n");
        if (isos.empty()) {
            Say("Console extras");
            Say("  console extras: skipped (no disc image chosen); run setup again to add them");
            return;
        }
    }
    ImportDiscs(game, self, isos);
    if (HasPspContent(game)) ApplyPspLayer(game);
}
