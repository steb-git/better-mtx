// The console soundtrack (1.4 PSP, 1.5 PS2 / Xbox): plays the songs setup imported from the player's own disc image
// (psp_import.h) in place of the PC's own Bink music.
//
// The PC game plays music as Bink files, data\streams\music\<checksum>.bik (checksum of the playlist entry's file name
// without folder, e.g. "AFI-TheNephilim"), through binkw32.dll. When the game opens a music .bik and a Better MTX song
// file of that name is in data\bettermtx-psp\music (<checksum>.bmtxsong: Opus, 48 kHz, see psp_import.h), this hands
// the game a stand-in Bink handle and plays the song itself: Opus decoded here, a DirectSound buffer on the game's own
// device. The 5 console-only songs have no .bik at all; the other 31 get the consoles' better copies.
//
// The game's music player (0x425F60 open, 0x425FF0 update, 0x426080 volume, 0x4260D0 close) uses on a music handle:
// BinkOpen, BinkSetVideoOnOff, BinkPause, BinkWait / BinkDoFrame / BinkNextFrame (song over when FrameNum (+0x0C) ==
// Frames (+0x08) after NextFrame), BinkSetVolume, BinkSetPan, BinkClose. Movies use real Bink: every hook passes anything
// that isn't a stand-in straight on.
#include "psp_music.h"

#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>

#include <opus.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "log.h"

namespace {

IDirectSound* GameSound() { return *(IDirectSound**)0x79CC78; }   // the game's device (it hands it to Bink too)

// ---- one song ------------------------------------------------------------------------------------------------------
struct Song {
    uint32_t hdr[64] = {};   // what the game sees: +0 Width, +4 Height, +8 Frames, +0x0C FrameNum
    std::string name;
    std::vector<uint8_t> file;
    size_t at = 0;                                // next packet in file
    uint32_t packetsLeft = 0, preSkip = 0;
    uint64_t samplesLeft = 0;                     // real audio still to come (per channel)
    OpusDecoder* dec = nullptr;
    IDirectSoundBuffer* buf = nullptr;
    DWORD bufBytes = 0;
    uint64_t written = 0;                         // bytes queued in total (incl. silence after the end)
    uint64_t dataEnd = ~0ull;                     // total bytes of real audio, known once decoding ran dry
    std::vector<int16_t> pending;                 // decoded, not yet copied into the buffer
    std::mutex lock;
    std::thread feeder;
    std::atomic<bool> quit{false}, ended{false};
    bool endReported = false;
    int volume = -1;
};

std::mutex g_songsLock;
std::set<Song*> g_songs;

Song* Find(void* h) {
    std::lock_guard<std::mutex> l(g_songsLock);
    auto it = g_songs.find((Song*)h);
    return it == g_songs.end() ? nullptr : *it;
}

// One packet into s->pending; false at the end.
bool Decode(Song* s) {
    if (!s->packetsLeft || !s->samplesLeft || s->at + 2 > s->file.size()) return false;
    const size_t n = s->file[s->at] | (size_t)s->file[s->at + 1] << 8;
    if (s->at + 2 + n > s->file.size()) return false;
    float pcm[960 * 2];
    int got = opus_decode_float(s->dec, &s->file[s->at + 2], (opus_int32)n, pcm, 960, 0);
    s->at += 2 + n;
    --s->packetsLeft;
    if (got < 0) got = 960, std::memset(pcm, 0, sizeof pcm);
    int from = 0;
    if (s->preSkip) { from = (int)std::min<uint32_t>(s->preSkip, (uint32_t)got); s->preSkip -= from; }
    const int take = (int)std::min<uint64_t>((uint64_t)(got - from), s->samplesLeft);
    s->samplesLeft -= take;
    for (int i = from * 2; i < (from + take) * 2; ++i)
        s->pending.push_back((int16_t)std::lround(std::clamp(pcm[i], -1.0f, 1.0f) * 32767.0f));
    return true;
}

// Keeps the ring buffer filled ahead of the play cursor; notes when the real audio has been played out.
void Feed(Song* s) {
    bool decoding = true;
    DWORD lastPlay = 0;
    uint64_t played = 0;   // bytes the play cursor has passed in total
    constexpr DWORD block = 4;
    while (!s->quit) {
        {
            std::lock_guard<std::mutex> l(s->lock);
            DWORD play = 0, wr = 0;
            s->buf->GetCurrentPosition(&play, &wr);
            played += (play + s->bufBytes - lastPlay) % s->bufBytes;
            lastPlay = play;
            if (played > s->written) s->written += (played - s->written + block - 1) / block * block;   // ran dry: catch up
            const DWORD writePos = (DWORD)(s->written % s->bufBytes);
            const uint64_t ahead = s->written - played;
            DWORD room = ahead + block < s->bufBytes ? (DWORD)(s->bufBytes - ahead - block) : 0;
            room -= room % block;
            while (decoding && s->pending.size() * 2 < room) decoding = Decode(s);
            if (!decoding && s->dataEnd == ~0ull) s->dataEnd = s->written + s->pending.size() * 2;
            if (room) {
                void *p1, *p2;
                DWORD n1, n2;
                if (SUCCEEDED(s->buf->Lock(writePos, room, &p1, &n1, &p2, &n2, 0))) {
                    auto fill = [&](void* p, DWORD n) {
                        const size_t take = std::min<size_t>(n / 2, s->pending.size());
                        std::memcpy(p, s->pending.data(), take * 2);
                        s->pending.erase(s->pending.begin(), s->pending.begin() + take);
                        std::memset((uint8_t*)p + take * 2, 0, n - take * 2);
                    };
                    fill(p1, n1);
                    if (p2) fill(p2, n2);
                    s->buf->Unlock(p1, n1, p2, n2);
                    s->written += room;
                }
            }
            if (s->dataEnd != ~0ull && played >= s->dataEnd && !s->ended) {
                s->ended = true;
                s->buf->Stop();
            }
        }
        Sleep(20);
    }
}

Song* OpenSong(const std::string& path, const std::string& name) {
    IDirectSound* ds = GameSound();
    if (!ds) return nullptr;
    auto* s = new Song;
    s->name = name;
    HANDLE f = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD size = f == INVALID_HANDLE_VALUE ? 0 : GetFileSize(f, nullptr), got = 0;
    if (size > 36 && size < (256u << 20)) {
        s->file.resize(size);
        if (!ReadFile(f, s->file.data(), size, &got, nullptr) || got != size) s->file.clear();
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    const uint8_t* h = s->file.data();
    auto u32 = [&](size_t o) { return *(const uint32_t*)(h + o); };
    if (s->file.size() < 36 || std::memcmp(h, "BMTXSONG", 8) || u32(8) != 1 || u32(12) != 2 || u32(16) != 48000) {
        Log("console music: %s is not a song file this version can play", name.c_str());
        delete s;
        return nullptr;
    }
    s->preSkip = u32(20);
    s->samplesLeft = u32(24) | (uint64_t)u32(28) << 32;
    s->packetsLeft = u32(32);
    s->at = 36;
    int err = 0;
    s->dec = opus_decoder_create(48000, 2, &err);
    if (!s->dec || err != OPUS_OK) { delete s; return nullptr; }
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = 48000;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = 48000 * 4;
    s->bufBytes = wf.nAvgBytesPerSec;   // 1 s
    DSBUFFERDESC d{sizeof d};
    d.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS;
    d.dwBufferBytes = s->bufBytes;
    d.lpwfxFormat = &wf;
    HRESULT hr = ds->CreateSoundBuffer(&d, &s->buf, nullptr);
    if (FAILED(hr)) {
        Log("console music: no sound buffer (%08lX)", (unsigned long)hr);
        opus_decoder_destroy(s->dec);
        delete s;
        return nullptr;
    }
    s->hdr[0] = 4; s->hdr[1] = 4;   // like the PC songs: a 4x4 video track
    s->hdr[2] = 2; s->hdr[3] = 1;   // Frames, FrameNum: over when equal
    s->feeder = std::thread(Feed, s);
    s->buf->Play(0, 0, DSBPLAY_LOOPING);
    Log("console music: playing %s (%.0f s)", name.c_str(), (double)s->samplesLeft / 48000.0);
    return s;
}

void CloseSong(Song* s) {
    s->quit = true;
    if (s->feeder.joinable()) s->feeder.join();
    if (s->buf) { s->buf->Stop(); s->buf->Release(); }
    if (s->dec) opus_decoder_destroy(s->dec);
    delete s;
}

// ---- Bink hooks (the exe's import slots) ---------------------------------------------------------------------------
using Open_t = void*(__stdcall*)(const char*, DWORD);
using H_t = int(__stdcall*)(void*);
using HI_t = int(__stdcall*)(void*, int);
using HII_t = void(__stdcall*)(void*, int, int);
Open_t o_Open;
H_t o_Wait, o_DoFrame, o_NextFrame, o_Close;
HI_t o_Pause, o_VideoOnOff, o_SoundOnOff;
HII_t o_Volume, o_Pan;
std::string g_songDir;

void* __stdcall H_Open(const char* name, DWORD flags) {
    // music (flag 0x1000000; movies and sound streams open with others): <checksum>.bik -> <checksum>.bmtxsong
    const size_t n = name ? std::strlen(name) : 0;
    if ((flags & 0x1000000) && n > 4 && !_stricmp(name + n - 4, ".bik")) {
        const char* slash = std::max(std::strrchr(name, '\\'), std::strrchr(name, '/'));
        std::string base(slash ? slash + 1 : name);
        base.resize(base.size() - 4);
        const std::string song = g_songDir + base + ".bmtxsong";
        if (GetFileAttributesA(song.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (Song* s = OpenSong(song, base)) {
                std::lock_guard<std::mutex> l(g_songsLock);
                g_songs.insert(s);
                return s;
            }
            if (GetFileAttributesA(name) == INVALID_FILE_ATTRIBUTES) return nullptr;   // console-only song: no .bik to fall back on
        }
    }
    return o_Open(name, flags);
}
int __stdcall H_Wait(void* h) {
    Song* s = Find(h);
    if (!s) return o_Wait(h);
    return s->ended && !s->endReported ? 0 : 1;   // one "next frame" at the end, which ends the song
}
int __stdcall H_DoFrame(void* h) { return Find(h) ? 0 : o_DoFrame(h); }
int __stdcall H_NextFrame(void* h) {
    Song* s = Find(h);
    if (!s) return o_NextFrame(h);
    if (s->ended && !s->endReported) { s->endReported = true; s->hdr[3] = s->hdr[2]; }
    return 0;
}
int __stdcall H_Pause(void* h, int on) {
    Song* s = Find(h);
    if (!s) return o_Pause(h, on);
    std::lock_guard<std::mutex> l(s->lock);
    if (s->ended) return on;
    if (on) s->buf->Stop();
    else s->buf->Play(0, 0, DSBPLAY_LOOPING);
    return on;
}
int __stdcall H_VideoOnOff(void* h, int on) { return Find(h) ? on : o_VideoOnOff(h, on); }
int __stdcall H_SoundOnOff(void* h, int on) { return Find(h) ? on : o_SoundOnOff(h, on); }
void __stdcall H_Volume(void* h, int track, int vol) {   // Bink: 0..32768 (full), up to 65536
    Song* s = Find(h);
    if (!s) return o_Volume(h, track, vol);
    s->volume = vol;
    const LONG db = vol <= 0 ? DSBVOLUME_MIN : (LONG)std::lround(2000.0 * std::log10(std::min(vol, 32768) / 32768.0));
    s->buf->SetVolume(std::max<LONG>(db, DSBVOLUME_MIN));
}
void __stdcall H_Pan(void* h, int track, int pan) { if (!Find(h)) o_Pan(h, track, pan); }
int __stdcall H_Close(void* h) {
    Song* s = Find(h);
    if (!s) return o_Close(h);
    {
        std::lock_guard<std::mutex> l(g_songsLock);
        g_songs.erase(s);
    }
    CloseSong(s);
    return 0;
}

template <class T> void Slot(uintptr_t slot, T hook, T& orig) {
    DWORD old;
    VirtualProtect((void*)slot, 4, PAGE_READWRITE, &old);
    orig = *(T*)slot;
    *(T*)slot = hook;
    VirtualProtect((void*)slot, 4, old, &old);
}

}  // namespace

void InstallPspMusic() {
    g_songDir = g_cfg.gameDir + "\\data\\bettermtx-psp\\music\\";
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((g_songDir + "*.bmtxsong").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;   // no songs imported
    int count = 0;
    do ++count; while (FindNextFileA(f, &fd));
    FindClose(f);
    // The 2004 exe's Bink import slots (checked: BinkOpen's must point into binkw32.dll).
    HMODULE bink = GetModuleHandleA("binkw32.dll");
    if (!bink || *(void**)0x616290 != (void*)GetProcAddress(bink, "_BinkOpen@8")) {
        Log("console music: unexpected exe (Bink imports not where expected), %d imported songs not used", count);
        return;
    }
    Slot(0x616290, &H_Open, o_Open);
    Slot(0x61629C, &H_Wait, o_Wait);
    Slot(0x616270, &H_DoFrame, o_DoFrame);
    Slot(0x6162A4, &H_NextFrame, o_NextFrame);
    Slot(0x61627C, &H_Pause, o_Pause);
    Slot(0x616284, &H_VideoOnOff, o_VideoOnOff);
    Slot(0x616294, &H_SoundOnOff, o_SoundOnOff);
    Slot(0x616298, &H_Volume, o_Volume);
    Slot(0x616278, &H_Pan, o_Pan);
    Slot(0x6162A0, &H_Close, o_Close);
    Log("console music: %d imported songs, Bink music hooks installed", count);
}
