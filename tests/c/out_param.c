// flags: --verify-ir
// an out parameter as a result, the arguments behind an inlined function's constants
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned long long u64;
typedef unsigned int u32;

static const u64 table[] = {3, 5, 7, 11, 13, 17, 19, 23};

// a * b + (low * b >> 32): bits 64 and up, bits 32 to 63 to *lo
static u64 mul(u64 a, u32 low, u64 b, u32* lo) {
#ifdef __LP64__
  unsigned __int128 r = (unsigned __int128)a * b;
  r += ((unsigned __int128)low * b) >> 32;
  *lo = (u32)(r >> 32);
  return (u64)(r >> 64);
#else
  u64 m = 0xffffffff, a0 = a & m, a1 = a >> 32, b0 = b & m, b1 = b >> 32;
  u64 l = low * b1 + (low * b0 >> 32);
  u64 p = a0 * b0, q = a1 * b0, r = a0 * b1;
  u64 w0 = (p & m) + (l & m), w1 = (p >> 32) + (q & m) + (r & m) + (l >> 32) + (w0 >> 32);
  *lo = (u32)w1;
  return a1 * b1 + (q >> 32) + (r >> 32) + (w1 >> 32);
#endif
}
static u64 power(int p, u32* out) {
  u32 lo;
  if (p < 0) {
    if (p == -1) {
      *out = 13;
      return table[3];
    }
    p = -p % 8;
  } else if (p < 8) {
    *out = 0;
    return table[p];
  }
  u64 x = mul(table[p & 7] << 40, (u32)p, table[(p + 1) & 7] << 9, &lo);
  if (!(x >> 63)) {
    x = x << 1 | (lo >> 31 & 1);
    lo = lo << 1 | 1;
  }
  *out = lo;
  return x;
}

__attribute__((noinline)) static u64 one(int p, u64 m, u64* o) {
  u32 lo;
  u64 h = power(p, &lo) * m;
  *o = lo;
  return h;
}
__attribute__((noinline)) static u64 two(int p, u64 m, u64* o) {
  u32 lo;
  u64 h = power(p + 3, &lo) + m;
  *o = lo * m;
  return h;
}

int main(void) {
  for (int p = -4; p < 12; p += 3) {
    u64 a, b;
    U(one(p, 3, &a) + two(p, 5, &b));
    U(a ^ b);
  }
  NL;
  return 0;
}
