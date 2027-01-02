// Runs the main loop and limiter of a mapped MTX.exe against the FPS plugin; the rest of the simulation and drawing are stand-ins.
// usage: fps-test.exe MTX.exe [menu.qb]
#include "fps.cpp"
#include "../src/motion_history.h"
#include "../src/menu_presses.h"
#include <cstdio>
#include <cstdlib>
#include <string>

// Windows requires contiguous, page-aligned PE sections. The image base
// is 0x3f0000, the zero-filled section starts after the headers at 0x3f1000,
// and its 0xf000-byte prefix places mtxImage at the retail game's 0x400000.
// The code section immediately follows the reserved range at 0x7a8000.
extern "C" BYTE mtxImage[], mtxImageEnd[];
asm(".section .mtxmap,\"bw\"\n"
    ".globl _mtxImage, _mtxImageEnd\n"
    ".space 0xf000\n"
    "_mtxImage:\n"
    ".space 0x3a8000\n"
    "_mtxImageEnd:\n"
    ".text\n");

namespace {
#define CHECK(condition) do { if (!(condition)) { std::printf("line %d: %s\n", __LINE__, #condition); std::exit(1); } } while (0)

std::vector<BYTE> ReadAll(const char* path) {
    std::vector<BYTE> bytes;
    FILE* file = std::fopen(path, "rb");
    CHECK(file);
    std::fseek(file, 0, SEEK_END);
    bytes.resize(std::ftell(file));
    std::rewind(file);
    CHECK(std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size());
    std::fclose(file);
    return bytes;
}

void Map(const char* path) {
    constexpr size_t imageSize = 0x3a8000;
    auto* const base = mtxImage;
    CHECK(reinterpret_cast<uintptr_t>(base) == 0x400000);
    CHECK(reinterpret_cast<uintptr_t>(mtxImageEnd) - reinterpret_cast<uintptr_t>(base) == imageSize);
    const auto file = ReadAll(path);
    CHECK(file.size() >= sizeof(IMAGE_DOS_HEADER));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    CHECK(dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0);
    const auto pe = size_t(dos->e_lfanew);
    CHECK(pe <= file.size() && sizeof(IMAGE_NT_HEADERS) <= file.size() - pe);
    const auto header = reinterpret_cast<const IMAGE_NT_HEADERS*>(file.data() + pe);
    CHECK(header->Signature == IMAGE_NT_SIGNATURE && header->FileHeader.Machine == IMAGE_FILE_MACHINE_I386);
    CHECK(header->FileHeader.TimeDateStamp == 0x416ee5b7);
    CHECK(header->OptionalHeader.ImageBase == 0x400000);
    CHECK(header->OptionalHeader.SizeOfImage == imageSize);
    CHECK(header->OptionalHeader.AddressOfEntryPoint == 0x1fd649);
    const auto sections = pe + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + header->FileHeader.SizeOfOptionalHeader;
    CHECK(sections <= file.size() && header->FileHeader.NumberOfSections <= (file.size() - sections) / sizeof(IMAGE_SECTION_HEADER));
    DWORD protection;
    if (!VirtualProtect(base, imageSize, PAGE_EXECUTE_READWRITE, &protection)) {
        std::printf("Could not protect the reserved MTX image section (Win32 error %lu)\n", GetLastError());
        std::exit(1);
    }
    auto section = IMAGE_FIRST_SECTION(header);
    for (int i = 0; i < header->FileHeader.NumberOfSections; ++i, ++section) {
        const auto size = std::min(section->SizeOfRawData, section->Misc.VirtualSize);
        CHECK(section->VirtualAddress <= imageSize && size <= imageSize - section->VirtualAddress);
        CHECK(section->PointerToRawData <= file.size() && size <= file.size() - section->PointerToRawData);
        std::memcpy(base + section->VirtualAddress, file.data() + section->PointerToRawData, size);
    }
    auto import = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + header->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; import->Name; ++import) {
        const char* libraryName = reinterpret_cast<char*>(base + import->Name);
        auto library = GetModuleHandleA(libraryName);
        // Native Windows may not have loaded every system library used by the fixture.
        // Resolve system DLLs from System32, not third-party game libraries or the CWD.
        if (!library) library = LoadLibraryExA(libraryName, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) continue;
        auto name = reinterpret_cast<uintptr_t*>(base + (import->OriginalFirstThunk ? import->OriginalFirstThunk : import->FirstThunk));
        for (auto entry = reinterpret_cast<uintptr_t*>(base + import->FirstThunk); *name; ++name, ++entry)
            if (!(*name >> 31)) *entry = reinterpret_cast<uintptr_t>(GetProcAddress(library, reinterpret_cast<char*>(base + *name + 2)));
    }
    CHECK(FlushInstructionCache(GetCurrentProcess(), base, imageSize));
    std::puts("native MTX fixture mapped into reserved 0x400000-0x7a7fff section");
}

template<class Function>
void Replace(uintptr_t address, Function* function) {
    At<BYTE>(address) = 0xe9;
    At<uint32_t>(address + 1) = reinterpret_cast<uintptr_t>(function) - address - 5;
}

// Stands in for BetterMTX.asi. The limiter does what its CapLimiter does.
int hostCap = 60, hostLimit = 60, hostVSync, hostPasses, switchEvery;
double hostFrame;
std::string hostLog;
void HostLimiter() {
    static bool three;
    static int since;
    CdeclCall<void>(0x56bbc0);
    ++hostPasses;
    if (hostCap >= 60) return;
    ++since;
    if (since < (three ? 3 : 2)) SkipDrawing() = true;
    else if (!SkipDrawing()) {
        since = 0;
        three = hostCap < 30 && !three;
    }
}
int HostCap() { return hostCap; }
void HostFrame(double milliseconds) { hostFrame = milliseconds; }
int HostLimit() {
    // Switch between the original and our timing while the game runs
    if (switchEvery) return Now() * 1000 / frequency / switchEvery % 2 ? 144 : 60;
    return hostLimit;
}
int HostVSync() { return hostVSync; }
void HostLog(const char* text) { hostLog = text; }
constexpr FpsHost testHost{HostLimiter, HostCap, HostFrame, HostLimit, HostVSync, HostLog};

BYTE loop[0x200];
uint32_t lastClock;
int steps, frames, updates, renderCost, stepCost;
double gameTime, seconds;
int64_t started;

void Work(double milliseconds) { const auto end = Now() + int64_t(frequency * milliseconds / 1000); while (Now() < end) {} }

void __fastcall Simulate(BYTE* manager, int, int) {
    if (manager != loop + 4) return; // called twice a step
    ++steps;
    gameTime += CdeclCall<float>(0x56c070);
    const uint32_t clock = CdeclCall<uint32_t>(0x56bed0);
    CHECK(clock >= lastClock);
    lastClock = clock;
    CHECK(StepScale() > 0 && StepScale() <= 1.03f); // never longer than the original's
    Work(stepCost);
    if (Now() - started > frequency * 2) loop[0] = 1;
}

int Render() {
    if (SkipDrawing()) return 0;
    ++frames;
    Work(renderCost);
    return 0;
}

void Update() { ++updates; }
void Nothing() {}

void Run(int rate, int cost, int simulationCost, double low, double high) {
    hostLimit = rate; renderCost = cost; stepCost = simulationCost;
    steps = frames = updates = hostPasses = 0; gameTime = 0; loop[0] = 0;
    CdeclCall<int>(0x56bf10); // the game's own timer set-up
    if (variable) Advance(1);
    const uint32_t clock = CdeclCall<uint32_t>(0x56bed0);
    lastClock = clock;
    const auto ticks = At<int64_t>(0x735450);
    started = StepStart() = frameTime = deadline = Now();
    ThisCall<UINT>(0x4229e0, loop);
    seconds = double(Now() - started) / frequency;
    const double fps = frames / seconds, counted = At<int64_t>(0x735450) - ticks;
    std::printf("limit %3d, drawing %2d ms: %.1f fps, %.1f steps/s, game speed %.3f, clock %.3f, ticks %.1f/s\n", rate, cost, fps,
                steps / seconds, gameTime / seconds, (CdeclCall<uint32_t>(0x56bed0) - clock) / seconds / 1000, counted / seconds);
    CHECK(fps > low && fps < high);
    CHECK(std::fabs(gameTime / seconds - 1) < 0.02);
    CHECK(std::fabs((CdeclCall<uint32_t>(0x56bed0) - clock) / seconds / 1000 - 1) < 0.02);
    CHECK(std::fabs(counted / seconds - 60) < 1.5);
    CHECK(std::abs(updates - int(counted)) <= 2); // scenery loads on ticks, effects run on every step
}

constexpr const char* rates[] = {"60", "144", "1000", "mixed"};

float FrameLength(int test) {
    return test == 0 ? 1.f : test == 1 ? 60 / 144.f : test == 2 ? 0.06f : 0.05f + 0.95f * std::rand() / RAND_MAX;
}

// Keep the heading reference fixed to isolate each native feedback loop.
float Rotation(int test, int air, bool yaw) {
    alignas(16) BYTE bike[3100] = {}, rider[864] = {}, controls[240] = {};
    void* table[27] = {};
    table[26] = reinterpret_cast<void*>(+[]() { return 1; });
    *reinterpret_cast<void***>(rider) = table;
    *reinterpret_cast<BYTE**>(rider + 848) = controls;
    *reinterpret_cast<BYTE**>(bike + 368) = rider;
    *reinterpret_cast<int*>(bike + 2600) = air;
    for (int offset : {68, 136, 156, 176, 196, 220, 228, 232, 236}) *Fields(bike, offset) = 1;
    *Fields(bike, 1216) = 1 / 60.f;
    *Fields(bike, 236) = 0.8f;
    bike[2284] = yaw;
    bike[2568] = yaw && air < 45;
    *Fields(bike, 72 + 4 * yaw) = 2;
    *Fields(bike, 24) = yaw ? 1 : 0;
    *Fields(bike, 32) = yaw ? 10 : 0;
    *Fields(bike, 1428) = yaw ? 10 : 0;
    const auto forces = 0x4c365f + At<int32_t>(0x4c365b);
    const uintptr_t prediction = yaw ? 0x4c8366 : 0x4c7e26;
    const uintptr_t movement = yaw ? 0x4c8753 : 0x4c7fe6;
    const auto predict = prediction + 5 + At<int32_t>(prediction + 1);
    const auto rotate = movement + 5 + At<int32_t>(movement + 1);
    std::srand(1);
    for (double left = 60; left > 0.00001;) {
        frame = std::min(FrameLength(test), float(left));
        left -= frame;
        bikeStep = frame / 60;
        std::memset(bike + 88, 0, 16);
        ThisCall<void>(forces, bike);
        const float speed = *Fields(bike, 72 + 4 * yaw);
        float expected[4];
        ThisCall<void>(predict, bike, expected, bikeStep);
        ThisCall<void>(rotate, bike, bikeStep);
        for (int i = 0; i < 4; ++i) CHECK(std::fabs(expected[i] - Fields(bike, 56)[i]) < 1e-6f);
        CHECK(*Fields(bike, 72 + 4 * yaw) == speed);
        ThisCall<void>(0x4bb060, bike);
    }
    frame = 1;
    return 2 * std::atan2(*Fields(bike, 56 + 4 * yaw), *Fields(bike, 68));
}

float __fastcall NoRoll(void*) { return 0; }

constexpr uintptr_t codeStart = 0x401000, codeEnd = 0x634800; // code and the tables of functions
std::vector<BYTE> Code() { return {&At<BYTE>(codeStart), &At<BYTE>(codeEnd)}; }

void TestRotation() {
    Replace(0x4ba7b0, Nothing); // no wheel forces
    Replace(0x4bde30, NoRoll);
    At<float>(0x6d3dd4) = 0.05f;
    At<float>(0x6d3dcc) = 0.08f;
    At<float>(0x6d3dd8) = At<float>(0x6d3dd0) = 0.1f;
    float native[2][2];
    for (int i : {0, 1})
        for (int yaw : {0, 1}) native[i][yaw] = Rotation(0, i ? 45 : 18, yaw);
    // A foreign limiter must leave every timing hook untouched. Accept only the host's exact entry.
    const auto nativeCall = At<int32_t>(0x422b0d);
    RedirectCall(0x422b0c, Nothing);
    const auto untouched = Code();
    CHECK(Install() && std::strstr(status, "0x422B0C") && Code() == untouched);
    if (std::getenv("MTX_TEST_HOST_FIRST")) {
        host = testHost;
        RedirectCall(0x422b0c, HostLimiter);
    } else At<int32_t>(0x422b0d) = nativeCall;
    // Any other surprise is named too, and nothing is half done
    At<BYTE>(0x4ef2e5) = 0x90;
    const auto surprised = Code();
    CHECK(Install() && std::strstr(status, "0x4EF2E5") && Code() == surprised);
    At<BYTE>(0x4ef2e5) = 0xe8;
    const auto original = Code();
    CHECK(!Install());
    host = testHost;
    FpsMenuRegistered();
    // At 60 the game runs its own code: only the pacing call, the clock's detour, the menu observer and the network tasks differ.
    const auto fixed = Code();
    for (size_t i = 0; i < original.size(); ++i) {
        const uintptr_t address = codeStart + i;
        bool ours = false;
        for (const auto& [start, size] : {std::pair<uintptr_t, size_t>{0x422b0c, 5}, {0x56bed0, 5}, {0x40d0a0, 5}, {0x42c755, 4}, {0x4911bb, 4}})
            ours |= address >= start && address < start + size;
        CHECK(ours || original[i] == fixed[i]);
    }
    for (int64_t tick : {0, 1, 3, 59, 60, 12345, 9999999}) { // the detour gives the original's milliseconds
        Ticks() = tick;
        const uint32_t detoured = CdeclCall<uint32_t>(0x56bed0);
        BYTE jump[5];
        std::memcpy(jump, reinterpret_cast<void*>(0x56bed0), 5);
        WriteBytes(0x56bed0, &original[0x56bed0 - codeStart], 5);
        CHECK(CdeclCall<uint32_t>(0x56bed0) == detoured);
        WriteBytes(0x56bed0, jump, 5);
    }
    Ticks() = 0;
    SetVariable(true);
    CHECK(Code() != fixed);
    SetVariable(false);
    CHECK(Code() == fixed);
    SetVariable(true);
    std::printf("original code at 60 ok, %u changes switched\n", unsigned(patches.size()));
    for (int i : {0, 1}) {
        for (int yaw : {0, 1}) {
            const float reference = native[i][yaw];
            CHECK(reference > 0.2f && reference < 1.5f);
            for (int test = 0; test < 4; ++test) {
                const float angle = Rotation(test, i ? 45 : 18, yaw);
                const double error = std::fabs(double(angle) / reference - 1);
                std::printf("%s air %d at %s: %.8f vs native %.8f (%.7f%%)\n", yaw ? "yaw" : "pitch", i ? 45 : 18, rates[test], angle, reference, error * 100);
                CHECK(test ? error < 0.0001 : angle == reference);
            }
        }
    }
}

// The game's own integration of a jump, with steps of any length.
void TestJump() {
    // Return after the native lateral impulse, before track collision queries.
    Jump(0x4c315c, reinterpret_cast<void(*)()>(0x4c329f));
    At<float>(0x6d3e1c) = 0.5f;
    for (int test = 0; test < 4; ++test) {
        alignas(16) static BYTE bike[3100];
        std::memset(bike, 0, sizeof(bike));
        const auto field = reinterpret_cast<float*>(bike);
        for (int i : {136, 156, 176, 196}) field[i / 4] = 1;
        field[1216 / 4] = 1 / 60.f; // what the forces see
        *reinterpret_cast<int*>(bike + 2600) = 1;
        field[28 / 4] = 12;
        field[68 / 4] = 1; // identity quaternion
        int milliseconds = 0;
        std::srand(1);
        for (double left = 60; left > 0.00001;) {
            const float length = std::min(FrameLength(test), float(left));
            left -= length;
            Advance(length);
            bikeStep = field[1216 / 4] * frame;
            field[44 / 4] = -15; // mxp_grav
            field[1448 / 4] = 2; // constant local roll rate
            ThisCall<void>(0x4c30a0, bike);
            ThisCall<void>(0x4d55b0, bike, bikeStep);
            ThisCall<void>(0x4d56b0, bike, bikeStep);
            ThisCall<void>(0x4bb060, bike);
            milliseconds += int(CdeclCall<float>(0x47c30f + 5 + At<int32_t>(0x47c310)) * 1000);
        }
        std::printf("%-6s steps: lateral %.5f, speed %.5f, height %.5f, race timer %d ms\n",
                    rates[test], field[6], field[7], field[3], milliseconds);
        CHECK(std::fabs(field[6] + 1) < 0.001f);
        CHECK(std::fabs(field[7] + 3) < 0.001f);
        CHECK(std::fabs(field[3] - 4.5f) < 0.001f);
        CHECK(std::abs(milliseconds - 960) <= 1);
    }
}

void TestFade() {
    float ends[2];
    for (int test = 0; test < 2; ++test) {
        float component[64] = {};
        component[188 / 4] = 0.5f; // time left
        component[192 / 4] = 0.1f; // change a step
        component[184 / 4] = 1;
        component[200 / 4] = 0.025f;
        component[204 / 4] = 0.2f;
        for (int i = 0; i < (test ? 100 : 40); ++i) {
            Advance(test ? 0.4f : 1.f);
            reinterpret_cast<void(__fastcall*)(float*)>(At<uint32_t>(0x618350))(component);
        }
        ends[test] = component[184 / 4];
        CHECK(std::fabs(component[196 / 4] - 0.3f) < 0.0001f);
    }
    std::printf("fade ends at %.2f, %.2f\n", ends[0], ends[1]);
    CHECK(std::fabs(ends[0] - ends[1]) < 0.0001f);
}

// The game's own script waits: 30 frames and 500 ms both take half a second.
void TestScriptWait() {
    for (const int kind : {1, 10, 2}) {
        for (int test = 0; test < 4; ++test) {
            alignas(4) BYTE script[256] = {};
            int& state = *reinterpret_cast<int*>(script + 156);
            state = kind;
            *reinterpret_cast<int*>(script + (kind == 2 ? 152 : 144)) = kind == 2 ? 500 : 30;
            At<BYTE>(0x66bbf0) = 0;
            float time = 0;
            while (state && time < 2) {
                const float length = FrameLength(test);
                Advance(length);
                ThisCall<void>(0x40ef40 + 5 + At<int32_t>(0x40ef41), script);
                time += length / 60;
            }
            std::printf("script wait %2d at %-5s: %.3f s\n", kind, rates[test], time);
            CHECK(std::fabs(time - 0.52f) < 0.04f);
        }
    }
}

int __fastcall NoGround(void*, int, int, int) { return 0; }
void __fastcall Take8(void*, int, int, int) {}
void __fastcall Take4(void*, int, int) {}
void __fastcall Take16(void*, int, int, int, int, int) {}
BYTE paused[64];

// The game's own flight of a rider thrown off, without anything to hit.
void TestThrownRider() {
    Replace(0x50a8c0, Take8);
    Replace(0x50a920, Take4);
    Replace(0x50a940, Take4);
    Replace(0x50aa90, NoGround);
    Replace(0x4eeb80, Take16);
    Replace(0x4ab870, Nothing);
    At<BYTE*>(0x6d2c44) = paused;
    float distance[4], height[4];
    for (int test = 0; test < 4; ++test) {
        alignas(16) BYTE rider[256] = {};
        *reinterpret_cast<int*>(rider + 148) = 1;
        *Fields(rider, 28) = 6;
        *Fields(rider, 128) = -0.2f;
        for (float time = 0; time < 0.9999f;) {
            const float length = std::min(FrameLength(test), (1 - time) * 60);
            Advance(length);
            ThisCall<int>(0x4b2778 + 5 + At<int32_t>(0x4b2779), rider);
            time += length / 60;
        }
        distance[test] = *Fields(rider, 12);
        height[test] = *Fields(rider, 16);
        std::printf("thrown rider at %-5s: %.1f along, %.1f down\n", rates[test], distance[test], height[test]);
        CHECK(std::fabs(distance[test] - distance[0]) < 0.05f && std::fabs(height[test] - height[0]) < 0.05f);
    }
}

float travelled;
int __fastcall OneVertex(void*) { return 1; }
void __fastcall MoveParticle(void*, int, int, int, float x, float, float) { travelled += x; }
int __fastcall NoObject(void*, int, int) { return 0; }
int NotSuspended() { return 0; }

// The game's own movement of a particle with drag and a push.
void TestParticle(float drag) {
    Replace(0x41c8e0, NoObject);
    Replace(0x451480, NotSuspended);
    float first[2] = {};
    for (int test = 0; test < 4; ++test) {
        alignas(16) BYTE system[700] = {}, particle[112] = {};
        void* table[16] = {};
        table[14] = reinterpret_cast<void*>(MoveParticle);
        table[15] = reinterpret_cast<void*>(OneVertex);
        *reinterpret_cast<void**>(system) = table;
        *reinterpret_cast<BYTE**>(system + 612) = particle;
        *reinterpret_cast<int*>(system + 448) = 1;
        system[645] = 1;
        *Fields(system, 360) = drag;
        *Fields(system, 544) = 0.05f;
        float* const speed = Fields(particle, 0);
        *speed = 3;
        *Fields(particle, 32) = 100; // life
        travelled = 0;
        for (float time = 0; time < 0.9999f;) {
            const float length = std::min(FrameLength(test), (1 - time) * 60);
            Advance(length);
            reinterpret_cast<void(__fastcall*)(void*, int, float)>(0x57f9f0 + 5 + At<int32_t>(0x57f9f1))(system, 0, CdeclCall<float>(0x56c070));
            time += length / 60;
        }
        if (!test) first[0] = *speed, first[1] = travelled;
        std::printf("particle at %-5s: speed %.3f, travelled %.1f, age %.3f\n", rates[test], *speed, travelled, *Fields(particle, 28));
        CHECK(std::fabs(*speed / first[0] - 1) < 0.0001f && std::fabs(travelled / first[1] - 1) < 0.0001f);
        CHECK(std::fabs(*Fields(particle, 28) - 1) < 0.01f);
    }
}

void TestLapTimer() {
    int manager[80] = {}, connection[1954] = {};
    manager[3] = reinterpret_cast<int>(connection);
    At<int*>(0x6d2bf8) = manager;
    for (int mode : {0, 4}) for (int test = 0; test < 4; ++test) {
        manager[296 / 4] = mode;
        CHECK(ThisCall<bool>(0x4681e0, manager) == (mode != 0));
        alignas(4) BYTE laps[256] = {};
        *reinterpret_cast<int*>(laps + 36) = *reinterpret_cast<int*>(laps + 44) = *reinterpret_cast<int*>(laps + 48) = 1;
        float time = 0;
        while (time < 10) {
            const float length = FrameLength(test);
            Advance(length);
            reinterpret_cast<void(__fastcall*)(BYTE*)>(At<uint32_t>(0x61e4b0))(laps);
            time += length / 60;
        }
        std::printf("%s lap timer at %-5s: %.3f of %.3f s\n", mode ? "network" : "local", rates[test], *Fields(laps, 56), time);
        CHECK(std::fabs(*Fields(laps, 56) - time) < 0.01f);
    }
    At<int*>(0x6d2bf8) = nullptr;
}

void TestAnimations() {
    const int region = At<int>(0x65e74c);
    for (int mode : {1, 0}) {
        At<int>(0x65e74c) = mode;
        const float scale = mode ? 1.f : 1.2f;
        for (int test = 0; test < 4; ++test) {
            alignas(4) BYTE primary[128] = {}, partial[128] = {}, reverse[128] = {};
            alignas(4) BYTE fade[96] = {}, looped[64] = {};
            *reinterpret_cast<int*>(fade + 52) = 1;
            *Fields(fade, 76) = 1 / 60.f;
            *Fields(fade, 80) = 2;
            *Fields(fade, 84) = 1;
            ThisCall<void>(0x56c1b0, looped, 0, 0.f, 0.75f, 1, 0, 1.f);
            void* controller[8] = {};
            controller[1] = primary;
            controller[6] = partial;
            ThisCall<void>(0x56c1b0, primary, 0, 0.f, 2.f, 0, 0, 1.f);
            ThisCall<void>(0x56c1b0, partial, 0, 0.f, 2.f, 0, 0, 0.5f);
            ThisCall<void>(0x56c1b0, reverse, 0, 2.f, 0.f, 0, 0, 1.f);
            std::srand(1);
            for (double left = 60; left > 0.00001;) {
                const float length = std::min(FrameLength(test), float(left));
                left -= length;
                Advance(length);
                ThisCall<void>(0x588290, controller);
                ThisCall<void>(0x5889f0, controller);
                ThisCall<void>(0x56c3e0, reverse);
                ThisCall<void>(0x56c3e0, looped);
                ThisCall<void>(0x56c7f0, fade); // already uses game time
            }
            std::printf("clips at %s: primary %.5f, partial %.5f, reverse %.5f\n", rates[test],
                        *Fields(primary, 24), *Fields(partial, 24), *Fields(reverse, 24));
            CHECK(std::fabs(*Fields(primary, 24) - scale) < 0.0001f);
            CHECK(std::fabs(*Fields(partial, 24) - scale * 0.5f) < 0.0001f);
            CHECK(std::fabs(*Fields(reverse, 24) - (2 - scale)) < 0.0001f);
            CHECK(std::fabs(*Fields(looped, 24) - (scale - 0.75f)) < 0.0001f);
            CHECK(std::fabs(*Fields(fade, 80) - 1) < 0.0001f);
            ThisCall<void>(0x56c170, primary, 0.f);
            ThisCall<void>(0x588290, controller);
            ThisCall<void>(0x56c450, primary, 0.25f);
            CHECK(std::fabs(*Fields(primary, 24) - (scale + 0.25f)) < 0.0001f);
        }
    }
    At<int>(0x65e74c) = region;
}

float WheelieAcceleration(const char*, int) { return 1; }

void TestWheeliePoses() {
    Replace(0x4136f0, WheelieAcceleration);
    alignas(4) BYTE bike[3100] = {}, rider[600] = {}, animation[64] = {}, clip[128] = {};
    *reinterpret_cast<BYTE**>(bike + 368) = rider;
    *reinterpret_cast<BYTE**>(rider + 592) = animation;
    *reinterpret_cast<BYTE**>(animation + 44) = clip;
    *Fields(bike, 1216) = 1 / 60.f;
    for (int pose : {2, 3}) {
        *reinterpret_cast<int*>(bike + 1188) = pose;
        for (int test = 0; test < 4; ++test) {
            ThisCall<void>(0x56c1b0, clip, 0, 0.f, 2.f, 0, 0, 0.f);
            *Fields(clip, 24) = 1;
            for (double left = 6; left > 0.00001;) {
                const float length = std::min(FrameLength(test), float(left));
                left -= length;
                Advance(length);
                ThisCall<float>(0x4bb660, bike);
            }
            CHECK(std::fabs(*Fields(clip, 24) - std::pow(0.75f, 6)) < 0.0001f);
        }
    }
}

uintptr_t Target(uintptr_t call) { return call + 5 + At<int32_t>(call + 1); }

void TestBlockingScripts() {
    Replace(0x4103b0, Take4); // no script symbol table in the mapped image
    BYTE end = 0x24;
    for (uintptr_t call : {0x40fd52, 0x46e872, 0x574e19}) {
        for (int kind : {1, 2, 10}) {
            alignas(4) BYTE script[228] = {};
            *reinterpret_cast<BYTE**>(script + 12) = &end;
            *reinterpret_cast<int*>(script + 156) = kind;
            *reinterpret_cast<int*>(script + (kind == 2 ? 152 : 144)) = kind == 2 ? 16 : 1;
            At<BYTE>(0x66bbf0) = 1;
            sinceTick = 0;
            Advance(0.01f);
            wholeMilliseconds = 0.00025f; // watchdog dump: truncates to zero, no new frame
            CHECK(ThisCall<int>(Target(call), script) == 2);
            CHECK(ThisCall<int>(Target(call), script) == 0);
            CHECK(At<BYTE>(0x66bbf0) == 1);
            // A scheduled script in the same frame must still wait.
            *reinterpret_cast<int*>(script + 156) = kind;
            ThisCall<void>(Target(0x40ef40), script);
            CHECK(*reinterpret_cast<int*>(script + 156) == kind);
        }
    }
    At<BYTE>(0x66bbf0) = 0;
    std::puts("blocking script waits complete without another frame");
}

void TestTrickInput() {
    for (int fps : {60, 144, 240, 1000, 2000}) {
        int history[660] = {}, button[8] = {};
        auto step = [&](float length) {
            Advance(length);
            CdeclCall<float>(Target(0x494980));
            ++At<uint32_t>(0x6d2c4c);
        };
        CdeclCall<void>(0x4946b0);
        CHECK(CdeclCall<unsigned>(0x494130) == 0);
        step(1);
        const auto first = CdeclCall<unsigned>(0x421ff0, 9);
        const auto second = CdeclCall<unsigned>(0x421ff0, 10);
        ThisCall<void>(0x451fd0, history, 9, 1);
        ThisCall<void>(0x4a5960, button, 255);
        auto combo = [&](int window) {
            return ThisCall<BYTE>(0x451de0, history, first, second, window, -1);
        };
        for (int i = 0; i < fps / 2; ++i) {
            step(60.f / fps);
            ThisCall<void>(0x451fd0, history, 9, 1);
        }
        ThisCall<void>(0x451fd0, history, 9, 0);
        ThisCall<void>(0x451fd0, history, 10, 1);
        ThisCall<void>(0x4a5960, button, 0);
        CHECK(ThisCall<int>(0x4a5a50, button) == 500);
        CHECK(!combo(500) && combo(501));
        for (int i = 0; i < 10; ++i) Advance(1); // pause: no gameplay update
        for (uintptr_t call : {0x452e7a, 0x45450a, 0x456026})
            CHECK(CdeclCall<unsigned>(Target(call)) - button[1] == 500);
        CHECK(combo(501) && ThisCall<int>(0x4a5a40, button) == 0);
        step(0.25f);
        CHECK(!combo(501) && ThisCall<int>(0x4a5a40, button) == 4);
        CHECK(ThisCall<BYTE>(0x451cf0, history, second, 5, -1));
    }
    std::puts("trick button edges, combo expiry, pause and reset ok");
}

float markerY;
void __fastcall SetVisible(void*, int, int) {}
void __fastcall DrawMarker(void*, int, float* matrix, int, int, int) { markerY = matrix[13]; }

void TestListScroll() {
    for (uintptr_t slot : {0x6349fc, 0x634a30, 0x634a64}) {
        alignas(16) BYTE list[432] = {}, parent[432] = {}, item[432] = {};
        *reinterpret_cast<BYTE**>(list + 376) = parent;
        *reinterpret_cast<BYTE**>(parent + 76) = item;
        *Fields(parent, 152) = *Fields(item, 152) = 1;
        *Fields(list, 412) = -1;
        *Fields(list, 408) = *Fields(item, 328) = 40;
        *Fields(item, 320) = -1;
        *Fields(list, 400) = 8;
        for (int parts : {1, 4, 25}) {
            for (float target : {16.f, 0.f}) {
                *Fields(item, 196) = target;
                for (int i = 1; i <= 3 * parts; ++i) {
                    Advance(1.f / parts);
                    ThisCall<void>(At<uintptr_t>(slot), list);
                    const float distance = std::min(16.f, 8.f * i / parts);
                    CHECK(std::fabs(*Fields(parent, 196) + (target ? distance : 16 - distance)) < 0.0001f);
                    CHECK(*Fields(list, 400) == 8);
                }
            }
        }
        *Fields(list, 400) = 10000;
        *Fields(item, 196) = 600;
        Advance(0.04f);
        ThisCall<void>(At<uintptr_t>(slot), list);
        CHECK(*Fields(parent, 196) == -600);
    }
    std::puts("native list scrolling, reversal and instant selection ok");
}

void TestMarker() {
    Replace(0x583be0, +[](int) { return 0; }); // no viewport
    Replace(0x57a760, SetVisible);
    Replace(0x57b470, DrawMarker);
    for (int fps : {60, 59, 144, 240, 1000, 0}) {
        alignas(16) BYTE element[1280] = {};
        *reinterpret_cast<int*>(element + 948) = 1;
        *Fields(element, 296) = *Fields(element, 300) = *Fields(element, 1128) = 1;
        *Fields(element, 1072) = 9.5f;
        *reinterpret_cast<int*>(element + 1076) = 400;
        const float velocity[] = {0, 0.16f, 0};
        std::memcpy(element + 968, velocity, sizeof velocity);
        Ticks() = 0;
        sinceTick = 0;
        for (double left = 60; left > 0.00001;) {
            const float length = std::min(fps ? 60.f / fps : FrameLength(3), float(left));
            left -= length;
            Advance(length);
            ThisCall<void>(At<uintptr_t>(0x63474c), element);
            CHECK(!std::memcmp(element + 968, velocity, sizeof velocity));
            CHECK(std::fabs(markerY - 9.5 * std::sin((GameTime() % 400) * 3.14159265 / 200)) < 0.001);
        }
        CHECK(std::fabs(*Fields(element, 960) - std::fmod(velocity[1] * 60, 6.2831855f)) < 0.0002f);
        *Fields(element, 968) = 0.03f;
        *Fields(element, 976) = -0.02f;
        Advance(0.5f);
        ThisCall<void>(At<uintptr_t>(0x63474c), element);
        CHECK(*Fields(element, 956) == 0.015f && *Fields(element, 964) == -0.01f);
    }
    std::puts("3D spin and hover ok");
}

void __fastcall SelectClip(BYTE* animation, int, unsigned id, float, int, int, float, float) {
    *reinterpret_cast<unsigned*>(*reinterpret_cast<BYTE**>(animation + 44) + 48) = id;
}

void TestWhip() {
    Replace(0x4348d0, SelectClip); // no asset manager; seek the native clip
    At<float>(0x6d3d34) = 0.25f;
    At<float>(0x6d3d38) = 0.5f / At<float>(0x617040);
    At<float>(0x6d3cb4) = 1;
    for (int fps : {60, 59, 144, 240, 1000, 0}) {
        alignas(16) BYTE bike[3100] = {}, rider[960] = {}, model[1240] = {}, animation[160] = {}, clip[128] = {};
        int status[10] = {};
        status[8] = 1;
        void* table[27] = {};
        table[26] = reinterpret_cast<void*>(+[]() { return 0; });
        *reinterpret_cast<void***>(rider) = table;
        *reinterpret_cast<BYTE**>(bike + 368) = rider;
        *reinterpret_cast<BYTE**>(rider + 844) = model;
        *reinterpret_cast<int**>(model + 1228) = status;
        *reinterpret_cast<BYTE**>(rider + 592) = *reinterpret_cast<BYTE**>(rider + 916) = animation;
        *reinterpret_cast<BYTE**>(animation + 44) = clip;
        ThisCall<void>(0x56c1b0, clip, 0, 0.f, 2.f, 0, 0, 0.f);
        *Fields(bike, 136) = 1;
        int& mode = *reinterpret_cast<int*>(bike + 0x9e4);
        mode = 1;
        float expected = 0, impulse = 0;
        for (float stick : {0.f, 1.f, -1.f, 0.f, 1.f}) {
            *Fields(bike, 0xaec) = stick;
            for (double left = 6; left > 0.00001;) {
                const float length = std::min(fps ? 60.f / fps : FrameLength(3), float(left));
                left -= length;
                Advance(length);
                *Fields(bike, 88) = 0;
                ThisCall<void>(0x4c0040, bike);
                impulse += *Fields(bike, 88) * length;
                const float pose = *Fields(bike, 0x9e8);
                CHECK(std::fabs(*Fields(clip, 24) - std::fabs(pose)) < 0.00001f);
                CHECK(*reinterpret_cast<unsigned*>(clip + 48) == (pose < 0 ? 0xb2015a15u : 0x7c0166f4u));
            }
            expected += (-stick * 0.5f - expected) * (1 - std::pow(0.75f, 6));
            CHECK(std::fabs(*Fields(bike, 0x9e8) - expected) < 0.0001f);
            CHECK(std::fabs(impulse - expected) < 0.0001f);
        }
        bike[0x438] = 1;
        *Fields(bike, 0x43c) = 0.1f;
        Advance(0.001f);
        ThisCall<void>(0x4c0040, bike);
        CHECK(mode == 4);
        *Fields(bike, 88) = 0;
        const float before = *Fields(bike, 0x9e8);
        ThisCall<void>(0x4c0040, bike);
        CHECK(std::fabs(*Fields(bike, 0x9e8) + 0.1f) < 1e-6f);
        CHECK(std::fabs(*Fields(bike, 88) * frame + before + 0.1f) < 1e-5f);
    }
    std::puts("air steering, clip seeks and recovery torque ok");
}

void TestBikeTiming() {
    alignas(16) int bike[800] = {};
    auto bytes = reinterpret_cast<BYTE*>(bike);
    *Fields(bytes, 1356) = *Fields(bytes, 2816) = 1;
    At<float>(0x65a808) = 0;
    At<float>(0x65a80c) = 10;
    At<float>(0x6d3e54) = At<float>(0x6d3e24) = At<float>(0x6d3d78) = 1;
    for (float stick : {10.f, -10.f, 20.f, -20.f}) {
        *Fields(bytes, 0xaec) = stick;
        *Fields(bytes, 0x8b8) = 0;
        Advance(1);
        ThisCall<void>(0x4bc750, bike, 1);
        const float reference = *Fields(bytes, 0x8b8);
        CHECK(reference * stick > 0);
        *Fields(bytes, 0x8b8) = 0;
        for (int i = 1; i <= 4; ++i) {
            Advance(0.25f);
            ThisCall<void>(0x4bc750, bike, 1);
            CHECK(std::fabs(*Fields(bytes, 0x8b8) - reference * i / 4) < 1e-6f);
        }
    }
    int preload[10] = {};
    preload[5] = 4;
    preload[2] = preload[7] = 3;
    bike[0xa28 / 4] = 2;
    bike[0xae0 / 4] = 8;
    sinceTick = 0;
    for (int i = 1; i <= 16; ++i) {
        Advance(0.25f);
        ThisCall<void>(Target(0x4c4463), bike, 1);
        ThisCall<void>(Target(0x4c2b87), bike);
        if (i <= 4) ThisCall<void>(Target(0x4c2d94), preload);
        CHECK(preload[5] == (i < 4 ? 4 : 0));
        CHECK(bike[0xa28 / 4] == 2 + i / 4);
        CHECK(bike[0xae0 / 4] == std::max(0, 8 - 5 * (i / 4)));
    }
    bike[0xa28 / 4] = 0;
    bike[0xae0 / 4] = 59;
    for (int i = 1; i <= 8; ++i) {
        Advance(0.25f);
        ThisCall<void>(Target(0x4c2b87), bike);
        CHECK(bike[0xae0 / 4] == (i < 4 ? 59 : 60));
    }
}

int traces;
bool hitTrack;
int __fastcall TraceTrack(float* ray, int, int, int) {
    ++traces;
    if (!hitTrack) return 0;
    for (int i = 0; i < 4; ++i) ray[30 + i] = (ray[i] + ray[4 + i]) * 0.5f;
    return 1;
}

void TestLanding() {
    Replace(0x50aa90, TraceTrack);
    float position[] = {0, 5, 0, 1}, velocity[] = {10, 0, 0, 0};
    for (int fps : {60, 59, 144, 240, 1000, 0}) {
        LandingPrediction state{};
        sinceTick = 0;
        hitTrack = false;
        int ticks = 0;
        double elapsed = 0;
        while (ticks < 11) {
            Advance(fps ? 60.f / fps : FrameLength(3));
            ticks += Ticked();
            traces = 0;
            hitTrack = ticks >= 6;
            ThisCall<void>(Target(0x4c0441), &state, position, velocity, 9.8f, 1);
            if (ticks < 6) {
                CHECK(!state.valid && state.age == 0);
                CHECK(std::fabs(state.horizon - 0.2f * std::min(ticks, 5)) < 1e-6f);
                CHECK(ticks ? traces > 0 : traces == 0);
            } else if (ticks == 6 && Ticked()) {
                std::printf("landing %d: horizon %.6f, hit x %.6f, time %.6f\n", fps, state.horizon, state.point[0], state.remaining);
                CHECK(state.valid && !state.age && traces == 1);
                CHECK(std::fabs(state.remaining - 0.5f) < 1e-5f);
                CHECK(std::fabs(state.point[0] - 5) < 0.001f);
            } else if (ticks < 11) {
                elapsed += stepSeconds;
                CHECK(state.valid && state.age == ticks - 6 && traces == 0);
                CHECK(std::fabs(state.remaining - (0.5 - elapsed)) < 1e-5);
            } else {
                CHECK(state.valid && !state.age && traces == 1);
                CHECK(std::fabs(state.horizon - (0.5 - elapsed) / 2) < 1e-5);
                CHECK(std::fabs(state.remaining - 1.5f * state.horizon) < 1e-5f);
            }
        }
    }
    std::puts("landing misses, horizon, reacquisition and fifth-tick refresh ok");
}

void TestRiderPose() {
    alignas(16) BYTE bike[3100] = {}, rider[960] = {}, skeleton[192] = {};
    void* table[27] = {};
    table[26] = reinterpret_cast<void*>(+[]() { return 1; });
    *reinterpret_cast<void***>(rider) = table;
    *reinterpret_cast<BYTE**>(bike + 368) = rider;
    *reinterpret_cast<BYTE**>(rider + 916) = skeleton;
    At<int>(0x6d3e20) = 2;
    At<float>(0x6d3d04) = 0.5f;
    At<float>(0x6d3d4c) = 1;
    At<float>(0x6d3d5c) = 0;
    for (int parts : {1, 4, 16}) {
        *Fields(bike, 2224) = 0;
        for (int phase : {1, 0}) {
            *reinterpret_cast<int*>(bike + 2588) = phase;
            for (int i = 0; i < parts; ++i) {
                Advance(1.f / parts);
                ThisCall<void>(0x4bc2a0, bike);
            }
            CHECK(std::fabs(*Fields(skeleton, 40) - (phase ? 0.05f : 0.045f)) < 1e-5f);
            CHECK(std::fabs(*Fields(skeleton, 52) - (phase ? 0.1f : 0.09f)) < 1e-5f);
        }
    }
    for (int fps : {60, 700, 1500}) {
        SetVariable(fps != 60);
        *Fields(bike, 2216) = 0.5f;
        *Fields(bike, 2224) = 0.25f;
        for (int i = 0; i < fps / 5; ++i) {
            // First contact, then sustained ground with a neutral pose target.
            *reinterpret_cast<int*>(bike + 2600) = -2 * (i * 60 / fps);
            Advance(60.f / fps);
            ThisCall<void>(0x4bc2a0, bike);
            const float decay = std::pow(0.9f, (i + 1) * 60.f / fps);
            CHECK(std::fabs(*Fields(skeleton, 40) - 0.5f * decay) < 1e-5f);
            CHECK(std::fabs(*Fields(skeleton, 52) - 0.25f * decay) < 1e-5f);
        }
    }
}

void TestReplay() {
    BYTE samples[8] = {}, input[800] = {};
    uintptr_t replay[16] = {};
    replay[8] = 1;
    replay[9] = replay[11] = replay[12] = reinterpret_cast<uintptr_t>(samples);
    replay[10] = replay[9] + sizeof samples;
    sinceTick = 0;
    for (int i = 1; i <= 8; ++i) {
        Advance(0.25f);
        input[624] = i;
        At<BYTE>(0x6d3e85) = i == 8;
        ThisCall<void>(Target(0x43993e), replay, input);
        CHECK(replay[11] == replay[9] + 4 * (i / 4));
    }
    CHECK(samples[0] == 4 && samples[4] == 8 && samples[3] == 128);
    for (int i = 1; i <= 9; ++i) {
        Advance(0.25f);
        ThisCall<void>(Target(0x4398cb), replay, input);
        CHECK(replay[12] == replay[9] + 4 * (i / 4));
        CHECK(At<BYTE>(0x6d3e85) == (i == 4));
        CHECK(replay[8] == (i <= 8));
    }
    // Scrub a paused replay with one byte of recorded state per sample.
    BYTE saved[208];
    std::memcpy(saved, reinterpret_cast<void*>(0x65a970), sizeof saved);
    alignas(4) BYTE controls[900] = {};
    BYTE output = 0;
    controls[6] = 1;
    *Fields(controls, 888) = 64;
    auto& cursor = At<int>(0x65a978);
    At<BYTE>(0x65a975) = 1;
    At<int>(0x65a97c) = 512;
    At<int>(0x65a980) = 3;
    At<int>(0x65a984) = 0;
    At<BYTE*>(0x65a970 + 184) = &output;
    At<BYTE*>(0x65a970 + 188) = samples;
    At<int>(0x65a970 + 192) = 1;
    cursor = 0;
    sinceTick = 0;
    for (int i = 1; i <= 4; ++i) {
        Advance(0.25f);
        ThisCall<void>(Target(0x48b867), controls);
        CHECK(cursor == (i < 4 ? 0 : 256) && *Fields(controls, 888) == 64);
    }
    Advance(0.25f);
    for (int button : {544, 640}) {
        controls[button] = 1;
        ThisCall<void>(Target(0x48b867), controls);
        CHECK(!controls[button] && cursor == (button == 544 ? 0 : 256));
    }
    Replace(0x40fd90, +[](const char*, int, int, int) { return 1; }); // replay overlay script
    for (int paused : {0, 1}) {
        controls[512] = controls[592] = 1;
        ThisCall<void>(Target(0x48b867), controls);
        CHECK(At<BYTE>(0x65a975) == paused && cursor == 256);
    }
    std::memcpy(reinterpret_cast<void*>(0x65a970), saved, sizeof saved);
    std::puts("replay samples, extra step, toggles and scrub controls ok");
}

void TestAI() {
    At<float>(0x6d3c60) = 2;
    At<float>(0x6d3c68) = 0.04f;
    At<float>(0x6d3c58) = 0.01f;
    for (int parts : {1, 4, 16}) {
        sinceTick = 0;
        alignas(16) int bike[800] = {}, path[64] = {};
        auto bytes = reinterpret_cast<BYTE*>(bike);
        bike[1248 / 4] = reinterpret_cast<int>(path);
        bike[2696 / 4] = 3;
        *Fields(bytes, 1432) = 10;
        *Fields(bytes, 1412) = 2;
        bike[2776 / 4] = 1; // already braking; the press itself resets age to zero
        for (int i = 1; i <= 3 * parts; ++i) {
            Advance(1.f / parts);
            ThisCall<void>(Target(0x4c35e0), bike);
            CHECK(*Fields(bytes, 1412) == std::max(0, 2 - i / parts));
            CHECK(bike[2776 / 4] == (i <= 2 * parts));
            CHECK(bike[2772 / 4] == i / parts);
            const int release = 2 * parts + 1;
            CHECK(bike[2780 / 4] == i / parts - (i >= release ? release / parts : 0));
            CHECK(bike[2648 / 4] == i / parts && bike[2656 / 4] == i / parts);
            CHECK(bike[2700 / 4] == i / parts && bike[2696 / 4] == (i == 3 * parts ? 0 : 3));
        }
        *Fields(bytes, 1412) = 5;
        *Fields(bytes, 1432) = 4;
        Advance(0.25f);
        ThisCall<void>(Target(0x4c35e0), bike);
        CHECK(*Fields(bytes, 1412) == 0);
        bike[2696 / 4] = 3;
        bike[2568 / 4] = 1;
        *Fields(bytes, 2816) = *Fields(bytes, 2756) = 1;
        for (float stick : {-20.f, -10.f, 10.f, 20.f}) {
            sinceTick = 0;
            *Fields(bytes, 1408) = std::copysign(0.03f, stick);
            *Fields(bytes, 2544) = std::copysign(0.2f, stick);
            *Fields(bytes, 2232) = 0;
            for (int i = 1; i <= parts; ++i) {
                *Fields(bytes, 2796) = stick;
                Advance(1.f / parts);
                ThisCall<void>(Target(0x4c35e7), bike);
                const float ramp = std::fabs(stick) > 15 ? 0.1f : At<float>(0x61cedc);
                CHECK(std::fabs(*Fields(bytes, 2232) - std::copysign(ramp, stick) * i / parts) < 1e-5f);
                CHECK(std::fabs(std::fabs(*Fields(bytes, 1408)) - std::max(0.f, 0.03f - 0.04f * i / parts)) < 1e-5f);
            }
            CHECK(std::fabs(std::fabs(*Fields(bytes, 2544)) - 0.19f) < 1e-5f);
        }
    }
    std::puts("AI braking, avoidance, steering and recovery ok");
}

int controlsForTrick[180];
int* __fastcall TrickInput(void*) { return controlsForTrick; }

void TestTrickWindows() {
    alignas(16) int bike[800] = {};
    void* table[28] = {};
    table[27] = reinterpret_cast<void*>(TrickInput);
    auto rider = table;
    bike[368 / 4] = reinterpret_cast<int>(&rider);
    int& age = bike[2588 / 4];
    int& mode = bike[1188 / 4];
    At<int>(0x6d3c90) = 0;
    At<int>(0x6d3c8c) = At<int>(0x6d3c20) = 0;
    At<float>(0x6d3c88) = At<float>(0x6d3c24) = 1;
    At<float>(0x6d3d80) = At<float>(0x6d3d84) = 0.01f;
    Replace(0x4136c0, +[](int, int) { return 0.01f; });
    sinceTick = 0;
    age = -1;
    for (int i = 1; i <= 4; ++i) {
        Advance(0.25f);
        ThisCall<void>(Target(0x4c3615), bike);
        CHECK(age == (i == 4 ? 0 : -1));
    }
    bike[560 / 4] = bike[856 / 4] = 1; // both wheels clear
    for (int trick : {2, 3}) {
        for (int pressed : {0, 1}) {
            mode = trick;
            age = 1;
            bike[2768 / 4] = controlsForTrick[364 / 4] = pressed;
            float& balance = *Fields(reinterpret_cast<BYTE*>(bike), 2584);
            balance = 0;
            for (int i = 1; i <= 48; ++i) {
                Advance(0.25f);
                ThisCall<void>(Target(0x4c3615), bike);
                CHECK(age == 1 + i / 4 && mode == trick);
                const float sign = (trick == 2) == bool(pressed) ? -1.f : 1.f;
                CHECK(std::fabs(balance - sign * 0.0025f * i) < 1e-5f);
            }
        }
    }
    std::puts("wheelie lockout, age and balance ok");
}

void TestPlayerControls() {
    Replace(0x401a40, Nothing); // clutch debug print uses the unmapped game CRT state
    alignas(16) int bike[800] = {}, world[310] = {}, race[12] = {};
    auto bytes = reinterpret_cast<BYTE*>(bike);
    void* table[28] = {};
    table[27] = reinterpret_cast<void*>(TrickInput);
    auto rider = table;
    bike[368 / 4] = reinterpret_cast<int>(&rider);
    int* preload = bike + 1028 / 4;
    preload[9] = reinterpret_cast<int>(bike);
    preload[7] = 3;
    world[300] = reinterpret_cast<int>(race);
    race[7] = 1;
    At<int*>(0x6d2c28) = world;
    bike[2620 / 4] = 1;
    std::memset(controlsForTrick, 0, sizeof controlsForTrick);
    controlsForTrick[612 / 4] = 128;
    controlsForTrick[580 / 4] = 192;
    int& throttle = controlsForTrick[428 / 4];
    int& clutch = controlsForTrick[172 / 4];
    int& compress = controlsForTrick[256 / 4];
    auto steer = [&] {
        Advance(0.25f);
        ThisCall<void>(Target(0x4c3606), bike, 1);
    };
    sinceTick = 0;
    bike[2628 / 4] = bike[2632 / 4] = 1;
    throttle = 1;
    for (int i = 1; i <= 4; ++i) {
        steer();
        CHECK(bike[2628 / 4] == (i < 4) && bike[2632 / 4] == (i < 4));
        CHECK(!bike[2768 / 4] && *Fields(bytes, 2796) == 0);
    }
    steer();
    CHECK(bike[2768 / 4] && *Fields(bytes, 2796) == 8);
    bike[2628 / 4] = -1;
    steer();
    CHECK(bike[2628 / 4] == -1 && !bike[2768 / 4]);
    throttle = 0;
    steer();
    CHECK(!bike[2628 / 4]);
    clutch = compress = 1;
    steer();
    CHECK(preload[5] == 2 && bike[2784 / 4] == 1);
    for (int i = 1; i <= 4; ++i) {
        steer();
        CHECK(preload[3] == i / 4 && bike[2784 / 4] == 1 + i / 4);
    }
    throttle = 1;
    clutch = compress = 0;
    steer();
    CHECK(!Ticked() && preload[5] == 3 && bike[2784 / 4] == -1);
    steer();
    CHECK(preload[5] == 4 && bike[2784 / 4] == 0);
    controlsForTrick[580 / 4] = 255;
    *Fields(bytes, 1432) = 10;
    sinceTick = 0;
    for (int i = 1; i <= 120; ++i) {
        steer();
        CHECK(bike[2772 / 4] == i / 4);
        CHECK(bytes[2652] == (i < 120));
        CHECK(bike[2656 / 4] == (i < 120 ? i / 4 : 0));
        CHECK(bike[2648 / 4] == (i == 1)); // player lean edge, not a held timer
    }
    throttle = 0;
    steer();
    CHECK(!Ticked() && !bike[2772 / 4] && !bytes[2652]);

    // Letting go of a lean brakes the turn once; staying neutral brakes it at a steady rate.
    int contact[16] = {};
    bike[1456 / 4] = reinterpret_cast<int>(contact);
    bike[2940 / 4] = 10;
    *Fields(bytes, 1216) = 1 / 60.f;
    *Fields(bytes, 784) = *Fields(bytes, 72) = 1; // turning about X at 1 rad/s
    *Fields(bytes, 2904) = 0.25f;
    *Fields(bytes, 2928) = 0.5f;
    auto turnLost = [&] {
        *Fields(bytes, 88) = 0;
        ThisCall<void>(0x4baa60, bike);
        return -*Fields(bytes, 88) * (variable ? bikeStep : *Fields(bytes, 1216));
    };
    controlsForTrick[580 / 4] = 128;
    steer();
    CHECK(bike[2648 / 4] == 1 && !bike[2644 / 4] && std::fabs(turnLost() - 0.5f) < 1e-5f);
    for (int i = 0; i < 4; ++i) {
        steer();
        CHECK(!bike[2648 / 4] && std::fabs(turnLost() - 0.25f * 0.25f) < 1e-5f);
    }
    bike[2648 / 4] = 1;
    leanReleaseStep = 1 / 60.f; // AI: the age stays above zero for whole ticks
    CHECK(std::fabs(turnLost() - 0.5f * 0.25f) < 1e-5f);
    // Exercise the real control and torque paths, not just the input timer.
    table[26] = reinterpret_cast<void*>(+[]() { return 0; });
    throttle = 255;
    *Fields(bytes, 2908) = 1.5f;
    *Fields(bytes, 1428) = 10;
    for (int fps : {60, 700, 1500}) {
        SetVariable(fps != 60);
        for (int stick : {0, 255}) {
            controlsForTrick[580 / 4] = stick;
            sinceTick = 0;
            // Hold both past the native half-second throttle-turn window.
            controlsForTrick[364 / 4] = 255;
            for (int i = 0; i < fps * 3 / 5; ++i) {
                Advance(60.f / fps);
                ThisCall<void>(Target(0x4c3606), bike, 1);
                turnLost();
            }
            controlsForTrick[364 / 4] = 0;
            Advance(60.f / fps);
            ThisCall<void>(Target(0x4c3606), bike, 1);
            for (int tap = 0; tap < 4; ++tap) {
                float impulse = 0;
                for (int i = 0; i < fps / 10; ++i) {
                    controlsForTrick[364 / 4] = i < fps / 20 ? 255 : 0;
                    // A donut can end after the press but before the next tick.
                    const bool donut = tap == 3 && fps > 60 && !i;
                    *Fields(bytes, 1428) = donut ? 0.f : 10.f;
                    Advance(60.f / fps);
                    ThisCall<void>(Target(0x4c3606), bike, 1);
                    CHECK((*Fields(bytes, 2672) != 0) == donut);
                    const float torque = turnLost();
                    if (i < fps / 20) impulse += torque;
                }
                CHECK(std::fabs(impulse - (stick ? 1.5f : -1.5f)) < 1e-5f);
            }
        }
    }
    // Feed the resulting yaw back through the game's donut threshold. A full
    // native push crosses it, then the next push waits until yaw drops again.
    At<float>(0x6d3dc8) = 2.5f;
    At<float>(0x6d3dc4) = 5400.f;
    *Fields(bytes, 1428) = *Fields(bytes, 1432) = 0;
    controlsForTrick[364 / 4] = 255;
    for (int fps : {60, 144, 700, 1500}) {
        SetVariable(fps != 60);
        for (int stick : {0, 255}) {
            controlsForTrick[580 / 4] = stick;
            sinceTick = 0;
            float& yaw = *Fields(bytes, 72);
            yaw = 0;
            const float push = stick ? -3.75f : 3.75f;
            for (int i = 1; i <= fps; ++i) {
                Advance(60.f / fps);
                ThisCall<void>(Target(0x4c3606), bike, 1);
                CHECK(*Fields(bytes, 2672) == 1);
                yaw -= turnLost();
                const int elapsed = i > fps / 2 ? i - fps / 2 : i;
                CHECK(std::fabs(yaw - (elapsed * 60 >= fps ? push : 0)) < 1e-5f);
                if (i == fps / 2) yaw = 0;
            }
        }
    }
    At<int*>(0x6d2c28) = nullptr;

    BYTE savedFactor[5];
    std::memcpy(savedFactor, &At<BYTE>(0x4136f0), sizeof savedFactor);
    Replace(0x4136f0, +[](const char*, int) { return 0.8f; });
    for (int parts : {1, 4, 16}) {
        bike[2676 / 4] = 1;
        *Fields(bytes, 1432) = 20;
        *Fields(bytes, 24) = 10;
        *Fields(bytes, 72) = -2;
        for (int i = 0; i < parts; ++i) {
            Advance(1.f / parts);
            ThisCall<void>(Target(0x4c3606), bike, 1);
        }
        CHECK(std::fabs(*Fields(bytes, 24) - 8) < 1e-5f && std::fabs(*Fields(bytes, 72) + 1.6f) < 1e-5f);
    }
    std::memcpy(&At<BYTE>(0x4136f0), savedFactor, sizeof savedFactor);
    std::puts("input locks, clutch release, preload transitions and finish damping ok");
}

// Execute the game's timestamp store and unsigned elapsed-time subtraction.
extern "C" { void __fastcall SoundStart(void*); unsigned __fastcall SoundElapsed(void*); }
asm(".text\n@SoundStart@4:\n push %ecx\n push %ebx\n push %esi\n push %edi\n mov %ecx,%esi\n mov $0x4cb379,%eax\n jmp *%eax\n"
    "@SoundElapsed@4:\n push %esi\n mov %ecx,%esi\n mov $0x4cc671,%eax\n call *%eax\n mov %edx,%eax\n pop %esi\n ret\n");

void TestSoundClock() {
    int riders[2][64] = {};
    const BYTE saved = At<BYTE>(0x4cc67d);
    At<BYTE>(0x4cc67d) = 0xc3;
    sinceTick = 0;
    Ticks() = 0xfffffffe;
    SoundStart(riders[0]);
    for (int i = 1; i <= 12; ++i) {
        Advance(i % 2 ? 0.125f : 0.375f);
        if (i == 4) SoundStart(riders[1]);
        CHECK(SoundElapsed(riders[0]) == unsigned(i / 4));
        if (i >= 4) CHECK(SoundElapsed(riders[1]) == unsigned(i / 4 - 1));
    }
    At<BYTE>(0x4cc67d) = saved;
    Ticks() = ticksSeen = 0;
    std::puts("independent engine sound timestamps across wrap ok");
}

int peer[1840], localPlayer[16];
int* __fastcall Peer(void*, int, void*) { return peer; }
int* __fastcall LocalPlayer(void*) { return localPlayer; }

extern "C" void __fastcall CrashBlend(void*, uintptr_t);
asm(".text\n@CrashBlend@8:\n push %esi\n mov %ecx,%esi\n call *%edx\n pop %esi\n ret\n");

void TestCrashBlend() {
    for (bool local : {true, false}) {
        const uintptr_t start = local ? 0x4b26f5 : 0x4b7652;
        BYTE& end = At<BYTE>(local ? 0x4b271a : 0x4b7677);
        const BYTE saved = end;
        end = 0xc3;
        float rider[342] = {};
        float* blend = rider + (local ? 0x550 : 0x258) / 4;
        blend[1] = 0.03f;
        for (int fps : {60, 144, 700, 1500, 0}) {
            blend[0] = 1;
            double elapsed = 0;
            while (elapsed < 36) {
                const float length = fps ? 60.f / fps : FrameLength(3);
                Advance(length);
                elapsed += length;
                const float before = blend[0];
                CrashBlend(rider, start);
                if (before > 0) CHECK(std::fabs(blend[0] - (1 - 0.03 * elapsed)) < 0.00005);
                else CHECK(blend[0] == before);
            }
            CHECK(blend[0] <= 0);
        }
        end = saved;
    }
    std::puts("local and remote crash camera transition and expiry ok");
}

void TestRemoteBike() {
    alignas(16) int bike[800] = {}, rider[240] = {}, status[12] = {}, model[64] = {};
    bike[368 / 4] = reinterpret_cast<int>(rider);
    bike[1456 / 4] = reinterpret_cast<int>(model);
    bike[1224 / 4] = 1;
    rider[848 / 4] = reinterpret_cast<int>(status);
    for (int i : {96, 116, 136, 156}) *Fields(reinterpret_cast<BYTE*>(rider), i) = 1;
    sinceTick = 0;
    for (int i = 1; i <= 8; ++i) {
        Advance(0.25f);
        status[8] = i > 4;
        ThisCall<int>(Target(0x4b7779), bike, nullptr);
        CHECK(bike[1224 / 4] == 1);
        CHECK(bike[2600 / 4] == (i <= 4 ? -i / 4 : 1 + (i == 8)));
    }
    bike[2600 / 4] = 0;
    Advance(0.25f);
    ThisCall<int>(Target(0x4b7779), bike, nullptr);
    CHECK(bike[2600 / 4] == 1);
}

void TestRemote() {
    int manager[80] = {};
    float world[320] = {}, local[48] = {};
    At<int*>(0x6d2bf8) = manager;
    At<float*>(0x6d2c28) = world;
    world[313] = 1.f / 60;
    peer[7328 / 4] = 32;
    localPlayer[6] = reinterpret_cast<int>(local);
    local[40] = 1;
    Replace(0x42bcf0, Peer);
    Replace(0x46b370, LocalPlayer);
    Replace(0x4a2b30, +[](int) { return 0.f; });
    for (uintptr_t slot : {0x61d224, 0x61d228, 0x62bd88}) {
        for (int parts : {1, 4, 32}) {
            alignas(16) int remote[160] = {}, player[8] = {};
            float object[64] = {};
            auto bytes = reinterpret_cast<BYTE*>(remote);
            remote[3] = reinterpret_cast<int>(object);
            remote[616 / 4] = reinterpret_cast<int>(player);
            remote[532 / 4] = 1;
            sinceTick = 0;
            for (int i = 1; i <= 4 * parts; ++i) {
                Advance(1.f / parts);
                *Fields(bytes, 536) = stepSeconds;
                *Fields(bytes, 48) = frame;
                *Fields(bytes, 80) = object[16];
                ThisCall<void>(At<uintptr_t>(slot), remote);
                CHECK(remote[528 / 4] == i / parts && *Fields(bytes, 536) == stepSeconds);
                const float gain = slot == 0x61d228 ? 1000.f / 960 : 1;
                CHECK(std::fabs(object[16] - gain * i / parts) < 1e-4f);
            }
            if (slot == 0x61d224) {
                bytes[620] = 1;
                At<int>(0x65a804) = 16;
                for (int i = 1; i <= 2 * parts; ++i) {
                    Advance(1.f / parts);
                    ThisCall<void>(At<uintptr_t>(slot), remote);
                    CHECK(remote[624 / 4] == 16 * (i / parts) && bytes[620] == (i < 2 * parts));
                }
            }
        }
    }
    At<int*>(0x6d2bf8) = nullptr;
    At<float*>(0x6d2c28) = nullptr;
    std::puts("remote motion, sample history and startup delay ok");
}

int packetsRead, movesSent, movesRelayed, flushes;
void ReadPackets() { ++packetsRead; }
void __fastcall SendMove(void*) { ++movesSent; }
void RelayMoves() { ++movesRelayed; }
int __fastcall Flush(void*, int, int periodic) { flushes += periodic; return 0; }

void TestNetworkRate() {
    alignas(4) BYTE connection[5200] = {};
    void* table[2] = {nullptr, reinterpret_cast<void*>(ReadPackets)};
    *reinterpret_cast<void**>(connection) = table;
    void* task[8] = {};
    task[7] = connection;
    Replace(0x536c80, SendMove);
    Replace(0x48d320, RelayMoves);
    Replace(0x42bdb0, Flush);
    for (int parts : {1, 4, 16}) {
        int& counted = *reinterpret_cast<int*>(connection + 5136);
        counted = packetsRead = movesSent = movesRelayed = flushes = 0;
        sinceTick = 0;
        for (int i = 1; i <= 60 * parts; ++i) {
            Advance(1.f / parts);
            CdeclCall<void>(At<uintptr_t>(0x42c755), task);
            CdeclCall<void>(At<uintptr_t>(0x4911bb), task);
            ThisCall<void>(Target(0x5370ed), task);
            ThisCall<void>(Target(0x42c5f3), task, 1);
            CHECK(counted == i / parts && packetsRead == i);
        }
        CHECK(movesSent == 60 && movesRelayed == 60 && flushes == 60);
    }
    // One minute per schedule. Check discrete events, not just the fractional game clock.
    for (int draws : {3540, 3570, 3600}) {
        const auto start = Ticks();
        sinceTick = 0;
        movesSent = movesRelayed = flushes = 0;
        for (int i = 0; i < draws; ++i) {
            const float length = draws == 3600 ? (i % 2 ? 0.984375f : 1.015625f) : 3600.f / draws;
            StartFrame(length);
            for (;;) {
                CHECK(sinceTick >= 0 && sinceTick < 1);
                CdeclCall<void>(At<uintptr_t>(0x4911bb), task);
                ThisCall<void>(Target(0x5370ed), task);
                ThisCall<void>(Target(0x42c5f3), task, 1);
                if (!undrawn) break;
                EndFrame();
            }
            CHECK(!SkipDrawing());
            CHECK(std::abs(double(Ticks() - start) - (i + 1) * 3600.0 / draws) < 1);
        }
        CHECK(Ticks() - start == 3600);
        CHECK(movesSent == 3600 && movesRelayed == 3600 && flushes == 3600);
    }
    std::puts("packets read every step, sent and counted at 60 Hz ok");
}

int __fastcall KnownPlayer(void*) { return 1; }
int* __fastcall FindPlayer(void*, int, int) { return peer; }

// Packets stop arriving: the rider must wait at the newest one, not jump back from it.
void TestLatePackets() {
    for (uintptr_t helper : {0x41c930, 0x535ca0, 0x431b40, 0x431bb0}) Replace(helper, Take4);
    for (uintptr_t helper : {0x559f20, 0x4a4110}) Replace(helper, Nothing);
    Replace(0x473260, KnownPlayer);
    Replace(0x46e480, FindPlayer);
    int manager[80] = {}, client[16] = {};
    manager[4] = reinterpret_cast<int>(client);
    At<int*>(0x6d2bf8) = manager;
    alignas(16) BYTE packets[36 + 20 * 128] = {};
    *reinterpret_cast<int*>(packets + 32) = 20;
    constexpr int newest = 19 * 33;
    for (int i = 0; i < 20; ++i) {
        BYTE* packet = packets + 36 + i * 128;
        const int sent = i * 33;
        std::memcpy(packet + 118, &sent, sizeof sent);
        for (int axis = 0; axis < 4; ++axis) *Fields(packet, 8 + axis * 20) = 1;
    }
    for (uintptr_t slot : {0x61d220, 0x62bd80}) {
        for (int test = 0; test < 4; ++test) {
            alignas(16) int remote[200] = {}, object[80] = {}, controls[80] = {};
            remote[3] = reinterpret_cast<int>(object);
            remote[136] = reinterpret_cast<int>(packets);
            remote[139] = reinterpret_cast<int>(controls);
            Advance(1);
            remote[8] = GameTime();
            remote[9] = newest - 5;
            for (double left = 60; left > 0.00001;) {
                const float length = std::min(FrameLength(test), float(left));
                left -= length;
                Advance(length);
                client[2] = GameTime();
                ThisCall<void>(At<uintptr_t>(slot), remote);
                const int behind = newest - (remote[9] + client[2] - remote[8]);
                CHECK(behind >= 0 && behind <= std::max(5, int(length * 17)));
            }
        }
    }
    At<int*>(0x6d2bf8) = nullptr;
    std::puts("remote riders wait in place for late packets ok");
}

void TestClocks() {
    for (int fps : {60, 120, 144, 1000}) {
        int state[6] = {};
        int* task[8] = {};
        task[7] = state;
        sinceTick = 0;
        At<int>(0x73e730) = 30;
        At<float>(0x73e73c) = 1;
        At<float>(0x73e740) = 0;
        for (int i = 0; i < fps; ++i) {
            Advance(60.f / fps);
            CdeclCall<void>(0x572500, task);
            HudFade(0, 0, 0, 1);
            if (i + 1 == fps / 2) {
                CHECK(At<int>(0x73e730) == 0);
                CHECK(std::fabs(At<float>(0x73e73c) - 0.9375f) < 0.0001f);
                CHECK(At<float>(0x73e740) == 1);
            }
        }
        CHECK(At<float>(0x73e73c) == 0);
        CHECK(std::abs(state[5] - 960) <= 1);
    }
}

extern "C" void __fastcall EditorHeight(void*);
asm(".text\n@EditorHeight@4:\n push %esi\n mov %ecx,%esi\n mov $0x51b588,%eax\n call *%eax\n pop %esi\n ret\n");

void TestEditorCursor() {
    Replace(0x518fa0, Take8); // isolate the moving preview from edits to the park
    for (int parts : {1, 4, 16}) {
        for (int turn : {-1, 1}) {
            alignas(16) BYTE cursor[128] = {};
            cursor[112] = 6;
            cursor[8] = 30;
            cursor[10] = 28;
            *Fields(cursor, 16) = 1;
            *Fields(cursor, 64) = *Fields(cursor, 68) = 180;
            for (int i = 1; i <= 8 * parts; ++i) {
                Advance(1.f / parts);
                ThisCall<void>(0x519bc0, cursor, 0.f, 0.f, i == 1 ? turn : 0);
                CHECK(*Fields(cursor, 64) == 180 + turn * 90);
                CHECK(*Fields(cursor, 68) == 180 + turn * std::min(90.f, 15.f * i / parts));
                if (i <= 6 * parts) {
                    const float travel = 18.f * i / parts;
                    CHECK(std::fabs(*Fields(cursor, 40) - travel) < 0.001f);
                    CHECK(std::fabs(*Fields(cursor, 48) + travel) < 0.001f);
                }
            }
            CHECK(*Fields(cursor, 16) == 0 && *Fields(cursor, 40) == 120 && *Fields(cursor, 48) == -120);
        }
    }
    std::puts("editor grid travel and quarter turns ok");
}

void TestEditorHeight() {
    int editor[36] = {}, mode[29] = {}, packet[9] = {}, input[11] = {};
    input[6] = reinterpret_cast<int>(packet);
    input[10] = reinterpret_cast<int>(editor);
    editor[35] = reinterpret_cast<int>(mode);
    float& altitude = *Fields(reinterpret_cast<BYTE*>(editor), 108);
    const BYTE saved = At<BYTE>(0x51b5fb);
    At<BYTE>(0x51b5fb) = 0xc3;
    auto update = [&] {
        CdeclCall<int>(0x517930, input);
        EditorHeight(editor);
    };
    for (int parts : {1, 4}) {
        for (int direction : {-1, 1}) {
            altitude = direction > 0 ? 500 : 1500;
            packet[7] = direction > 0 ? 8 : 2;
            for (int i = 1; i <= 63 * parts; ++i) {
                Advance(1.f / parts);
                update();
                const float travel = std::min(1000.f, 16.f * i / parts);
                CHECK(altitude == (direction > 0 ? 500 + travel : 1500 - travel));
            }
        }
    }
    altitude = 1000;
    packet[8] = 8;
    packet[7] = 0;
    update();
    CHECK(altitude == 1000 && editor[23] == 0x800);
    packet[7] = 8;
    for (int blocked : {2, 3}) {
        mode[28] = blocked;
        update();
        CHECK(altitude == 1000);
    }
    At<BYTE>(0x51b5fb) = saved;
    std::puts("editor height, clamps and edge commands ok");
}

void TestViewer() {
    for (uintptr_t site : {0x49e780, 0x57b380, 0x44da80, 0x57b350}) Replace(site, NotSuspended);
    float model[100] = {};
    Advance(0.5f);
    for (float direction : {1.f, -1.f}) {
        model[80] = direction * 4;
        At<float>(0x6d3a0c) = direction > 0 ? 359 : 1;
        ThisCall<void>(0x4a84b0, model);
        CHECK(At<float>(0x6d3a0c) == (direction > 0 ? 1 : 359));
    }
}

void __fastcall IgnoreWaypoint(void*, int, int, int, int, int, float) {}

void TestWalk() {
    Replace(0x4136c0, +[](int, int) { return 1.f; });
    Replace(0x413740, +[](int, int) { return 10; });
    Replace(0x444b70, IgnoreWaypoint);
    int walker[48] = {}, object[32] = {};
    walker[3] = reinterpret_cast<int>(object);
    walker[20] = 1;
    walker[34] = 30;
    sinceTick = 0;
    for (int i = 1; i <= 8; ++i) {
        Advance(0.25f);
        ThisCall<int>(0x44702a + At<int32_t>(0x447026), walker);
        CHECK(walker[33] == i / 4);
    }
}

int extraSteps;
void __fastcall ExtraStep(void*, int, float) { ++extraSteps; }

void TestCatchUp() {
    for (uintptr_t site : {0x487d00, 0x47a730, 0x47a620, 0x4681e0}) Replace(site, NotSuspended);
    Replace(0x4c3560, ExtraStep);
    alignas(16) BYTE bike[3100] = {};
    *Fields(bike, 1356) = 1;
    for (int test : {0, 1, 2, 3}) {
        At<int>(0x6d3e88) = 0;
        int original = 0;
        for (int i = 0; i < 600; ++i) {
            const float lengths[] = {1.f, 60.f / 59.5f, 60.f / 59.f, i % 2 ? 1.019f : 1.017f};
            StartFrame(lengths[test]);
            while (undrawn) EndFrame();
            CdeclCall<void>(0x4bd850);
            original += At<BYTE>(0x6d3e85);
            CdeclCall<void>(0x4b239d + At<int32_t>(0x4b2399));
            ThisCall<void>(0x4c3df0, bike);
        }
        std::printf("schedule %d: native requests %d, extra steps %d\n", test, original, extraSteps);
        // The native one-second window includes its initial sample in the divisor.
        CHECK(!extraSteps && (test < 2 ? original == 0 : original > 0));
    }
    At<BYTE>(0x6d3e85) = 1;
    ThisCall<void>(0x4c3df0, bike);
    CHECK(extraSteps == 1);
    At<BYTE>(0x6d3e85) = 0;
}

void TestAmounts() {
    float left = 1, reached = 0;
    for (int i = 0; i < 100; ++i) {
        frame = 0.6f;
        left *= Scale(0.95f, Decay);
        reached += (1 - reached) * Scale(0.03f, Blend);
    }
    frame = 1;
    CHECK(std::fabs(left - std::pow(0.95f, 60)) < 0.001f && std::fabs(reached - (1 - std::pow(0.97f, 60))) < 0.001f);
}

void TestLightFade() {
    float& globalLevel = At<float>(0x65ece8);
    void* table[9] = {};
    table[8] = reinterpret_cast<void*>(Nothing);
    Replace(0x5a00c0, Nothing); // sends the lights to the renderer
    for (int test = 0; test < 4; ++test) {
        for (float target : {0.f, 1.f}) {
            float model[8] = {};
            void** vtable = table;
            std::memcpy(model, &vtable, sizeof vtable);
            model[1] = globalLevel = 0.5f;
            for (double left = 10; left > 0.00001;) {
                const float length = std::min(FrameLength(test), float(left));
                left -= length;
                Advance(length);
                ThisCall<int>(0x576e90, model, target);
                CdeclCall<int>(0x5772f0, target);
            }
            const float expected = target ? 0.7f : 0.3f;
            CHECK(std::fabs(model[1] - expected) < 1e-4f && std::fabs(globalLevel - expected) < 1e-4f);
        }
    }
    std::puts("light fades ok");
}

void TestLandingDirt() {
    alignas(4) BYTE bike[3000] = {};
    int& air = *reinterpret_cast<int*>(bike + 2600);
    *Fields(bike, 2808) = 7;
    for (int landing = 1; landing <= 4; ++landing) {
        for (bool dirtFirst : {false, true}) {
            int bursts = 0;
            sinceTick = 0;
            air = 40;
            for (int i = 1; i <= 16; ++i) {
                Advance(0.25f);
                float impact = 0;
                auto dirt = [&] { if (Ticked()) bursts += ThisCall<bool>(Target(0x4dad23), bike, &impact); };
                if (dirtFirst) dirt();
                const int before = air;
                if (i == landing) air = 0;
                else if (air <= 0 && Ticked()) air -= 2; // the game ages it twice a step
                NoteLanding(bike, before);
                if (!dirtFirst) dirt();
                CHECK(impact == 0 || impact == 7);
            }
            CHECK(bursts == 1);
        }
    }
    std::puts("one landing burst per landing ok");
}

void TestWheelSlip() {
    float bike[64] = {};
    bike[6] = 20; // longitudinal speed
    bike[39] = 1; // up
    At<float>(0x6d3c84) = 1;
    for (int parts : {1, 4, 16}) {
        for (float torque : {-5000.f, 5000.f}) {
            float wheel[80] = {};
            float* owner = bike;
            std::memcpy(wheel + 4, &owner, sizeof owner);
            wheel[1] = 20;
            wheel[31] = wheel[37] = 1; // normal Z, rolling direction X
            wheel[46] = torque;
            wheel[48] = 500;
            for (int i = 1; i <= 12 * parts; ++i) {
                Advance(1.f / parts);
                ThisCall<void>(0x4f0350, wheel, 1.f, 1.f);
                CHECK(wheel[1] == 20 + std::clamp(torque / 5000 * i / parts, -10.f, 10.f));
            }
        }
    }
    std::puts("wheel slip torque and both speed limits ok");
}

void TestMenuPresses() {
    for (int fps : {60, 144, 700, 1000, 1500}) {
        MenuPresses queue;
        sinceTick = 0;
        const unsigned start = FpsTickCount();
        queue.Press(4, start);
        queue.Press(4, start);
        for (int i = 0; i <= (fps + 4) / 5; ++i) {
            const unsigned tick = FpsTickCount();
            const int age = i * 60 / fps;
            CHECK(queue.Poll(tick) == (age < 12 && age % 6 < 3 ? 4u : 0u));
            if (age < 12) Advance(60.f / fps);
        }
        CHECK(queue.Empty());
    }
    MenuPresses queue;
    queue.Press(32, ~1u);
    CHECK(queue.Poll(0) == 32 && queue.Poll(1) == 0);
    queue.Clear();
    queue.Press(16, 1);
    CHECK(queue.Poll(1) == 16);
    std::puts("menu press duration, repeat, reset and tick wrap ok");
}

void TestMotionHistory() {
    for (int fps : {24, 30, 60, 144, 700, 1000, 1500, 0}) {
        MotionHistory history;
        float v[3] = {};
        double t = 0;
        for (int i = 0; t < 1; ++i) {
            t += 1.0 / (fps ? fps : i % 2 ? 144 : 1500);
            float p[] = {float(t * 600), 0, float(t * -300)};
            history.Track(t, p);
            if (t > 0.15) {
                CHECK(history.Velocity(v));
                CHECK(std::fabs(v[0] - 600) < 0.01f && std::fabs(v[2] + 300) < 0.01f);
            }
        }
        float cut[] = {10000, 0, 0};
        history.Track(t + 0.0005, cut);
        CHECK(!history.Velocity(v));
    }
    std::puts("camera and rider velocity across fixed and mixed rates ok");
}

void TestCameraRatesAndProp() {
    int object[90] = {}, prop[100] = {};
    object[79] = reinterpret_cast<int>(prop);
    object[84] = 1;
    prop[94] = 2;
    sinceTick = 0;
    for (int i = 1; i <= 4; ++i) {
        Advance(0.25f);
        ThisCall<int>(At<uintptr_t>(0x61c554), object);
        CHECK(object[84] == (i < 4));
        for (uintptr_t call : {0x4c5434, 0x4c545a})
            CHECK(CdeclCall<float>(Target(call), 0, 1) == 0.25f);
    }
    std::puts("camera command rates and final prop tick ok");
}

void TestTrackOscillators() {
    for (int fps : {60, 144, 700, 1500, 0}) {
        alignas(16) BYTE oscillator[68] = {};
        float object[20] = {};
        *reinterpret_cast<float**>(oscillator) = object;
        *Fields(oscillator, 32) = 2;
        *Fields(oscillator, 44) = 0.1f;
        int group[] = {reinterpret_cast<int>(oscillator), 1};
        sinceTick = 0;
        for (double elapsed = 0; elapsed < 30;) {
            const float length = fps ? 60.f / fps : FrameLength(3);
            Advance(length);
            elapsed += length;
            ThisCall<void>(Target(0x48b872), group);
            const int tick = int(elapsed + tickTolerance);
            CHECK(std::fabs(object[17] + 2 * std::sin(0.1 * std::min(tick, 30 - tick))) < 0.0001);
        }
    }
    std::puts("native track oscillator height and direction reversal ok");
}

void TestModelPhases() {
    int model[25] = {};
    float records[2][52] = {};
    model[23] = 2;
    model[24] = reinterpret_cast<int>(records);
    for (int parts : {1, 4, 16}) {
        sinceTick = 0;
        for (int channel : {1, 18, 35}) {
            records[0][channel + 9] = records[1][channel + 9] = 1;
            records[0][channel + 13] = records[1][channel + 13] = 4095;
            reinterpret_cast<BYTE*>(&records[0][channel])[0] = 1;
        }
        for (int i = 1; i <= 3 * parts; ++i) {
            Advance(1.f / parts);
            ThisCall<void>(Target(0x434241), model);
            for (int phase : {14, 31, 48}) {
                CHECK(records[0][phase] == ((4095 + i / parts) & 4095));
                CHECK(records[1][phase] == 4095);
            }
        }
    }
    std::puts("model animation phase wrap and inactive channels ok");
}

void TestWheelContact() {
    alignas(16) BYTE bike[3100] = {};
    *Fields(bike, 2856) = *Fields(bike, 2860) = 1;
    *Fields(bike, 1220) = 1.f / 240;
    *reinterpret_cast<int*>(bike + 1224) = 1;
    for (uintptr_t call : {0x4c35a1, 0x4c35ac}) {
        alignas(16) BYTE wheel[296] = {};
        *reinterpret_cast<BYTE**>(wheel + 16) = bike;
        int& age = *reinterpret_cast<int*>(wheel + 188);
        float& compression = *Fields(wheel, 204);
        compression = 0.1f;
        sinceTick = 0;
        auto move = [&] {
            Advance(0.25f);
            ThisCall<void>(Target(call), wheel);
        };
        for (int i = 1; i <= 24; ++i) {
            move();
            CHECK(age == -i / 4 && *Fields(wheel, 192) > 0);
        }
        compression = -0.1f;
        for (int i = 1; i <= 12; ++i) {
            move();
            CHECK(age == 1 + i / 4 && *Fields(wheel, 192) == 0);
        }
        compression = 0.15f;
        move();
        CHECK(age == 0 && *Fields(wheel, 192) > 0);
    }
    std::puts("wheel contact thresholds, lift and landing ok");
}

bool touching;
int impulses;
int __fastcall Contact(void*, int, void*) { return touching; }
void __fastcall Impulse(void*, int, void*, void*, void*, float, float, int) { ++impulses; }

void TestLocalCollisions() {
    Replace(0x4c8160, Contact);
    Replace(0x4d4d10, Impulse);
    Replace(0x4afde0, Take4); // impact effects
    Replace(0x41f310, Take8); // crash event dispatch
    int world[310] = {}, riders[2][240] = {}, bikes[2][760] = {}, owners[2][144] = {};
    int status[10] = {}, table[27] = {};
    float model[56] = {};
    model[50] = 1;
    table[26] = reinterpret_cast<int>(NotSuspended);
    for (int i = 0; i < 2; ++i) {
        riders[i][0] = reinterpret_cast<int>(table);
        riders[i][163] = i;
        riders[i][210] = reinterpret_cast<int>(owners[i]);
        riders[i][212] = reinterpret_cast<int>(status);
        owners[i][143] = reinterpret_cast<int>(bikes[i]);
        bikes[i][92] = reinterpret_cast<int>(riders[i]);
        bikes[i][364] = reinterpret_cast<int>(model);
    }
    world[309] = reinterpret_cast<int>(riders[1]);
    At<int*>(0x6d2c28) = world;
    At<int>(0x6d2c2c) = 1;
    for (int parts : {1, 4, 16}) {
        auto move = [&] {
            Advance(1.f / parts);
            ThisCall<void>(Target(0x4c346c), riders[0], 7);
            CHECK(riders[0][215] == riders[1][214]);
        };
        sinceTick = 0;
        impulses = 0;
        touching = true;
        riders[0][215] = riders[1][214] = 0;
        riders[0][236] = riders[1][236] = 0;
        for (int i = 1; i <= 60 * parts; ++i) {
            move();
            CHECK(impulses == i && riders[0][215] == i / parts && !riders[0][236]);
        }
        touching = false;
        for (int i = 1; i <= parts; ++i) {
            move();
            CHECK(riders[0][215] == (i == parts ? 30 : 60));
        }
        touching = true;
        for (int i = 1; i <= 31 * parts; ++i) {
            move();
            CHECK(riders[0][236] == (i == 31 * parts ? 30 : 0));
        }
        CHECK(riders[1][236] == 30);
        for (int i = 1; i <= 30 * parts; ++i) {
            move();
            CHECK(riders[0][236] == 30 - i / parts && impulses == 91 * parts);
        }
    }
    At<int*>(0x6d2c28) = nullptr;
    At<int>(0x6d2c2c) = 0;
    std::puts("rider impact, separation, crash threshold and immunity ok");
}

void TestDistantRiders() {
    int table[27] = {}, riders[2][6] = {};
    table[26] = reinterpret_cast<int>(OneVertex);
    const BYTE enabled = At<BYTE>(0x6d3e84);
    At<BYTE>(0x6d3e84) = 1;
    for (int rate : {60, 120, 144, 240, 960, 0}) {
        alignas(16) uint32_t bikes[2][800] = {};
        float elapsed[2] = {};
        int fullTicks[2] = {};
        for (int r = 0; r < 2; ++r) {
            riders[r][0] = reinterpret_cast<int>(table);
            riders[r][5] = r;
            bikes[r][368 / 4] = reinterpret_cast<uint32_t>(riders[r]);
            bikes[r][2600 / 4] = -20;
            auto bytes = reinterpret_cast<BYTE*>(bikes[r]);
            *Fields(bytes, 1356) = 1;
            *Fields(bytes, 1428) = 10;
        }
        CdeclCall<void>(0x4946b0);
        sinceTick = 0;
        for (int tick = 1; tick <= 8; ++tick) {
            do {
                const float uneven[] = {0.125f, 0.375f, 0.5f};
                Advance(rate ? 60.f / rate : uneven[At<uint32_t>(0x6d2c4c) % 3]);
                CdeclCall<float>(Target(0x494980));
                ++At<uint32_t>(0x6d2c4c);
                for (int r = 0; r < 2; ++r) {
                    auto bike = bikes[r];
                    auto bytes = reinterpret_cast<BYTE*>(bike);
                    ThisCall<void>(Target(0x4c4463), bike, 1);
                    elapsed[r] += previousFrame / 60;
                    CHECK(std::fabs(*Fields(bytes, 1220) - elapsed[r]) < 1e-6f);
                    auto full = [&] { return ThisCall<int>(Target(0x4c447a), bike) != 0; };
                    const bool update = full();
                    CHECK(update == (tick == 1 || (tick & 1) != r));
                    if (!update) {
                        bike[2696 / 4] = 3;
                        CHECK(full()); // recovery must interrupt a reduced tick
                        bike[2696 / 4] = 0;
                        bike[1240 / 4] = bike[1232 / 4] - updatesInTick;
                        CHECK(full()); // impact at the end of the last tick
                        bike[1240 / 4] = 0;
                    }
                    bytes[1461] = !update;
                    if (update) {
                        bike[1236 / 4] = bike[1232 / 4];
                        elapsed[r] = 0;
                        if (Ticked()) ++fullTicks[r];
                    }
                }
            } while (!Ticked());
        }
        CHECK(fullTicks[0] == 4 && fullTicks[1] == 5);
    }
    At<BYTE>(0x6d3e84) = enabled;
    std::puts("distant rider parity, recovery and variable suspension intervals ok");
}

void TestSuspension() {
    Replace(0x4681e0, NotSuspended);
    alignas(16) BYTE bike[3100] = {};
    *Fields(bike, 1356) = 1;
    Advance(0.25f);
    Advance(1);
    StartBikeStep(bike, 0, 1);
    CHECK(std::fabs(*Fields(bike, 1220) - 1 / 240.f) < 1e-6f);
    *reinterpret_cast<int*>(bike + 1236) = 1;
    Advance(0.25f);
    StartBikeStep(bike, 0, 1);
    CHECK(std::fabs(*Fields(bike, 1220) - 1 / 60.f) < 1e-6f);
}

void TestCounters() {
    ticked = false;
    CHECK(Counted(7, 8) == 7 && Counted(-7, -8) == -7 && Counted(30, 25) == 30); // counting waits for a tick
    CHECK(Counted(0, 1) == 1 && Counted(-9, 1) == 1 && Counted(40, 0) == 0);     // landing and taking off do not
    ticked = true;
    CHECK(Counted(7, 8) == 8);
}

std::vector<BYTE> parsed;
int Parsed(const char*, BYTE* bytes, int, int) { parsed.assign(bytes, ScriptEnd(bytes)); return 7; }
extern "C" { uintptr_t parsedTarget = reinterpret_cast<uintptr_t>(Parsed); void ParserBody(); }
asm(".text\n_ParserBody:\n pop %ebp\n pop %ebx\n add $8, %esp\n jmp *_parsedTarget\n");

void TestMenu(const char* path) {
    auto script = ReadAll(path);
    CHECK(ScriptEnd(script.data()) == script.data() + script.size());
    Replace(0x40d0a5, ParserBody);
    menuRegistered = false;
    hostLimit = 144;
    // The setup-generated Camera page has native rows but cannot enable variable timing before settings registration.
    CHECK(CdeclCall<int>(0x40d0a0, "scripts\\MotoX\\MotoxMenusMain.qb", script.data(), 0, 1) == 7);
    CHECK(menuReady && parsed == script && FrameRate() == 60);
    FpsMenuRegistered();
    CHECK(FpsMenuAvailable() && FrameRate() == 144);
    CHECK(std::search(parsed.begin(), parsed.end(), std::begin(cameraPage), std::end(cameraPage)) != parsed.end());
    // No runtime insertion, no extra CFunctions. A missing page or altered list must stay off.
    auto altered = script;
    auto list = std::search(altered.begin(), altered.end(), std::begin(limitList), std::end(limitList));
    CHECK(list != altered.end());
    list[1] ^= 1;
    CHECK(CdeclCall<int>(0x40d0a0, "scripts\\MotoX\\MotoxMenusMain.qb", altered.data(), 0, 1) == 7 && !menuReady && parsed == altered);
    BYTE other[] = {0};
    hostLog.clear();
    CHECK(CdeclCall<int>(0x40d0a0, "scripts\\MotoX\\MotoxMenusMain.qb", other, 0, 1) == 7 && !menuReady && !hostLog.empty());
    CHECK(FrameRate() == 60 && FpsVSyncChoice(hostVSync) == 0);
    CHECK(CdeclCall<int>(0x40d0a0, "other.qb", script.data(), 0, 1) == 7 && parsed == script && !menuReady);
    std::puts("native menu gate ok");
}

void TestLegacyFps() {
    char path[MAX_PATH], dir[MAX_PATH];
    CHECK(GetTempPathA(MAX_PATH, path) && GetTempFileNameA(path, "mtx", 0, dir));
    CHECK(DeleteFileA(dir) && CreateDirectoryA(dir, nullptr));
    std::string file = std::string(dir) + "\\MTXFPSUnlock.asi";
    CHECK(!FpsLegacyPresent(dir));
    HANDLE f = CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(f != INVALID_HANDLE_VALUE);
    CloseHandle(f);
    CHECK(FpsLegacyPresent(dir));
    CHECK(DeleteFileA(file.c_str()) && RemoveDirectoryA(dir));
    CHECK(!FpsLegacyPresent(dir));
    std::puts("obsolete companion detection ok");
}

void TestVSync() {
    hostVSync = 1;
    menuReady = false;
    CHECK(FpsVSyncChoice(hostVSync) == 0);
    menuReady = true;
    menuRegistered = false;
    CHECK(FpsVSyncChoice(hostVSync) == 0);
    FpsMenuRegistered();
    for (const auto& [choice, interval] : {std::pair{0, 0x1234u}, {1, 1u}, {2, 0x80000000u}}) {
        hostVSync = choice;
        CHECK(FpsVSyncChoice(hostVSync) == choice && FpsPresentationInterval(FpsVSyncChoice(hostVSync), 0x1234) == interval);
    }
    hostVSync = 99;
    CHECK(FpsVSyncChoice(hostVSync) == 0);
    const int captured = 2;
    menuReady = false;
    CHECK(FpsVSyncChoice(captured) == 0);
    menuReady = true;
    CHECK(FpsVSyncChoice(captured) == 2); // startup choice still applies on a later reset after menu parsing
    menuReady = false;
    CHECK(FpsVSyncChoice(captured) == 0);
    std::puts("native vsync choice ok");
}
}

int main(int count, char** arguments) {
    CHECK(count > 1);
    Map(arguments[1]);
    LARGE_INTEGER ticks;
    QueryPerformanceFrequency(&ticks);
    frequency = ticks.QuadPart;
    TestRotation();
    Replace(0x405f70, Simulate); // __thiscall, one argument
    Replace(0x59c3a0, Render);
    Replace(0x578650, Update);
    for (const uintptr_t unused : {0x5f5000, 0x56ae00, 0x46f530, 0x460fb0, 0x57f9b0, 0x579120, 0x579430, 0x579590, 0x59cd70, 0x5839a0, 0x59b290}) Replace(unused, Nothing);
    At<BYTE>(0x6d2a92) = 1; // focused

    TestLegacyFps();
    TestVSync();
    TestCounters();
    CdeclCall<int>(0x56bf10);
    TestJump();
    TestFade();
    TestAmounts();
    TestAnimations();
    TestWheeliePoses();
    TestWhip();
    TestListScroll();
    TestMarker();
    TestReplay();
    TestScriptWait();
    TestBlockingScripts();
    TestTrickInput();
    TestLanding(); // before the thrown-rider test replaces the ray setters
    TestThrownRider();
    for (float drag : {0.f, 0.97f, 1.f}) TestParticle(drag);
    TestLapTimer();
    TestSuspension();
    TestDistantRiders();
    TestTrackOscillators();
    TestModelPhases();
    TestWheelContact();
    TestWheelSlip();
    TestLightFade();
    TestLandingDirt();
    TestBikeTiming();
    TestAI();
    TestTrickWindows();
    TestPlayerControls();
    TestRiderPose();
    TestSoundClock();
    TestCrashBlend();
    TestRemoteBike();
    TestRemote();
    TestNetworkRate();
    TestLatePackets();
    TestClocks();
    TestEditorHeight();
    TestEditorCursor();
    TestViewer();
    TestCatchUp();
    TestWalk();
    TestMenuPresses();
    TestMotionHistory();
    TestCameraRatesAndProp();
    TestLocalCollisions();
    hostLimit = 144;
    CHECK(FrameRate() == 60); // the menu wasn't there yet
    menuReady = true;
    CHECK(FrameRate() == 144);
    Run(60, 2, 2, 59, 61);
    CHECK(!variable && hostPasses == steps && hostFrame == 0);
    for (hostCap = 24; hostCap <= 30; hostCap += 6) { // the host's own, whatever our limit
        Run(144, 2, 2, hostCap - 1, hostCap + 1);
        CHECK(!variable && hostPasses == steps && std::fabs(steps / seconds - 60) < 1);
    }
    hostCap = 60;
    switchEvery = 100;
    Run(0, 2, 2, 90, 115);
    CHECK(hostPasses > 0 && hostPasses < steps);
    switchEvery = 0;
    Run(75, 2, 2, 73, 76);
    Run(144, 2, 2, 140, 145);
    CHECK(variable && hostPasses == 0 && hostFrame > 5 && hostFrame < 9);
    Run(0, 1, 1, 400, 2000);
    Run(144, 25, 2, 25, 41); // too slow to draw at 60
    if (count > 2) TestMenu(arguments[2]);
}
