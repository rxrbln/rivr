// sums with one bit of a value: a predicated add where the bit is the lowest
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#define NI __attribute__((noinline))

NI long low(long a, long x) { return a + (x & 1); }
NI long bit2(long a, long x) { return (x & 4) + a; }
NI long bit24(long a, long x) { return a + (x & 1l << 24); }
NI long two(long a, long x) { return (a & 8) + (x & 2); }

int main(void) {
  for (long x = 0; x < 2; x++) {
    long y = x * 0x1ffffffl;
    I(low(10, y)), I(bit2(10, y)), I(bit24(10, y)), I(two(8, y));
  }
  NL;
}
