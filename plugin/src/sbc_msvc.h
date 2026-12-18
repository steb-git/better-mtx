// Force-included into google/libsbc when building with MSVC.
#pragma once
#include <intrin.h>
static __inline int __builtin_clz(unsigned x) { unsigned long i; _BitScanReverse(&i, x); return 31 - (int)i; }
