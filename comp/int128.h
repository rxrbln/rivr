// rivr - 64 by 64 bits multiplied to 128, and GCC's __int128 for compilers without it (MSVC,
// 32-bit hosts), with the operations the sources use (included by util.h)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>

// a * b in 128 bits by 32-bit halves, as a 32-bit host has no wider multiply
inline uint64_t mulWide(uint64_t a, uint64_t b, uint64_t* hi) {
  uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
  uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
  *hi = ah * bh + (lh >> 32) + (hl >> 32) + (mid >> 32);
  return mid << 32 | (uint32_t)ll;
}
#ifndef __SIZEOF_INT128__
struct Int128 {
  uint64_t lo;
  int64_t hi;
  template <class T>
  Int128(T v) : lo((uint64_t)v), hi(v < 0 ? -1 : 0) {}
  Int128(uint64_t l, int64_t h) : lo(l), hi(h) {}
  explicit operator int64_t() const { return (int64_t)lo; }
  explicit operator uint64_t() const { return lo; }
};
inline Int128 operator+(Int128 a, Int128 b) {
  uint64_t lo = a.lo + b.lo;
  return Int128(lo, (int64_t)((uint64_t)a.hi + (uint64_t)b.hi + (lo < a.lo)));
}
inline Int128 operator-(Int128 a, Int128 b) {
  return Int128(a.lo - b.lo, (int64_t)((uint64_t)a.hi - (uint64_t)b.hi - (a.lo < b.lo)));
}
inline Int128 operator*(Int128 a, Int128 b) {
  uint64_t hi, lo = mulWide(a.lo, b.lo, &hi);
  return Int128(lo, (int64_t)(hi + a.lo * (uint64_t)b.hi + (uint64_t)a.hi * b.lo));
}
// n below 128
inline Int128 operator<<(Int128 a, unsigned n) {
  if (n >= 64)
    return Int128(0, (int64_t)(a.lo << (n - 64)));
  return n ? Int128(a.lo << n, (int64_t)((uint64_t)a.hi << n | a.lo >> (64 - n))) : a;
}
inline Int128 operator-(Int128 a) { return Int128(0) - a; }
inline bool operator<=(Int128 a, Int128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo <= b.lo; }
inline bool operator<(Int128 a, Int128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }
inline bool operator>(Int128 a, Int128 b) { return b < a; }
inline bool operator>=(Int128 a, Int128 b) { return b <= a; }
#define __int128 Int128
#endif
