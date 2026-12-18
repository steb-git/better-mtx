#include "audio_hook.h"
#include "discord.h"

#include <windows.h>
#include <mmreg.h>
#include <dsound.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <cstring>
#include <string>
#include <vector>

#include "config.h"
#include "log.h"
#include "patches.h"
#include "stream_dialogue.h"

namespace {

// IDirectSound(8) / IDirectSoundBuffer vtable slots.
enum { kDS_CreateSoundBuffer = 3, kDS_DuplicateSoundBuffer = 5 };
enum { kB_Release = 2, kB_GetCurrentPosition = 4, kB_GetStatus = 9, kB_Lock = 11, kB_Play = 12, kB_SetVolume = 15,
       kB_SetFrequency = 17, kB_Stop = 18, kB_Unlock = 19 };

// Diagnostics: calls on sound buffers the plugin never saw created (if the engine were one of those, the
// speaker could not play it).
long g_untrackedPlays = 0, g_untrackedSetFreq = 0;   // under g_lock

struct BufInfo {
    DWORD baseFreq = 0;
    DWORD freq = 0;
    LONG volume = 0;            // hundredths of dB, 0 = full
    bool playing = false, looping = false;
    DWORD lastSet = 0;          // tick of last SetFrequency
    float setRate = 0;          // SetFrequency calls per second (smoothed)
    float rMin = 10, rMax = 0;  // pitch ratios seen over the buffer's life (engines rev; ambience/doppler barely moves)
    int logged = 0;
    // format + mirror of the buffer's PCM (for the controller speaker)
    WORD channels = 0, bits = 0, align = 0;
    DWORD size = 0;
    std::vector<uint8_t> mirror;
    DWORD lockOffset = 0, lockBytes = 0;
    int writesWhilePlaying = 0;     // > 1: streamed (voice/music), not a loaded one-shot
    uint32_t stream = 0;            // Bink stream (pcm.wad) that created this buffer; 1 = a Bink stream, not known
    bool dialogue = false;          // that stream is rider / goal dialogue (or crowd), not the announcer
    bool engineKnown = false;       // has revved like an engine (until a new sound is loaded into the buffer)
    int plays = 0;                  // fresh starts (diagnostics: a sound built from short, restarted pieces)
    // speaker mixer state
    DWORD cursor = 0;
    bool started = false;
    double phase = 0;               // resampler position, in source frames
    std::vector<float> fifo;        // resampled 32 kHz mono, waiting to be mixed
    bool primed = false;
    float prev = 0;                 // last source sample (interpolation across chunks)
};

// An engine loop: re-pitched many times a second. Once a loop has revved (engineKnown) it stays an engine while
// it plays and was re-pitched in the last 3 s: at a steady throttle the game re-pitches it less often, and the
// speaker / vibration dropped out (1.2 race log: engine heard ~20-40 % of the time while riding).
bool IsEngine(const BufInfo& b, DWORD now) {
    if (!b.playing || !b.looping || !b.baseFreq) return false;
    if (b.engineKnown) return now - b.lastSet <= 3000;
    return now - b.lastSet <= 250 && b.setRate >= 10;
}

// A real engine layer: a pitched loop that has revved. Ambience and crowd loops are also re-pitched every frame
// (3D/doppler), but stay within a few percent of one pitch (1.1.2 log: loops parked at x0.84 / x1.00 won
// "loudest" and drove the vibration and the DS4 speaker). An engine covers idle..redline (about x0.6..x1.0).
constexpr float kRevvedSpan = 0.15f;
constexpr float kIdleLevel = 0.5f;   // speaker level of an engine loop that never revs (the idle sample)
constexpr float kRevLevel = 0.5f;    // speaker level of the throttle's rev samples (distorted at 1.0, user)
bool IsRevvedEngine(const BufInfo& b, DWORD now) { return IsEngine(b, now) && (b.engineKnown || b.rMax - b.rMin >= kRevvedSpan); }
float Loudness(const BufInfo& b) { return std::pow(10.0f, b.volume / 2000.0f); }

// The bike's throttle sounds: one-shot rev samples (about 0.8-1.8 s) started when the gas is pressed, which the
// game re-pitches every frame together with the engine loop (2026-12-19 free ride log: the loop sat at x0.84 the
// whole ride, gas or not, and the rev one-shots played at the same x0.84, ~60 pitch updates a second). Voice lines
// and menu sounds are never re-pitched like that.
// 2026-12-19 00:32 log: the on-gas "buzz" is a 2.1 s sample restarted many times a second (up to 48 starts/s)
// at x1.00, not at the loop's x0.84, so no pitch match: any rapidly re-pitched one-shot is a bike sound. Far-away
// bikes (races) are kept out by the level threshold in the mixer; in menus / paddock these are muted (the show
// bike's revs went to the speaker as "menu sounds").
bool IsEngineShot(const BufInfo& b, DWORD now) {
    if (!b.playing || b.looping || !b.baseFreq) return false;
    if (b.writesWhilePlaying > 1 || b.stream || b.dialogue) return false;   // streams: voice, music, announcer
    // re-pitched rapidly within the last 2 s: the game stops updating a rev a few hundred ms before it ends
    // (log: 391 / 984 ms since the last update while still playing), and it must play to its end
    // 2026-12-19 02:26 log: a 0.82 s rev sample (pitch x0.70..0.84, restarted 8x a second) is re-pitched only
    // 13-16x/s and was left out (user: "some sound isn't playing"). 8/s still keeps one-off sounds out.
    return now - b.lastSet <= 2000 && b.setRate >= 8;
}
void* g_enginePick = nullptr;   // buffer followed as the player's engine (sticky), under g_lock

SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<void*, BufInfo> g_bufs;
std::unordered_set<void**> g_hookedVtables;
std::unordered_set<void**> g_foreignVtables;   // other implementations: never tracked

using CreateSB_t = HRESULT(STDMETHODCALLTYPE*)(void*, LPCDSBUFFERDESC, LPDIRECTSOUNDBUFFER*, LPUNKNOWN);
using DupSB_t = HRESULT(STDMETHODCALLTYPE*)(void*, LPDIRECTSOUNDBUFFER, LPDIRECTSOUNDBUFFER*);
using Release_t = ULONG(STDMETHODCALLTYPE*)(void*);
using Play_t = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DWORD, DWORD);
using SetVol_t = HRESULT(STDMETHODCALLTYPE*)(void*, LONG);
using SetFreq_t = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD);
using Stop_t = HRESULT(STDMETHODCALLTYPE*)(void*);
using GetPos_t = HRESULT(STDMETHODCALLTYPE*)(void*, LPDWORD, LPDWORD);
using GetStatus_t = HRESULT(STDMETHODCALLTYPE*)(void*, LPDWORD);
using Lock_t = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DWORD, LPVOID*, LPDWORD, LPVOID*, LPDWORD, DWORD);
using Unlock_t = HRESULT(STDMETHODCALLTYPE*)(void*, LPVOID, DWORD, LPVOID, DWORD);
using DSCreate_t = HRESULT(WINAPI*)(LPCGUID, void**, LPUNKNOWN);

CreateSB_t o_CreateSB = nullptr;
DupSB_t o_DupSB = nullptr;
Release_t o_Release = nullptr;
Play_t o_Play = nullptr;
SetVol_t o_SetVol = nullptr;
SetFreq_t o_SetFreq = nullptr;
Stop_t o_Stop = nullptr;
GetPos_t o_GetPos = nullptr;
GetStatus_t o_GetStatus = nullptr;
Lock_t o_Lock = nullptr;
Unlock_t o_Unlock = nullptr;
DSCreate_t o_DSCreate = nullptr;

void PatchSlot(void** vt, int slot, void* fn) {
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old);
    vt[slot] = fn;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
}

using AddRef_t = ULONG(STDMETHODCALLTYPE*)(void*);

// Forget a buffer before its last reference goes, so the speaker thread never touches a freed one:
// probe the count with AddRef (we then hold the only extra reference), erase under the lock, then
// drop the probe and the game's reference.
ULONG STDMETHODCALLTYPE H_Release(void* self) {
    ULONG c = ((AddRef_t)(*(void***)self)[1])(self);
    if (c == 2) { AcquireSRWLockExclusive(&g_lock); g_bufs.erase(self); ReleaseSRWLockExclusive(&g_lock); }
    o_Release(self);
    return o_Release(self);
}

// Device release (game shutdown): DirectSound frees all remaining buffers with it.
Release_t o_DevRelease = nullptr;
// The speaker thread queries buffers with g_queryLock shared, holding a reference on each; the device's last
// Release frees every buffer whatever its count, so it waits for a query to finish and stops further ones.
SRWLOCK g_queryLock = SRWLOCK_INIT;
bool g_devGone = false;   // under g_queryLock
ULONG STDMETHODCALLTYPE H_DevRelease(void* self) {
    AcquireSRWLockExclusive(&g_queryLock);
    ULONG c = ((AddRef_t)(*(void***)self)[1])(self);
    if (c == 2) {
        g_devGone = true;
        AcquireSRWLockExclusive(&g_lock); g_bufs.clear(); ReleaseSRWLockExclusive(&g_lock);
    }
    ReleaseSRWLockExclusive(&g_queryLock);
    o_DevRelease(self);
    return o_DevRelease(self);
}
HRESULT STDMETHODCALLTYPE H_Play(void* self, DWORD a, DWORD b, DWORD flags) {
    DWORD st = 0;
    o_GetStatus(self, &st);
    HRESULT hr = o_Play(self, a, b, flags);
    DWORD pos = 0;
    if (SUCCEEDED(hr)) o_GetPos(self, &pos, nullptr);
    AcquireSRWLockExclusive(&g_lock);
    if (auto it = g_bufs.find(self); it != g_bufs.end()) {
        BufInfo& bi = it->second;
        if (!(st & DSBSTATUS_PLAYING)) {   // a fresh start (not just a flag update on a playing sound)
            ++bi.plays;
            // read from the new start; keep what is buffered and the priming: the bike's on-gas buzz is a sample
            // the game restarts many times a second, and clearing here every time kept it from ever playing
            bi.cursor = pos; bi.started = true; bi.phase = 0;
        }
        bi.playing = SUCCEEDED(hr);
        bi.looping = flags & DSBPLAY_LOOPING;
    } else {
        ++g_untrackedPlays;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_Stop(void* self) {
    AcquireSRWLockExclusive(&g_lock);
    if (auto it = g_bufs.find(self); it != g_bufs.end()) { it->second.playing = false; it->second.started = false; }
    ReleaseSRWLockExclusive(&g_lock);
    return o_Stop(self);
}
HRESULT STDMETHODCALLTYPE H_Lock(void* self, DWORD off, DWORD bytes, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD flags) {
    HRESULT hr = o_Lock(self, off, bytes, p1, n1, p2, n2, flags);
    if (SUCCEEDED(hr)) {
        // DirectSound is never called with g_lock held (see AudioMixSpeaker)
        if (flags & DSBLOCK_ENTIREBUFFER) off = 0;
        else if (flags & DSBLOCK_FROMWRITECURSOR) { DWORD play = 0, write = 0; o_GetPos(self, &play, &write); off = write; }
        AcquireSRWLockExclusive(&g_lock);
        if (auto it = g_bufs.find(self); it != g_bufs.end()) it->second.lockOffset = off;
        ReleaseSRWLockExclusive(&g_lock);
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE H_Unlock(void* self, LPVOID p1, DWORD n1, LPVOID p2, DWORD n2) {
    DWORD st = 0;
    o_GetStatus(self, &st);
    AcquireSRWLockExclusive(&g_lock);
    if (auto it = g_bufs.find(self); it != g_bufs.end()) {
        BufInfo& b = it->second;
        if (b.mirror.size() == b.size && b.size) {
            if (p1 && n1) { DWORD o = b.lockOffset % b.size; DWORD k = std::min(n1, b.size - o); std::memcpy(&b.mirror[o], p1, k); }
            if (p2 && n2) std::memcpy(&b.mirror[0], p2, std::min(n2, b.size));
        }
        if (st & DSBSTATUS_PLAYING) ++b.writesWhilePlaying;
        else { b.rMin = 10; b.rMax = 0; b.engineKnown = false; }   // a new sound loaded into a reused voice must rev again to count as an
                                            // engine; a restart of the same layer keeps its range (at steady full
                                            // throttle in a race the pitch hardly moves: it went silent)
    }
    ReleaseSRWLockExclusive(&g_lock);
    return o_Unlock(self, p1, n1, p2, n2);
}
HRESULT STDMETHODCALLTYPE H_SetVol(void* self, LONG v) {
    AcquireSRWLockExclusive(&g_lock);
    if (auto it = g_bufs.find(self); it != g_bufs.end()) it->second.volume = v;
    ReleaseSRWLockExclusive(&g_lock);
    return o_SetVol(self, v);
}
HRESULT STDMETHODCALLTYPE H_SetFreq(void* self, DWORD f) {
    DWORD now = GetTickCount();
    AcquireSRWLockExclusive(&g_lock);
    if (auto it = g_bufs.find(self); it != g_bufs.end()) {
        BufInfo& b = it->second;
        DWORD dt = std::max<DWORD>(1, now - b.lastSet);
        float inst = std::min(1000.0f / dt, 120.0f);
        b.setRate = b.lastSet ? b.setRate * 0.8f + inst * 0.2f : 0;
        b.lastSet = now;
        b.freq = f;
        if (b.baseFreq) {
            float ratio = (float)f / b.baseFreq;
            if (ratio >= 0.4f && ratio <= 3.0f) { b.rMin = std::min(b.rMin, ratio); b.rMax = std::max(b.rMax, ratio); }
            if (b.looping && b.setRate >= 10 && b.rMax - b.rMin >= kRevvedSpan) b.engineKnown = true;
        }
        if (b.logged < 3 && b.looping) {
            ++b.logged;
            Log("sound %p: looping, base %lu Hz, SetFrequency %lu (x%.2f)", self, b.baseFreq, f, b.baseFreq ? (float)f / b.baseFreq : 0.f);
        }
    } else {
        ++g_untrackedSetFreq;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return o_SetFreq(self, f);
}

void HookBuffer(LPDIRECTSOUNDBUFFER buf, const WAVEFORMATEX* fmt, DWORD size, const BufInfo* copyFrom = nullptr) {
    void** vt = *(void***)buf;
    AcquireSRWLockExclusive(&g_lock);
    BufInfo info;
    if (copyFrom) {
        info.baseFreq = copyFrom->baseFreq; info.channels = copyFrom->channels; info.bits = copyFrom->bits;
        info.align = copyFrom->align; info.size = copyFrom->size; info.mirror = copyFrom->mirror;
    } else if (fmt && fmt->wFormatTag == WAVE_FORMAT_PCM && (fmt->wBitsPerSample == 8 || fmt->wBitsPerSample == 16)) {
        info.baseFreq = fmt->nSamplesPerSec; info.channels = fmt->nChannels; info.bits = fmt->wBitsPerSample;
        info.align = fmt->nBlockAlign; info.size = size;
        if (size && size <= 16u << 20) info.mirror.assign(size, fmt->wBitsPerSample == 8 ? 0x80 : 0);
    } else if (fmt) {
        info.baseFreq = fmt->nSamplesPerSec;
    }
    if (g_foreignVtables.count(vt)) { ReleaseSRWLockExclusive(&g_lock); return; }
    bool fresh = g_hookedVtables.insert(vt).second;
    if (!fresh) { g_bufs[buf] = std::move(info); ReleaseSRWLockExclusive(&g_lock); return; }
    ReleaseSRWLockExclusive(&g_lock);
    if (!o_Release) {  // all secondary buffers share one implementation; keep the first originals
        o_Release = (Release_t)vt[kB_Release]; o_Play = (Play_t)vt[kB_Play]; o_SetVol = (SetVol_t)vt[kB_SetVolume];
        o_SetFreq = (SetFreq_t)vt[kB_SetFrequency]; o_Stop = (Stop_t)vt[kB_Stop];
        o_GetPos = (GetPos_t)vt[kB_GetCurrentPosition]; o_GetStatus = (GetStatus_t)vt[kB_GetStatus];
        o_Lock = (Lock_t)vt[kB_Lock]; o_Unlock = (Unlock_t)vt[kB_Unlock];
    } else if (vt[kB_SetFrequency] != (void*)o_SetFreq) {
        Log("audio: second buffer vtable with different code, not tracked");
        AcquireSRWLockExclusive(&g_lock);
        g_hookedVtables.erase(vt);
        g_foreignVtables.insert(vt);
        ReleaseSRWLockExclusive(&g_lock);
        return;
    }
    PatchSlot(vt, kB_Release, (void*)&H_Release);
    PatchSlot(vt, kB_Play, (void*)&H_Play);
    PatchSlot(vt, kB_SetVolume, (void*)&H_SetVol);
    PatchSlot(vt, kB_SetFrequency, (void*)&H_SetFreq);
    PatchSlot(vt, kB_Stop, (void*)&H_Stop);
    PatchSlot(vt, kB_Lock, (void*)&H_Lock);
    PatchSlot(vt, kB_Unlock, (void*)&H_Unlock);
    AcquireSRWLockExclusive(&g_lock);
    g_bufs[buf] = std::move(info);
    ReleaseSRWLockExclusive(&g_lock);
    Log("audio: buffer methods hooked");
}

// ---- Bink streams (announcer, dialogue): the game opens data\streams\pcm\pcm.wad and calls BinkOpen with the
// file handle at the entry's offset; pcm.dat maps offsets to stream names (checksums). Bink creates its sound
// buffer inside BinkOpen, on our hooked device, so buffers made during that call belong to that stream.
struct StreamEntry { uint32_t crc, off, size; uint8_t head[128]; uint32_t headLen; };
std::vector<StreamEntry> g_streams;
std::atomic<uint32_t> g_opening{0};   // stream being opened (0 = none; 1 = a Bink file that isn't in pcm.dat)
std::atomic<DWORD> g_openingThread{0};
using BinkOpen_t = void*(__stdcall*)(const char*, unsigned);
BinkOpen_t o_BinkOpen = nullptr;

bool IsDialogue(uint32_t crc) {
    for (uint32_t c : kDialogueStreams)
        if (c == crc) return true;
    return false;
}

// Long streams are level ambience / music beds, not announcer clips (those are 0.1-0.4 MB in pcm.wad): e.g.
// 3A9851BB, 2.2 MB, opened when free ride starts and again after every unpause, was mixed as 'announcer' and
// covered the engine on the speaker (2026-12-19 log: announcer 100 % while riding).
constexpr uint32_t kAmbienceBytes = 1000000;
bool IsAmbience(uint32_t crc) {
    for (const StreamEntry& e : g_streams)
        if (e.crc == crc) return e.size >= kAmbienceBytes;
    return false;
}
bool NotAnnouncer(uint32_t crc) { return IsDialogue(crc) || IsAmbience(crc); }

void LoadStreamTable() {
    std::string p = g_cfg.gameDir + "\\data\\streams\\pcm\\pcm.dat";
    HANDLE h = CreateFileA(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { Log("audio: %s not found, voice lines told apart by length only", p.c_str()); return; }
    DWORD sz = GetFileSize(h, nullptr), got = 0;
    std::vector<uint8_t> d(sz);
    if (sz >= 4 && ReadFile(h, d.data(), sz, &got, nullptr) && got == sz) {
        uint32_t n = *(uint32_t*)d.data();
        for (uint32_t i = 0; i < n && 4 + 12 * (i + 1) <= sz; ++i) {
            const uint32_t* e = (const uint32_t*)&d[4 + 12 * i];
            StreamEntry s{e[0], e[1], e[2], {}, 0};
            g_streams.push_back(s);
        }
    }
    CloseHandle(h);
    // The game loads a stream into memory and opens it with BINKFROMMEMORY: keep each entry's first bytes
    // (Bink header: size, frame count, frame offsets) to recognise it.
    std::string w = g_cfg.gameDir + "\\data\\streams\\pcm\\pcm.wad";
    h = CreateFileA(w.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        for (StreamEntry& s : g_streams) {
            DWORD n = 0;
            if (SetFilePointer(h, (LONG)s.off, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER) continue;
            if (ReadFile(h, s.head, std::min<DWORD>(sizeof s.head, s.size), &n, nullptr)) s.headLen = n;
        }
        CloseHandle(h);
    }
    Log("audio: %u streams in pcm.dat", (unsigned)g_streams.size());
}

void* __stdcall H_BinkOpen(const char* name, unsigned flags) {
    uint32_t crc = 0;
    DWORD off = 0;
    if (flags & 0x00800000) {   // BINKFILEHANDLE: name is a HANDLE positioned at the stream
        LONG hi = 0;
        off = SetFilePointer((HANDLE)name, 0, &hi, FILE_CURRENT);
        for (const StreamEntry& e : g_streams)
            if (off >= e.off && off < e.off + e.size) { crc = e.crc; break; }
    } else if ((flags & 0x04000000) && name) {   // BINKFROMMEMORY: name points at the whole Bink file
        __try {
            // A few entries are copies of the same clip: if one of them is a voice line, it counts as one.
            for (const StreamEntry& e : g_streams)
                if (e.headLen >= 16 && !memcmp(name, e.head, e.headLen) && (!crc || IsDialogue(e.crc))) crc = e.crc;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            crc = 0;
        }
    }
    static int logged = 0;
    if (logged < 60) {
        ++logged;
        if (crc) Log("audio: stream %08X opened (%s)", crc, IsDialogue(crc) ? "voice line, not on the speaker"
                                                            : IsAmbience(crc) ? "ambience, not on the speaker" : "announcer");
        else Log("audio: BinkOpen flags %08X offset %lu: not a pcm.wad stream", flags, off);
    }
    g_openingThread = GetCurrentThreadId();
    g_opening = crc ? crc : 1;
    void* r = o_BinkOpen(name, flags);
    g_opening = 0;
    return r;
}

// Import of _BinkOpen@8 in MTX.exe, patched once the game has bound its imports (from H_DSCreate).
void HookBinkOpen() {
    static bool done = false;
    if (done) return;
    done = true;
    LoadStreamTable();
    auto* base = (uint8_t*)GetModuleHandleA(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); dir.VirtualAddress && imp->Name; ++imp) {
        if (_stricmp((char*)(base + imp->Name), "binkw32.dll") || !imp->OriginalFirstThunk) continue;
        auto* names = (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk);
        auto* iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((char*)ibn->Name, "_BinkOpen@8")) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            o_BinkOpen = (BinkOpen_t)iat->u1.Function;
            iat->u1.Function = (DWORD_PTR)&H_BinkOpen;
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            Log("audio: hooked BinkOpen (announcer / voice line streams)");
            return;
        }
    }
    Log("audio: BinkOpen import not found, voice lines told apart by length only");
}

HRESULT STDMETHODCALLTYPE H_CreateSB(void* self, LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN u) {
    HRESULT hr = o_CreateSB(self, d, out, u);
    if (SUCCEEDED(hr) && d && out && *out && !(d->dwFlags & DSBCAPS_PRIMARYBUFFER)) {
        HookBuffer(*out, d->lpwfxFormat, d->dwBufferBytes);
        uint32_t s = g_opening;
        if (s && g_openingThread == GetCurrentThreadId()) {
            AcquireSRWLockExclusive(&g_lock);
            if (auto it = g_bufs.find(*out); it != g_bufs.end()) {
                it->second.stream = s;
                it->second.dialogue = s != 1 && NotAnnouncer(s);   // voice lines and ambience: off the speaker
            }
            ReleaseSRWLockExclusive(&g_lock);
        }
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE H_DupSB(void* self, LPDIRECTSOUNDBUFFER src, LPDIRECTSOUNDBUFFER* out) {
    HRESULT hr = o_DupSB(self, src, out);
    if (SUCCEEDED(hr) && out && *out) {
        BufInfo copy;
        bool found = false;
        AcquireSRWLockShared(&g_lock);
        if (auto it = g_bufs.find(src); it != g_bufs.end()) {
            copy.baseFreq = it->second.baseFreq; copy.channels = it->second.channels; copy.bits = it->second.bits;
            copy.align = it->second.align; copy.size = it->second.size; copy.mirror = it->second.mirror;
            found = true;
        }
        ReleaseSRWLockShared(&g_lock);
        HookBuffer(*out, nullptr, 0, found ? &copy : nullptr);
    }
    return hr;
}

HRESULT WINAPI H_DSCreate(LPCGUID g, void** out, LPUNKNOWN u) {
    if (!o_DSCreate) o_DSCreate = *(DSCreate_t*)0x616024;   // thunk path: IAT slot bound by now
    HRESULT hr = o_DSCreate(g, out, u);
    if (SUCCEEDED(hr) && out && *out) {   // a new device: speaker queries may run again
        AcquireSRWLockExclusive(&g_queryLock); g_devGone = false; ReleaseSRWLockExclusive(&g_queryLock);
    }
    if (SUCCEEDED(hr) && out && *out && !o_CreateSB) {
        void** vt = **(void****)out;
        o_CreateSB = (CreateSB_t)vt[kDS_CreateSoundBuffer];
        o_DupSB = (DupSB_t)vt[kDS_DuplicateSoundBuffer];
        o_DevRelease = (Release_t)vt[2];
        PatchSlot(vt, 2, (void*)&H_DevRelease);
        PatchSlot(vt, kDS_CreateSoundBuffer, (void*)&H_CreateSB);
        PatchSlot(vt, kDS_DuplicateSoundBuffer, (void*)&H_DupSB);
        Log("audio: DirectSound device hooked");
        HookBinkOpen();
    }
    return hr;
}

int g_statUnderruns = 0, g_statTrims = 0;   // speaker thread only

// Pitch normalisation: track the range of engine pitch ratios seen, slowly forgetting extremes.
float g_rMin = 10, g_rMax = 0;

}  // namespace

void InstallAudioHooks() {
    // Import thunk 0x5F7304: jmp [0x616024] (DSOUND ordinal 11, DirectSoundCreate8). Works with renamed/proxy
    // dsound imports and when dsound.dll is not loaded yet.
    if (HookImportThunk(0x5F7304, 0x616024, (void*)&H_DSCreate)) { Log("audio: hooked DirectSoundCreate8 (thunk)"); return; }
    HMODULE ds = GetModuleHandleA("dsound.dll");
    if (!ds) { Log("audio: dsound.dll not loaded, no hooks"); return; }
    void* c8 = (void*)GetProcAddress(ds, "DirectSoundCreate8");
    void* c = (void*)GetProcAddress(ds, "DirectSoundCreate");
    for (uintptr_t slot : {0x616024u, 0x616028u}) {
        void** p = (void**)slot;
        if (*p != c8 && *p != c) continue;
        o_DSCreate = (DSCreate_t)*p;
        const char* which = *p == c8 ? "DirectSoundCreate8" : "DirectSoundCreate";
        DWORD old;
        VirtualProtect(p, 4, PAGE_READWRITE, &old);
        *p = (void*)&H_DSCreate;
        VirtualProtect(p, 4, old, &old);
        Log("audio: hooked %s", which);
        return;
    }
    Log("audio: DirectSoundCreate import not found");
}

bool EngineRunning() {
    DWORD now = GetTickCount();
    bool on = false;
    AcquireSRWLockShared(&g_lock);
    for (auto& [p, b] : g_bufs) if (IsEngine(b, now)) { on = true; break; }
    ReleaseSRWLockShared(&g_lock);
    return on;
}

EngineTelemetry GetEngineTelemetry() {
    EngineTelemetry t;
    DWORD now = GetTickCount();
    float best = 0, bestRatio = 0;
    void* pick = nullptr;
    AcquireSRWLockExclusive(&g_lock);
    // The player's engine: the loudest loop that has revved. Sticky: another one takes over only when clearly
    // louder, so two similar layers don't flip-flop.
    float keep = 0;
    if (auto it = g_bufs.find(g_enginePick); it != g_bufs.end() && IsRevvedEngine(it->second, now)) keep = Loudness(it->second);
    for (auto& [p, b] : g_bufs) {
        if (!IsRevvedEngine(b, now)) continue;
        float loud = Loudness(b);
        if (loud > best) { best = loud; pick = p; bestRatio = (float)b.freq / b.baseFreq; }
    }
    if (keep > 0 && best < keep * 1.5f) {
        const BufInfo& b = g_bufs.at(g_enginePick);
        pick = g_enginePick; best = keep; bestRatio = (float)b.freq / b.baseFreq;
    }
    if (pick && pick != g_enginePick) {
        const BufInfo& b = g_bufs.at(pick);
        Log("engine: following sound %p (pitch range x%.2f..x%.2f)", pick, b.rMin, b.rMax);
    }
    g_enginePick = pick;
    ReleaseSRWLockExclusive(&g_lock);
    if (best <= 0.01f) return t;

    static DWORD lastDecay = 0, lastLog = 0;
    if (now - lastDecay > 1000) {  // relax the range by 2% a second so one odd value doesn't stick
        lastDecay = now;
        if (g_rMax - g_rMin > 0.3f) { float span = g_rMax - g_rMin; g_rMin += span * 0.01f; g_rMax -= span * 0.01f; }
    }
    if (bestRatio >= 0.4f && bestRatio <= 3.0f) {   // ignore SetFrequency(0)/odd one-off values
        g_rMin = std::min(g_rMin, bestRatio);
        g_rMax = std::max(g_rMax, bestRatio);
    }
    if (g_rMin > g_rMax) { g_rMin = g_rMax = bestRatio; }
    float span = std::max(g_rMax - g_rMin, 0.3f);
    t.running = true;
    t.ratio = bestRatio;
    t.revs = std::clamp((bestRatio - g_rMin) / span, 0.0f, 1.0f);
    if (now - lastLog > 3000) {
        lastLog = now;
        Log("engine: pitch x%.2f (range %.2f..%.2f) revs %.2f", bestRatio, g_rMin, g_rMax, t.revs);
    }
    return t;
}

int AudioMixSpeaker(float* out, int n, const SpeakerRouting& r) {
    std::fill(out, out + n, 0.0f);
    if (!o_GetPos || !o_GetStatus) return 0;
    DWORD now = GetTickCount();
    int sources = 0;
    // Play positions first, without g_lock: DirectSound can stall (default output device changing, e.g. a DS4
    // plugged in over USB brings its own audio device) or call back with its own lock held. Holding g_lock
    // meanwhile froze the game in its next sound call (2026-12-19: hang after replugging the DS4). Each playing
    // buffer is held by a reference while it is queried; the Release goes through the game's hook (H_Release),
    // which forgets the buffer if that was the last reference.
    struct Pos { DWORD status, play; int plays; };   // plays: a restart after the query makes it stale
    static std::unordered_map<void*, Pos> qpos;
    static std::vector<void*> held;
    qpos.clear();
    held.clear();
    AcquireSRWLockShared(&g_queryLock);
    if (!g_devGone) {
        AcquireSRWLockShared(&g_lock);
        for (auto& [p, b] : g_bufs)
            if (b.playing) { ((AddRef_t)(*(void***)p)[1])(p); held.push_back(p); qpos[p].plays = b.plays; }
        ReleaseSRWLockShared(&g_lock);
        for (void* p : held) {
            Pos& x = qpos[p];
            o_GetStatus(p, &x.status);
            o_GetPos(p, &x.play, nullptr);
        }
        for (void* p : held) ((Release_t)(*(void***)p)[2])(p);
    }
    ReleaseSRWLockShared(&g_queryLock);
    AcquireSRWLockExclusive(&g_lock);
    bool riding = false;
    float engNow = 0;    // loudest engine layer right now (idle loop, on-gas layer, ...)
    float otherLoop = 0;   // diagnostics: the loudest playing loop that isn't counted as engine
    int engLayers = 0;
    for (auto& [p, b] : g_bufs) {
        riding |= IsEngine(b, now);
        if (IsEngine(b, now)) {
            engNow = std::max(engNow, Loudness(b));
            engLayers += b.playing;
        }
        else if (b.playing && b.looping) otherLoop = std::max(otherLoop, Loudness(b));
    }
    for (auto& [p, b] : g_bufs)
        if (IsEngineShot(b, now)) { engNow = std::max(engNow, Loudness(b)); ++engLayers; }
    // Engine level reference: the loudest the engine has been lately (halves over 15 s), not the loudest layer
    // now. Full throttle plays at full level; idle keeps its real, lower level instead of being raised to full.
    static float engPeak = 0;
    static DWORD lastPeak = now;
    engPeak *= std::pow(0.5f, (now - lastPeak) / 15000.0f);
    lastPeak = now;
    engPeak = std::max(engPeak, engNow);
    const float engLoud = engNow > 0 ? engPeak : 0.0f;
    // Engine sounds reach the speaker from 20 % of the recent peak (far-away bikes stay out); one already playing
    // there stays until 8 %, so a layer hovering at the threshold isn't cut in and out (heard as stutter).
    constexpr float kRouteLevel = 0.2f, kKeepLevel = 0.08f;

    // Diagnostics while riding (every second, not in menus / paddock): every playing sound, loudest first, what
    // it looks like and whether the speaker plays it as engine; and calls on sounds the plugin never registered.
    // Finds the bike's engine when the speaker plays the wrong sound.
    static DWORD lastLoops = 0;
    static long lastUP = 0, lastUF = 0;
    static std::unordered_map<void*, int> lastPlays;
    if (riding && !GameInFrontEnd() && !GameInPaddock() && now - lastLoops >= 1000) {
        lastLoops = now;
        std::vector<std::pair<float, void*>> loops;
        for (auto& [p, b] : g_bufs)
            if (b.playing) loops.push_back({Loudness(b), p});
        std::sort(loops.begin(), loops.end(), [](auto& a, auto& b) { return a.first > b.first; });
        std::string line;
        char buf[256];
        for (size_t k = 0; k < loops.size() && k < 8; ++k) {
            const BufInfo& b = g_bufs.at(loops[k].second);
            const bool eng = IsEngine(b, now) || IsEngineShot(b, now);
            // the audio itself: RMS of the buffer's current contents (a stream the game mixes itself, like a
            // synthesised engine, gets louder with the throttle while its DirectSound volume and pitch stay put)
            double sq = 0;
            size_t cnt = 0;
            if (b.align && b.mirror.size() == b.size)
                for (size_t i = 0; i + b.align <= b.mirror.size(); i += b.align * 8, ++cnt) {
                    const uint8_t* f = &b.mirror[i];
                    float v = b.bits == 16 ? ((const int16_t*)f)[0] / 32768.0f : (f[0] - 128) / 128.0f;
                    sq += v * v;
                }
            int& lp = lastPlays[loops[k].second];
            const int starts = b.plays - lp;
            lp = b.plays;
            const float secs = b.baseFreq && b.align ? (float)(b.size / b.align) / b.baseFreq : 0.0f;
            snprintf(buf, sizeof buf, " | %p %s %.2fs vol %.2f rms %.3f pitch x%.2f (%.2f..%.2f) %.0f/s %lums %s ch%d "
                     "starts %d%s%s%s", loops[k].second, b.looping ? "loop" : "once", secs, loops[k].first,
                     cnt ? std::sqrt(sq / cnt) : 0.0, b.baseFreq ? (float)b.freq / b.baseFreq : 0.0f,
                     b.rMin < 9 ? b.rMin : 0.0f, b.rMax, b.setRate, b.lastSet ? now - b.lastSet : 0ul,
                     b.writesWhilePlaying > 1 ? "stream" : "loaded", b.channels, starts, b.stream ? " bink" : "",
                     eng ? " ENGINE" : "", eng && loops[k].first >= engLoud * 0.2f ? " ->speaker" : "");
            line += buf;
        }
        Log("speaker sounds (peak %.2f, %zu playing; unregistered sounds: %ld starts, %ld pitch changes):%s", engPeak,
            loops.size(), g_untrackedPlays - lastUP, g_untrackedSetFreq - lastUF, line.c_str());
        lastUP = g_untrackedPlays;
        lastUF = g_untrackedSetFreq;
    }    // Three groups, mixed separately: UI (highest priority), engine (second: ducked while UI plays), speech.
    // Speech: the announcer (Bink streams from pcm.wad, venue intros and race calls) plays at [DualShock4]
    // Announcer; rider / goal voice lines (streams listed in stream_dialogue.h, and loaded one-shots longer
    // than 1.5 s) never go to the speaker.
    enum { kUi, kEngine, kVoice };
    // menus, and the paddock (its show bike idles and revs: not the bike being ridden)
    // A menu over the ride (pause, options, results) counts as front end too: menu sounds play at once. Without
    // it they waited until the paused engine loops stopped counting as engine (~3 s, user: "UI sound takes a
    // few seconds before starting to play").
    const bool frontEnd = GameInFrontEnd() || GameInPaddock() || GameMenuOpen();
    static std::vector<float> mix[3];
    bool uiActive = false;
    int groupsHeard = 0;
    for (auto& m : mix) m.assign(n, 0.0f);
    for (auto& [p, b] : g_bufs) {
        if (!b.size || b.mirror.size() != b.size || !b.align) continue;
        float gain = 0;
        int group = kUi;
        bool streamed = b.writesWhilePlaying > 1;
        float seconds = b.baseFreq ? (float)(b.size / b.align) / b.baseFreq : 0.0f;
        // Announcer: a known pcm.wad stream that isn't a voice line; without the BinkOpen hook, any mono stream.
        const bool announcer = !b.dialogue && (b.stream > 1 || (!b.stream && b.channels == 1));
        if (frontEnd) {   // menus and demo / track intro fly-bys: menu sounds and the announcer's track intro only
            if (streamed && b.stream > 1 && !b.dialogue) { gain = r.voice; group = kVoice; }
            else if (IsEngine(b, now) || IsEngineShot(b, now) || streamed || b.looping || seconds > 1.5f) gain = 0.0f;
            else gain = r.ui;
        }
        // the player's engine: its loops and its rev one-shots; far-away engines (other riders, much quieter) stay
        // out. A loop that never revs is the idle sample: half level, so the throttle stands out over it.
        else if (IsEngine(b, now)) {
            gain = Loudness(b) >= engLoud * (b.started ? kKeepLevel : kRouteLevel) ? r.engine * (b.rMax - b.rMin >= kRevvedSpan ? 1.0f : kIdleLevel) : 0.0f;
            group = kEngine;
        }
        // rev samples: recorded hotter than the loops (rms 0.3-0.44 vs 0.24) and several overlap: kRevLevel
        else if (IsEngineShot(b, now)) { gain = Loudness(b) >= engLoud * (b.started ? kKeepLevel : kRouteLevel) ? r.engine * kRevLevel : 0.0f; group = kEngine; }
        else if (b.dialogue) { gain = 0.0f; group = kVoice; }                              // rider / goal voice lines
        else if (streamed && announcer) { gain = r.voice; group = kVoice; }                // announcer
        else if (!streamed && !b.looping && seconds > 1.5f) { gain = 0.0f; group = kVoice; }     // loaded voice lines
        else if (!streamed && !b.looping && !riding) gain = r.ui;                          // menu sounds
        if (gain <= 0 || (!b.playing && b.fifo.empty())) { b.started = false; b.fifo.clear(); continue; }

        // (re)started since the positions were read: nothing new from it this tick, its buffered audio still plays
        auto q = b.playing ? qpos.find(p) : qpos.end();
        if (b.playing && q != qpos.end() && q->second.plays == b.plays) {
            DWORD play = q->second.play;
            bool still = q->second.status & DSBSTATUS_PLAYING;
            if (!b.started) {   // newly routed: start from where it is now, never replay old audio
                if (!still) { b.playing = false; continue; }
                b.cursor = play;
                b.started = true; b.phase = 0; b.prev = 0; b.primed = false;
                continue;
            }
            DWORD freq = b.freq ? b.freq : b.baseFreq;
            DWORD delta = still ? (play + b.size - b.cursor) % b.size : (b.looping ? 0 : b.size - b.cursor);
            DWORD cap = std::max<DWORD>(freq / 10, 1) * b.align;   // at most 100 ms per tick
            delta = std::min(delta, cap);
            delta -= delta % b.align;
            DWORD frames = delta / b.align;
            if (frames) {
                std::vector<float> src(frames + 1);
                src[0] = b.prev;
                DWORD pos = b.cursor;
                for (DWORD i = 0; i < frames; ++i) {
                    float acc = 0;
                    const uint8_t* f = &b.mirror[pos];
                    for (int c = 0; c < b.channels; ++c)
                        acc += b.bits == 16 ? ((const int16_t*)f)[c] / 32768.0f : (f[c] - 128) / 128.0f;
                    src[i + 1] = acc / b.channels;
                    pos += b.align;
                    if (pos >= b.size) pos = 0;
                }
                b.cursor = pos;
                // Engine: level relative to the engine's recent peak, so full throttle is full level on the speaker
                // (the game turns it down with camera distance and in the race mix) and idle sits below; others as mixed.
                float vol = group == kEngine && engLoud > 0 ? std::min(Loudness(b) / engLoud, 1.0f) * gain
                                                            : std::pow(10.0f, b.volume / 2000.0f) * gain;
                double step = (double)freq / 32000.0;
                double ph = b.phase;
                while (ph < frames) {
                    int i = (int)ph;
                    float t = (float)(ph - i);
                    b.fifo.push_back((src[i] + (src[i + 1] - src[i]) * t) * vol);
                    ph += step;
                }
                b.phase = ph - frames;
                b.prev = src[frames];
            }
            if (!still) b.playing = false;
        }
        // Jitter buffer per sound: streamed sounds (announcer) advance their play cursor in bursts, so keep
        // ~30 ms in hand before playing, re-buffer (with a short fade) if one runs dry instead of chopping
        // every tick, and only drop audio when latency passes ~120 ms.
        constexpr size_t kPrime = 1280, kMax = 3840, kTrimTo = 1280, kFade = 64;
        if (!b.primed && !b.fifo.empty() && (b.fifo.size() >= (size_t)n + kPrime || !b.playing)) {
            b.primed = true;
            for (size_t i = 0; i < std::min(kFade, b.fifo.size()); ++i) b.fifo[i] *= (float)i / kFade;  // fade in
        }
        if (b.fifo.size() > (size_t)n + kMax) {
            b.fifo.erase(b.fifo.begin(), b.fifo.end() - (n + kTrimTo));
            ++g_statTrims;
        }
        if (b.primed && !b.fifo.empty()) {
            size_t k = std::min(b.fifo.size(), (size_t)n);
            bool dry = k < (size_t)n && b.playing;
            for (size_t i = 0; i < k; ++i) {
                float v = b.fifo[i];
                if (dry && i + kFade >= k) v *= (float)(k - i) / kFade;   // fade out into the gap
                mix[group][i] += v;
            }
            b.fifo.erase(b.fifo.begin(), b.fifo.begin() + k);
            if (dry) { b.primed = false; ++g_statUnderruns; }
            if (group == kUi) uiActive = true;
            groupsHeard |= 1 << group;
            ++sources;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);

    // UI over engine: while a menu sound plays the engine drops to 20 %, coming back over ~0.3 s after it.
    static float duck = 1.0f;
    const float target = uiActive ? 0.2f : 1.0f;
    const float step = uiActive ? 1.0f / 320 : 1.0f / 9600;   // down in ~10 ms, up in ~300 ms (32 kHz)
    // Engine limiter: the idle loop and the rev samples (each recorded near full scale) add up to well over full
    // scale, which the output's soft clipper turned into distortion (user, 2026-12-19). The engine group is kept
    // under kEngineCeil: the gain drops within this block when it would pass it and recovers over ~0.25 s.
    constexpr float kEngineCeil = 0.30f;   // 0.40 still crackled on the user's pad
    static float engGain = 1.0f, engGainMin = 1.0f;
    float engPeakBlock = 0;
    for (int i = 0; i < n; ++i) engPeakBlock = std::max(engPeakBlock, std::fabs(mix[kEngine][i]));
    const float engWant = engPeakBlock > kEngineCeil ? kEngineCeil / engPeakBlock : 1.0f;
    const float engFrom = engGain;
    const float engTo = engWant < engGain ? engWant : std::min(engWant, engGain + n / 8000.0f);
    engGain = engTo;
    engGainMin = std::min(engGainMin, engTo);
    for (int i = 0; i < n; ++i) {
        duck = duck > target ? std::max(target, duck - step) : std::min(target, duck + step);
        float g = engFrom + (engTo - engFrom) * (i + 1) / n;
        out[i] = mix[kUi][i] + mix[kEngine][i] * g * duck + mix[kVoice][i];
    }

    static DWORD lastStats = 0;
    static int ticks = 0, heard[3] = {}, engines = 0, revved = 0;
    ++ticks;
    for (int k = 0; k < 3; ++k) heard[k] += (groupsHeard >> k) & 1;
    if (riding) ++engines;
    if (engLoud > 0) ++revved;
    static float maxOther = 0, maxEngNow = 0, minEngNow = 1e9f;
    static int maxLayers = 0;
    maxOther = std::max(maxOther, otherLoop);
    maxLayers = std::max(maxLayers, engLayers);
    if (engNow > 0) { maxEngNow = std::max(maxEngNow, engNow); minEngNow = std::min(minEngNow, engNow); }
    if (now - lastStats > 10000) {
        if (lastStats && ticks)
            Log("speaker mix (10 s): engine loop %d%%, revving %d%%, heard: engine %d%% menu %d%% announcer %d%%; "
                "%d re-buffers, %d trims; engine layers <= %d, level %.2f..%.2f of peak %.2f, other loops <= %.2f, "
                "engine limiter down to %.2f",
                engines * 100 / ticks, revved * 100 / ticks, heard[kEngine] * 100 / ticks,
                heard[kUi] * 100 / ticks, heard[kVoice] * 100 / ticks, g_statUnderruns, g_statTrims, maxLayers,
                maxEngNow > 0 ? minEngNow : 0.0f, maxEngNow, engPeak, maxOther, engGainMin);
        maxOther = maxEngNow = 0; minEngNow = 1e9f; maxLayers = 0; engGainMin = 1.0f;
        lastStats = now;
        g_statUnderruns = g_statTrims = 0;
        ticks = engines = revved = 0;
        heard[0] = heard[1] = heard[2] = 0;
    }
    return sources;
}