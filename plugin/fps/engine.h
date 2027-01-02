#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <cstddef>

template<class T>
T& At(uintptr_t address) {
    return *reinterpret_cast<T*>(address);
}

template<class Result, class... Args>
Result CdeclCall(uintptr_t address, Args... args) {
    return reinterpret_cast<Result(__cdecl*)(Args...)>(address)(args...);
}

template<class Result, class Object, class... Args>
Result ThisCall(uintptr_t address, Object* object, Args... args) {
    return reinterpret_cast<Result(__thiscall*)(Object*, Args...)>(address)(object, args...);
}

void WriteBytes(uintptr_t address, const void* bytes, size_t size);

template<class Function>
void RedirectCall(uintptr_t site, Function* replacement) {
    const uint32_t offset = reinterpret_cast<uintptr_t>(replacement) - site - 5;
    WriteBytes(site + 1, &offset, sizeof(offset));
}

bool SupportedGame();
