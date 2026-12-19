// PSP import (1.4): the PSP version's extras, read from the player's own disc image of MTX Mototrax for PSP
// (ULUS-10138). Nothing from the PSP version ships with Better MTX; setup reads it from the image on the player's PC.
//   * Songs: Music\musicp.wad (index musicp.hed) holds the soundtrack as ATRAC3plus (.at3, RIFF, 44.1 kHz, 128 kbps):
//     the 31 songs the PC also has (better copies: treble to ~16.7 kHz, the PC's Bink copies stop at ~13.7 kHz) and 5
//     more. Each is decoded (BetterMTX-at3.dll), resampled to 48 kHz and encoded to Opus at 256 kbps in a Better MTX
//     song file, data\bettermtx-psp\music\<checksum>.bmtxsong: raw Opus packets in our own container, which no media
//     player opens or lists as music. <checksum> is the game's own name for the song (checksum of the file name
//     without folder, the same as its .bik), so the plugin plays it in place of data\streams\music\<checksum>.bik.
//   * Race tracks: the 32 "MTX Racing Track" layouts, buildtracks\*.prk in datap.wad (text files of Track Editor
//     pieces the PC also has), copied to data\buildtracks.
//   * Playlist: the PSP's playlist_tracks (scripts\game\skater\skater_sfx.qb in datap.wad's pre\qb.pre), kept as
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
    // ISO 9660 path lookup ("PSP_GAME/USRDIR/datap.wad"): byte offset and size of the file.
    bool Find(const std::string& path, uint64_t& off, uint32_t& len) const {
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
    // encode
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

// ---- the import ----------------------------------------------------------------------------------------------------
std::string PspDir(const std::string& game) { return game + "\\data\\bettermtx-psp"; }
bool HasPspContent(const std::string& game) { return Exists(PspDir(game) + "\\playlist.qbs"); }

// Reads the PSP disc image and writes the songs, tracks and playlist into the game folder. self: setup's folder (for
// BetterMTX-at3.dll). Returns true when everything is in place.
void RemovePspContent(const std::string& game, bool quiet = false);

bool ImportPsp(const std::string& game, const std::string& self, const std::string& isoPath) {
    Say("Adding the PSP version's songs and race tracks from %s", isoPath.c_str());
    IsoImage iso;
    if (!iso.Open(isoPath)) { Fail("could not open the disc image %s", isoPath.c_str()); return false; }
    uint64_t sfoOff = 0, hedOff = 0, wadOff = 0, mHedOff = 0, mWadOff = 0;
    uint32_t sfoLen = 0, hedLen = 0, wadLen = 0, mHedLen = 0, mWadLen = 0;
    if (!iso.Find("PSP_GAME/PARAM.SFO", sfoOff, sfoLen) || !iso.Find("PSP_GAME/USRDIR/datap.hed", hedOff, hedLen) ||
        !iso.Find("PSP_GAME/USRDIR/datap.wad", wadOff, wadLen) || !iso.Find("PSP_GAME/USRDIR/Music/musicp.hed", mHedOff, mHedLen) ||
        !iso.Find("PSP_GAME/USRDIR/Music/musicp.wad", mWadOff, mWadLen)) {
        Fail("this is not a disc image of MTX Mototrax for PSP (its game files were not found)");
        return false;
    }
    Bytes sfo, hed, mhed;
    iso.Read(sfoOff, sfoLen, sfo);
    std::string sfoText(sfo.begin(), sfo.end());
    const bool us = sfoText.find("ULUS10138") != std::string::npos;
    Say("  disc: MTX Mototrax for PSP%s", us ? " (ULUS-10138)" : "");
    if (!iso.Read(hedOff, hedLen, hed) || !iso.Read(mHedOff, mHedLen, mhed)) { Fail("could not read the disc image"); return false; }
    const std::vector<HedEntry> data = ParseHed(hed), music = ParseHed(mhed);

    // the playlist from the PSP's scripts
    Bytes pre, sfx;
    for (const HedEntry& e : data)
        if (e.name == "\\pre\\qb.pre") iso.Read(wadOff + e.off, e.size, pre);
    uint16_t ver = 0;
    std::vector<PreEntry> es;
    if (pre.empty() || !ParsePre(pre, ver, es)) { Fail("the PSP version's scripts could not be read"); return false; }
    for (auto& e : es)
        if (EndsWith(e.name, "\\skater_sfx.qb")) sfx = e.csize ? Lzss(e.raw.data(), e.raw.size(), e.size) : e.raw;
    Bytes playlist;
    if (sfx.empty() || !ExtractPlaylist(sfx, playlist)) { Fail("the PSP version's playlist was not found"); return false; }

    // the songs (checked before anything is written)
    std::vector<HedEntry> songs;
    for (const HedEntry& e : music)
        if (EndsWith(e.name, ".at3")) songs.push_back(e);
    HMODULE dll = LoadLibraryA((self + "\\BetterMTX-at3.dll").c_str());
    At3Dll at3;
    if (dll) {
        at3.open = (At3Open_t)GetProcAddress(dll, "bmtx_at3p_open");
        at3.close = (At3Close_t)GetProcAddress(dll, "bmtx_at3p_close");
        at3.decode = (At3Decode_t)GetProcAddress(dll, "bmtx_at3p_decode");
    }
    if (!at3.open || !at3.close || !at3.decode) { Fail("BetterMTX-at3.dll is missing next to setup; copy it from the Better MTX zip"); return false; }

    const std::string dir = PspDir(game);
    CreateDirectoryA((game + "\\data").c_str(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
    CreateDirectoryA((dir + "\\music").c_str(), nullptr);
    CreateDirectoryA((game + "\\data\\buildtracks").c_str(), nullptr);

    // race tracks
    int tracks = 0;
    for (const HedEntry& e : data) {
        if (e.name.rfind("\\buildtracks\\", 0) != 0 || !EndsWith(e.name, ".prk")) continue;
        Bytes prk;
        std::string file = e.name.substr(13);
        if (iso.Read(wadOff + e.off, e.size, prk) && WriteFileAll(game + "\\data\\buildtracks\\" + file, prk)) ++tracks;
    }
    if (tracks < 32) { Fail("only %d of the 32 race tracks could be copied", tracks); FreeLibrary(dll); RemovePspContent(game, true); return false; }
    Say("  race tracks: %d MTX Racing Track layouts added", tracks);

    const Resampler rs;
    std::atomic<int> next{0}, done{0}, failed{0};
    std::mutex errLock;
    std::string firstErr;
    auto work = [&] {
        for (int i; (i = next++) < (int)songs.size();) {
            const HedEntry& e = songs[i];
            std::string base = e.name.substr(e.name.find_last_of('\\') + 1);
            base.resize(base.size() - 4);
            char name[32];
            std::snprintf(name, sizeof name, "%08x.bmtxsong", QbChecksum(base));
            Bytes riff;
            std::string err = iso.Read(mWadOff + e.off, e.size, riff) ? ConvertSong(at3, rs, riff, dir + "\\music\\" + name) : "could not read it";
            if (!err.empty()) {
                ++failed;
                std::lock_guard<std::mutex> l(errLock);
                if (firstErr.empty()) firstErr = base + ": " + err;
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
    FreeLibrary(dll);
    if (failed) { Fail("%d of %d songs could not be converted (%s)", (int)failed, (int)songs.size(), firstErr.c_str()); RemovePspContent(game, true); return false; }
    Say("  songs: %d songs converted to Better MTX song files (Opus, 256 kbps)", (int)songs.size());

    if (!WriteFileAll(dir + "\\playlist.qbs", playlist)) { Fail("could not write %s\\playlist.qbs", dir.c_str()); RemovePspContent(game, true); return false; }
    return true;
}

// ---- the qb.pre layer ----------------------------------------------------------------------------------------------
// Applied on top of setup's own patch whenever the PSP content is in the game folder. The result's hash goes to
// qb.pre.mtxe-psp, so a rerun sees "already applied" and uninstall knows the file as ours.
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
    if (!ReadFileAll(PspDir(game) + "\\playlist.qbs", playlist) || playlist.size() < 64) { Fail("the PSP playlist is missing; add the PSP content again"); return; }
    if (Exists(marker)) {
        Bytes m;
        if (ReadFileAll(marker, m) && std::string(m.begin(), m.end()) == Sha256(b)) { Say("  qb.pre: PSP track menu and playlist already applied"); return; }
    }
    uint16_t ver;
    std::vector<PreEntry> es;
    if (!ParsePre(b, ver, es)) { Fail("qb.pre could not be read"); return; }
    int te = 0, menu = 0, sfx = 0;
    for (auto& e : es) {
        const bool isTe = EndsWith(e.name, "\\trackeditor.qb"), isMain = EndsWith(e.name, "\\motoxmenusmain.qb"),
                   isSfx = EndsWith(e.name, "\\skater_sfx.qb");
        if (!isTe && !isMain && !isSfx) continue;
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
    if (!te || !menu || !sfx) {
        Say("  qb.pre: this version's %s was not recognised; PSP %s skipped", !te ? "Track Editor" : !menu ? "Exhibition menu" : "playlist",
            !te || !menu ? "track menu" : "playlist");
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
    Say(out == b ? "  qb.pre: PSP track menu and playlist already applied" : "  qb.pre: Exhibition > MTX Racing Track and the PSP playlist added");
}

// Uninstall: the songs, playlist and the race tracks the import added (other files in data\buildtracks stay).
void RemovePspContent(const std::string& game, bool quiet) {
    const std::string dir = PspDir(game);
    if (!Exists(dir)) return;
    int songs = 0, tracks = 0;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((dir + "\\music\\*.bmtxsong").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do songs += DeleteFileA((dir + "\\music\\" + fd.cFileName).c_str()) ? 1 : 0; while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    for (const char* t : kPspTrackFiles) tracks += DeleteFileA((game + "\\data\\buildtracks\\" + t).c_str()) ? 1 : 0;
    DeleteFileA((dir + "\\playlist.qbs").c_str());
    RemoveDirectoryA((dir + "\\music").c_str());
    RemoveDirectoryA(dir.c_str());
    RemoveDirectoryA((game + "\\data\\buildtracks").c_str());   // only if empty
    if (!quiet) Say("  PSP extras: removed (%d songs, %d race tracks)", songs, tracks);
}

// ---- asking for the disc image ---------------------------------------------------------------------------------------
std::string PickIso() {
    char file[MAX_PATH] = {};
    OPENFILENAMEA o{sizeof o};
    o.lpstrFilter = "PSP disc image (*.iso)\0*.iso\0All files\0*.*\0";
    o.lpstrFile = file;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = "Your disc image of MTX Mototrax for PSP";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameA(&o) ? file : "";
}

// After the install: add the PSP content (iso given with /psp:<file>, or asked for), or re-check the one that's there.
void PspStep(const std::string& game, const std::string& self, std::string iso) {
    if (HasPspContent(game)) return;   // already in: the install re-applied its qb.pre layer
    if (iso.empty()) {
        if (g_quiet) return;
        CloseSection();
        if (g_fancy) {
            std::printf("\n   " C_BOLD "PSP extras" C_RESET C_DIM "  (optional)" C_RESET "\n   " C_DIM "\u2502" C_RESET "\n");
            for (const char* l : {"The PSP version has 5 more songs, better-sounding copies of the other 31,",
                                  "and 32 extra race tracks. Better MTX can add them from your own disc image",
                                  "(.iso) of MTX Mototrax for PSP. Nothing is downloaded. You can also do this",
                                  "later by running setup again."})
                std::printf("   " C_DIM "\u2502" C_RESET "  %s\n", l);
            std::printf("   " C_DIM "\u2502" C_RESET "\n   " C_DIM "\u2570\u2500" C_RESET " Add them now? " C_DIM "[y/N]" C_RESET " ");
        } else {
            std::printf("\nPSP extras (optional): 5 more songs, better copies of the other 31 and 32 race tracks,\n"
                        "from your own disc image of MTX Mototrax for PSP. Add them now? [y/N] ");
        }
        std::fflush(stdout);
        char line[16] = {};
        if (!std::fgets(line, sizeof line, stdin) || (line[0] != 'y' && line[0] != 'Y')) {
            std::printf(g_fancy ? "\n" : "");
            return;
        }
        iso = PickIso();
        std::printf("\n");
        if (iso.empty()) { Say("PSP extras"); Say("  PSP extras: skipped (no disc image chosen); run setup again to add them"); return; }
    }
    if (ImportPsp(game, self, iso)) ApplyPspLayer(game);
}
