// Setup reading damaged and tampered files: a PSP disc image, a song, qb.pre. It must refuse them, and still take good ones.
//   import_test <an empty folder>
#define main setup_main
#include "../setup/setup.cpp"
#undef main

static int g_bad = 0;
static void Check(const char* what, bool ok) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); std::fflush(stdout); g_bad += !ok; }
static void Put32(Bytes& b, size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); }
static void Entry(Bytes& img, size_t& at, const char* name, uint32_t sector, uint32_t size) {
    const size_t nl = std::strlen(name), l = (33 + nl + 1) & ~(size_t)1;
    img[at] = (uint8_t)l; Put32(img, at + 2, sector); Put32(img, at + 10, size); img[at + 32] = (uint8_t)nl;
    std::memcpy(&img[at + 33], name, nl);
    at += l;
}
struct Track { std::string name; uint32_t size; };
// an image with nothing but the track files' index and one text they all share
static bool Disc1(const std::string& path, const std::vector<Track>& tracks, DiscImage& d) {
    Bytes img(24 * 2048, 0);
    std::memcpy(&img[16 * 2048 + 1], "CD001", 5); Put32(img, 16 * 2048 + 158, 17); Put32(img, 16 * 2048 + 166, 2048);
    size_t a = 17 * 2048; Entry(img, a, "PSP_GAME", 18, 2048);
    a = 18 * 2048; Entry(img, a, "USRDIR", 19, 2048);
    a = 19 * 2048; Entry(img, a, "datap.hed", 20, 2048); Entry(img, a, "datap.wad", 22, 2048);
    a = 20 * 2048;
    for (const Track& t : tracks) { Put32(img, a + 4, t.size); std::memcpy(&img[a + 8], t.name.c_str(), t.name.size() + 1); a = (a + 8 + t.name.size() + 1 + 3) & ~(size_t)3; }
    std::memcpy(&img[22 * 2048], "a track", 7);
    d.file = "test.iso"; d.kind = Disc::Psp;
    return WriteFileAll(path, img) && d.iso.Open(path);
}
static std::vector<Track> GoodTracks() { std::vector<Track> v; for (const char* t : kPspTrackFiles) v.push_back({std::string("\\buildtracks\\") + t, 7}); return v; }

static void* FakeOpen(int, int) { return (void*)1; }
static void FakeClose(void*) {}
static int FakeDecode(void*, const uint8_t* p, int n, float* l, float* r, int* got) {   // reads all it is given, as a real one
    volatile int sum = 0;
    for (int i = 0; i < n; ++i) sum = sum + p[i];
    for (int i = 0; i < 2048; ++i) l[i] = r[i] = 0.25f;
    *got = 2048;
    return 0;
}
static Bytes Song(uint32_t dataLen) {
    Bytes r(44 + 256, 0);
    std::memcpy(&r[0], "RIFF", 4); std::memcpy(&r[8], "WAVEfmt ", 8); Put32(r, 16, 16);
    r[20] = 1; r[22] = 2; Put32(r, 24, 44100); r[32] = 64;
    std::memcpy(&r[36], "data", 4); Put32(r, 40, dataLen);
    return r;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string t = argv[1], game = t + "\\in\\game";
    g_quiet = true;
    CreateDirectoryA((t + "\\in").c_str(), nullptr);
    CreateDirectoryA(game.c_str(), nullptr);
    {
        auto v = GoodTracks();
        v.push_back({"\\buildtracks\\..\\..\\..\\outside.prk", 7});
        v.push_back({"\\buildtracks\\unknown.prk", 7});
        DiscImage d;
        Check("disc: all 32 tracks of a good disc are added", Disc1(t + "\\1.iso", v, d) && ImportTracks(game, d) && HasPspTracks(game));
        Check("disc: a name with ..\\ writes nothing outside", !Exists(t + "\\in\\outside.prk") && !Exists(t + "\\outside.prk"));
        Check("disc: an unknown name is left out", !Exists(game + "\\data\\buildtracks\\unknown.prk"));
    }
    {
        auto v = GoodTracks();
        v[3].size = 0xF0000000u;
        DiscImage d;
        const std::string other = t + "\\in\\game2";
        CreateDirectoryA(other.c_str(), nullptr);
        Check("disc: a track that claims 4 GB is refused", Disc1(t + "\\2.iso", v, d) && !ImportTracks(other, d) && !HasPspTracks(other));
        Bytes b;
        Check("disc: nothing is read past its end", !d.iso.Read(23 * 2048, 4096, b) && !d.iso.Read(~0ull - 8, 16, b) && d.iso.Read(23 * 2048, 2048, b) && b.size() == 2048);
    }
    {
        const Resampler rs;
        const At3Dll a{FakeOpen, FakeClose, FakeDecode};
        Check("song: a good one is converted", ConvertSong(a, rs, Song(256), t + "\\1.bmtxsong").empty() && Exists(t + "\\1.bmtxsong"));
        for (uint32_t len : {0xFFFFFFF8u, 0xFFFFFFD4u, 0x80000000u, 257u})
            Check("song: an impossible length is refused", !ConvertSong(a, rs, Song(len), t + "\\2.bmtxsong").empty() && !Exists(t + "\\2.bmtxsong"));
        Bytes x = Song(0xFFFFFFF8u);
        std::memcpy(&x[36], "junk", 4);
        Check("song: the same in the Xbox copies", !ConvertXboxSong(x, t + "\\2.bmtxsong").empty());
    }
    {
        PreEntry e{5, 0, 1, "a\\b.qb", Bytes{'h', 'e', 'l', 'l', 'o'}};
        const Bytes good = BuildPre(3, {e, e});
        uint16_t v = 0;
        std::vector<PreEntry> es;
        Check("qb.pre: a good one is read", ParsePre(good, v, es) && es.size() == 2 && es[1].name == e.name && es[1].raw == e.raw);
        for (size_t at : {12, 20}) for (uint32_t n : {0xFFFFFFFFu, 0xFFFFFFF0u, 0x7FFFFFFFu}) {   // the file's size, its name's length
            Bytes b = good;
            Put32(b, at, n);
            es.clear();
            Check("qb.pre: an impossible length is refused", !ParsePre(b, v, es));
        }
        const uint8_t packed[] = {0xFF, 'g', 'o', 'o', 'd', '!', '!', '!', '!'};
        const Bytes plain = Lzss(packed, sizeof packed, 8);
        Check("packed: a good one is unpacked", std::string(plain.begin(), plain.end()) == "good!!!!");
        Check("packed: one that claims 4 GB gives only what it holds", Lzss(packed, sizeof packed, 0xF0000000u).size() == 8);
    }
    // Native FPS migration: do not activate variable timing for the old experimental default, nor reset
    // the player's deliberate values after the native option has been initialized. No real user INI.
    {
        const std::string dir = t + "\\fps-config", ini = dir + "\\" BMTX_FILE ".ini";
        CreateDirectoryA(dir.c_str(), nullptr);
        g_cfg = Config{};
        Check("FPS settings: new INI defaults to original 60", LoadConfig(dir) == SettingsResult::Created && g_cfg.fpsLimit == 60);
        Check("FPS settings: fresh INI marked", GetPrivateProfileIntA("Display", "NativeFPSLimit", 0, ini.c_str()) == 1);
        Check("FPS settings: prepare old experimental defaults", WritePrivateProfileStringA("Display", "NativeFPSLimit", nullptr, ini.c_str()) &&
            WritePrivateProfileStringA("Display", "FPSLimit", "1", ini.c_str()) && WritePrivateProfileStringA("Display", "VSync", "2", ini.c_str()) &&
            WritePrivateProfileStringA("Unrelated", "Keep", "yes", ini.c_str()));
        g_cfg = Config{};
        Check("FPS settings: old ambiguous Display reset; VSync kept", LoadConfig(dir) == SettingsResult::Existing && g_cfg.fpsLimit == 60 && g_cfg.vsync == 2 &&
            GetPrivateProfileIntA("Display", "FPSLimit", 0, ini.c_str()) == 60 && GetPrivateProfileIntA("Display", "NativeFPSLimit", 0, ini.c_str()) == 1);
        char kept[16]{};
        GetPrivateProfileStringA("Unrelated", "Keep", "", kept, sizeof kept, ini.c_str());
        Check("FPS settings: migration leaves unrelated INI data untouched", !std::strcmp(kept, "yes"));
        g_cfg.fpsLimit = 1;
        Check("FPS settings: explicit native Display saved", SaveConfig(g_cfg));
        g_cfg = Config{};
        Check("FPS settings: explicit Display survives restart", LoadConfig(dir) == SettingsResult::Existing && g_cfg.fpsLimit == 1 && g_cfg.vsync == 2);
        Check("FPS settings: prepare deliberate old preset", WritePrivateProfileStringA("Display", "NativeFPSLimit", nullptr, ini.c_str()) &&
            WritePrivateProfileStringA("Display", "FPSLimit", "144", ini.c_str()));
        g_cfg = Config{};
        Check("FPS settings: deliberate old preset preserved", LoadConfig(dir) == SettingsResult::Existing && g_cfg.fpsLimit == 144 && g_cfg.vsync == 2 &&
            GetPrivateProfileIntA("Display", "NativeFPSLimit", 0, ini.c_str()) == 1);
    }
    // Optional real fixture: supply the newly patched owned retail qb.pre. The archive is read-only.
    if (argc > 2) {
        Bytes b;
        uint16_t ver;
        std::vector<PreEntry> es;
        const bool ok = ReadFileAll(argv[2], b) && Sha256(b) == kQbRetailFull && ParsePre(b, ver, es);
        Check("FPS qb.pre: exact new retail hash", ok);
        if (ok) {
            Check("FPS qb.pre: inverse matches old trusted retail result", VerifyBeforeFps(ver, es, kQbRetailBeforeFps));
            Check("FPS qb.pre: cannot match unrelated previous hash", !VerifyBeforeFps(ver, es, kQbFull2));
            auto altered = es;
            for (auto& e : altered) if (EndsWith(e.name, "\\motoxmenusmain.qb")) {
                auto at = std::search(e.raw.begin(), e.raw.end(), kSettingsDefs, kSettingsDefs + sizeof kSettingsDefs);
                if (at != e.raw.end()) *at ^= 1;
            }
            Check("FPS qb.pre: altered definitions refused", !VerifyBeforeFps(ver, altered, kQbRetailBeforeFps));
        }
    }
    std::printf(g_bad ? "%d FAILED\n" : "all passed\n", g_bad);
    return g_bad ? 1 : 0;
}
