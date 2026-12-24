/* 64-bit counters that live in stack slots across calls: add and subtract with carry
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef unsigned long long u64;
typedef long long i64;
#define NI __attribute__((noinline))

NI static int g(int x) { return x * 3 + 1; }
NI static u64 run(int n, int* a, u64 big) {
  u64 steps = 0, sum = 0, down = 1000, wide = big;
  i64 neg = -5;
  int s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0;
  for (int i = 0; i < n; i++) {
    steps++;
    sum += (unsigned)a[i & 7];
    down -= 3;
    wide += big;
    neg -= s1;
    s1 += g(a[i & 7]);
    s2 ^= g(s1);
    s3 += s2 & i;
    s4 -= s3;
    s5 += s4 ^ s1;
    a[i & 7] = s5;
    if (steps > sum)
      down += 0x100000000ull;
  }
  return steps + sum * 3 + down + wide + (u64)neg + (u64)(s1 + s2 + s3 + s4 + s5);
}

int main(void) {
  int a[8] = {1, -2, 3, -4, 5, -6, 7, 0x7fffffff};
  U(run(1000, a, 0xffffffffull));
  U(run(77, a, 0x1ffffffffull));
  U(run(0, a, 1));
  NL;
  return 0;
}
