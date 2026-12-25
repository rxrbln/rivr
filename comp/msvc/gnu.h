// rivr - the GCC builtins and POSIX types the sources use, for Microsoft's
// compiler (included by util.h; unistd.h and sys/mman.h beside it)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <intrin.h>
#include <math.h>
#include <io.h>
#include <cstdint>

#define __attribute__(x)
#define __builtin_expect(x, v) (x)
#define __builtin_nanl(s) nanl(s)
typedef intptr_t ssize_t;
typedef int mode_t;

// as GCC's: undefined for 0
inline int __builtin_ctz(unsigned v) {
  unsigned long i;
  _BitScanForward(&i, v);
  return (int)i;
}
inline int __builtin_ctzll(unsigned long long v) {
  return (unsigned)v ? __builtin_ctz((unsigned)v) : 32 + __builtin_ctz((unsigned)(v >> 32));
}
inline int __builtin_clz(unsigned v) {
  unsigned long i;
  _BitScanReverse(&i, v);
  return 31 - (int)i;
}
inline int __builtin_clzll(unsigned long long v) {
  return v >> 32 ? __builtin_clz((unsigned)(v >> 32)) : 32 + __builtin_clz((unsigned)v);
}
// bit tricks, not the popcnt instruction: it is no part of the x86-64 baseline
inline int __builtin_popcountll(unsigned long long v) {
  v -= v >> 1 & 0x5555555555555555ull;
  v = (v & 0x3333333333333333ull) + (v >> 2 & 0x3333333333333333ull);
  return (int)(((v + (v >> 4)) & 0x0f0f0f0f0f0f0f0full) * 0x0101010101010101ull >> 56);
}
inline int __builtin_popcount(unsigned v) { return __builtin_popcountll(v); }
inline void __builtin___clear_cache(char*, char*) {}

// the 64-bit forms the sources use: the wrapped result, true on overflow
inline bool __builtin_add_overflow(uint64_t a, uint64_t b, uint64_t* r) {
  *r = a + b;
  return *r < a;
}
inline bool __builtin_add_overflow(int64_t a, int64_t b, int64_t* r) {
  *r = (int64_t)((uint64_t)a + (uint64_t)b);
  return ((a ^ *r) & (b ^ *r)) < 0;
}
inline bool __builtin_sub_overflow(int64_t a, int64_t b, int64_t* r) {
  *r = (int64_t)((uint64_t)a - (uint64_t)b);
  return ((a ^ b) & (a ^ *r)) < 0;
}
#include "int128.h"
inline bool __builtin_mul_overflow(int64_t a, int64_t b, int64_t* r) {
  uint64_t hi, lo = mulWide((uint64_t)a, (uint64_t)b, &hi);
  hi -= (a < 0 ? (uint64_t)b : 0) + (b < 0 ? (uint64_t)a : 0);
  *r = (int64_t)lo;
  return (int64_t)hi != *r >> 63;
}
