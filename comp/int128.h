// rivr - 64 by 64 bits multiplied to 128, and GCC's __int128 for compilers without it (MSVC,
// 32-bit hosts), with the operations the sources use (included by util.h)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>

// a * b in 128 bits by 32-bit halves, as a 32-bit host has no wider multiply
constexpr uint64_t mulWide(uint64_t a, uint64_t b, uint64_t* hi) {
  uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
  uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
  *hi = ah * bh + (lh >> 32) + (hl >> 32) + (mid >> 32);
  return mid << 32 | (uint32_t)ll;
}
#ifndef __SIZEOF_INT128__
struct Int128 {
  uint64_t lo = 0;
  int64_t hi = 0;
  constexpr Int128() = default;
  template <class T>
  constexpr Int128(T v) : lo((uint64_t)v), hi(v < 0 ? -1 : 0) {}
  constexpr Int128(bool v) : lo(v) {}
  constexpr Int128(double v) {  // in its range
    const double a = v < 0 ? -v : v;
    const uint64_t h = (uint64_t)(a / 18446744073709551616.0);
    *this = Int128((uint64_t)(a - (double)h * 18446744073709551616.0), (int64_t)h);
    if (v < 0)
      *this = Int128(0 - lo, (int64_t)(0 - h - (lo != 0)));
  }
  constexpr Int128(uint64_t l, int64_t h) : lo(l), hi(h) {}
  constexpr explicit operator int64_t() const { return (int64_t)lo; }
  constexpr explicit operator uint64_t() const { return lo; }
  constexpr explicit operator int() const { return (int)lo; }
  constexpr explicit operator bool() const { return lo || hi; }
  constexpr explicit operator double() const;
  constexpr Int128& operator+=(Int128 b);
  constexpr Int128& operator-=(Int128 b);
  constexpr Int128& operator*=(Int128 b);
  constexpr Int128& operator%=(Int128 b);
};
constexpr Int128 operator+(Int128 a, Int128 b) {
  uint64_t lo = a.lo + b.lo;
  return Int128(lo, (int64_t)((uint64_t)a.hi + (uint64_t)b.hi + (lo < a.lo)));
}
constexpr Int128 operator-(Int128 a, Int128 b) {
  return Int128(a.lo - b.lo, (int64_t)((uint64_t)a.hi - (uint64_t)b.hi - (a.lo < b.lo)));
}
constexpr Int128 operator*(Int128 a, Int128 b) {
  uint64_t hi = 0, lo = mulWide(a.lo, b.lo, &hi);
  return Int128(lo, (int64_t)(hi + a.lo * (uint64_t)b.hi + (uint64_t)a.hi * b.lo));
}
// n below 128
constexpr Int128 operator<<(Int128 a, unsigned n) {
  if (n >= 64)
    return Int128(0, (int64_t)(a.lo << (n - 64)));
  return n ? Int128(a.lo << n, (int64_t)((uint64_t)a.hi << n | a.lo >> (64 - n))) : a;
}
constexpr Int128 operator&(Int128 a, Int128 b) { return Int128(a.lo & b.lo, a.hi & b.hi); }
constexpr Int128 operator|(Int128 a, Int128 b) { return Int128(a.lo | b.lo, a.hi | b.hi); }
constexpr Int128 operator-(Int128 a) { return Int128(0) - a; }
constexpr bool operator==(Int128 a, Int128 b) { return a.lo == b.lo && a.hi == b.hi; }
constexpr bool operator!=(Int128 a, Int128 b) { return !(a == b); }
constexpr bool operator<=(Int128 a, Int128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo <= b.lo; }
constexpr bool operator<(Int128 a, Int128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }
constexpr bool operator>(Int128 a, Int128 b) { return b < a; }
constexpr bool operator>=(Int128 a, Int128 b) { return b <= a; }
// The remainder has the sign of a
constexpr Int128 divide(Int128 a, Int128 b, Int128& rest) {
  const Int128 n = a.hi < 0 ? -a : a, d = b.hi < 0 ? -b : b;
  Int128 q, r;
  if (!n.hi && !d.hi) {
    q = Int128(n.lo / d.lo, 0);
    r = Int128(n.lo % d.lo, 0);
  } else {
    for (int i = 127; i >= 0; i--) {
      r = r << 1 | Int128((i > 63 ? (uint64_t)n.hi >> (i - 64) : n.lo >> i) & 1, 0);
      q = q << 1;
      if (r >= d) {
        r = r - d;
        q.lo |= 1;
      }
    }
  }
  rest = a.hi < 0 ? -r : r;
  return (a.hi < 0) != (b.hi < 0) ? -q : q;
}
constexpr Int128 operator/(Int128 a, Int128 b) {
  Int128 rest;
  return divide(a, b, rest);
}
constexpr Int128 operator%(Int128 a, Int128 b) {
  Int128 rest;
  divide(a, b, rest);
  return rest;
}
constexpr Int128::operator double() const {
  Int128 a = hi < 0 ? -*this : *this;
  double scale = 1;
  for (; a.hi; scale *= 2)  // what is lost stays as the lowest bit, for the rounding
    a = Int128(a.lo >> 1 | (uint64_t)a.hi << 63 | (a.lo & 1), (int64_t)((uint64_t)a.hi >> 1));
  return (hi < 0 ? -scale : scale) * (double)a.lo;
}
constexpr Int128& Int128::operator+=(Int128 b) { return *this = *this + b; }
constexpr Int128& Int128::operator-=(Int128 b) { return *this = *this - b; }
constexpr Int128& Int128::operator*=(Int128 b) { return *this = *this * b; }
constexpr Int128& Int128::operator%=(Int128 b) { return *this = *this % b; }
#define __int128 Int128
#endif
