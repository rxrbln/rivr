// shifts by the word width less a count, masked and not: counts modulo the width
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned int u32;
typedef unsigned long long u64;
#define NI __attribute__((noinline))

NI static u64 top(u64 x, u32 n) { return x >> ((64 - n) & 63); }
NI static u64 up(u64 x, u32 n) { return x << ((64 - n) & 63); }
NI static long long arith(long long x, u32 n) { return x >> ((64 - n) & 63); }
NI static u64 field(u64 x, u32 at, u32 n) { return x << (at & 63) >> ((64 - n) & 63); }
NI static u64 both(u64 x, u32 m, u32 n) { return x >> ((64 - m - n) & 63); }
NI static u64 known(u64 x, u32 n) { return x >> (64 - (n % 32 + 1)); }
NI static u32 top32(u32 x, u32 n) { return x >> ((32 - n) & 31); }
NI static u32 up32(u32 x, u32 n) { return x << ((32 - n) & 31); }
NI static u32 both32(u32 x, u32 m, u32 n) { return x << ((32 - m - n) & 31); }
NI static u32 byte(u32 x, unsigned char n) { return x >> ((32 - n) & 31); }
NI static u64 wide(u64 x, u32 n) { return x >> ((128 - n) & 63); }
NI static u64 less(u64 x, u32 n) { return x >> ((64 - n) & 31); }

int main(void) {
  u64 x = 0x9e3779b97f4a7c15ull, h[12] = {0};
  for (u32 n = 0; n < 140; n++) {
    u32 y = (u32)(x >> 29);
    u64 v[] = {top(x, n), up(x, n), (u64)arith((long long)x, n), field(x, n * 3, n), both(x, 5, n), known(x, n),
               top32(y, n), up32(y, n), both32(y, 7, n), byte(y, (unsigned char)(n * 2)), wide(x, n), less(x, n)};
    for (u32 k = 0; k < sizeof v / sizeof *v; k++)
      h[k] = (h[k] ^ v[k]) * 0x100000001b3ull;
    x = x * 0x5851f42d4c957f2dull + 1;
  }
  for (u32 k = 0; k < sizeof h / sizeof *h; k++)
    U(h[k]);
  NL;
  return 0;
}
