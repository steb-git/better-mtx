#include "engine.h"
#include <cstring>

static_assert(sizeof(void*) == 4);

void WriteBytes(uintptr_t address, const void* bytes, size_t size) {
    auto destination = &At<unsigned char>(address);
    DWORD protection;
    if (!VirtualProtect(destination, size, PAGE_EXECUTE_READWRITE, &protection))
        RaiseFailFastException(nullptr, nullptr, 0);
    std::memcpy(destination, bytes, size);
    FlushInstructionCache(GetCurrentProcess(), destination, size);
    VirtualProtect(destination, size, protection, &protection);
}

bool SupportedGame() {
    constexpr uintptr_t base = 0x400000;
    if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != base) return false;
    const auto& header = At<IMAGE_NT_HEADERS>(base + At<IMAGE_DOS_HEADER>(base).e_lfanew);
    if (header.FileHeader.TimeDateStamp != 0x416ee5b7) return false;
    if (header.OptionalHeader.SizeOfImage != 0x3a8000) return false;
    return header.OptionalHeader.AddressOfEntryPoint == 0x1fd649;
}

