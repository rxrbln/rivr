// a temporary of a spilled value loaded after a branch in the middle of a block is not the one at its target
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define NI __attribute__((noinline))
typedef unsigned long long u64;
volatile u64 seed = 12345;
NI u64 f(const unsigned* p, u64 y) {
  u64 x = seed + 1;
  u64 a1 = p[1] ^ y;
  u64 a2 = p[2] ^ y;
  u64 a3 = p[3] ^ y;
  u64 a4 = p[4] ^ y;
  u64 a5 = p[5] ^ y;
  u64 a6 = p[6] ^ y;
  u64 a7 = p[7] ^ y;
  (void)seed;
  u64 v = 54081785ull < x ? x : y, s = 0;
  for (int i = 0; i < 3; i++) {
    s = s * 5 + p[i];
    s ^= a1 + i;
    a1 += s;
    s ^= a2 + i;
    a2 += s;
    s ^= a3 + i;
    a3 += s;
    s ^= a4 + i;
    a4 += s;
    s ^= a5 + i;
    a5 += s;
    s ^= a6 + i;
    a6 += s;
    s ^= a7 + i;
    a7 += s;
  }
  return v * 3 + s + a1 + a2 + a3 + a4 + a5 + a6 + a7 + x;
}
int main() {
  unsigned a[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  I((int)f(a, 9)), seed = 3, I((int)f(a, 5)), seed = 1ull << 40, I((int)(f(a, 1) >> 20)), NL;
  return 0;
}
