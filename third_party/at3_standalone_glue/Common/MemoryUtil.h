// Better MTX: stands in for PPSSPP's Common/MemoryUtil.h (aligned allocation only).
#pragma once
#include <malloc.h>
#include <stddef.h>
inline void* AllocateAlignedMemory(size_t size, size_t alignment) { return _aligned_malloc(size ? size : 1, alignment); }
inline void FreeAlignedMemory(void* p) { _aligned_free(p); }
