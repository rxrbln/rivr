// Divisions and remainders by constants in 16- and 32-bit lanes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - u32_7 pmuludq
// codegen: x86-64 - s32_10 pmuludq
// codegen: arm64 - s32_10 mull.v
// codegen: ppc64 power8 u32_7 vmuleuw
#include "rt.h"
#include <stdint.h>

enum { N = 43 };

#define LOOPS(T, P, D)                                                                       \
  __attribute__((noinline)) void P##_##D(T *restrict q, T *restrict r, const T *restrict s) { \
    for (int i = 0; i < N; i++)                                                              \
      q[i] = (T)(s[i] / (DIV_##D));                                                          \
    for (int i = 0; i < N; i++)                                                              \
      r[i] = (T)(s[i] % (DIV_##D));                                                          \
  }
#define DIV_3 3
#define DIV_7 7
#define DIV_8 8
#define DIV_10 10
#define DIV_14 14
#define DIV_641 641
#define DIV_n5 -5
#define DIV_n16 -16
#define DIV_30000 30000
#define DIV_big 2147483647
#define DIV_ubig 4294967291u
#define DIV_top 2147483648u
#define EACH(X, T, P) X(T, P, 3) X(T, P, 7) X(T, P, 8) X(T, P, 10) X(T, P, 14) X(T, P, 641) X(T, P, 30000)
EACH(LOOPS, int, s32)
LOOPS(int, s32, n5)
LOOPS(int, s32, n16)
LOOPS(int, s32, big)
EACH(LOOPS, unsigned, u32)
LOOPS(unsigned, u32, ubig)
LOOPS(unsigned, u32, top)
EACH(LOOPS, short, s16)
LOOPS(short, s16, n5)
LOOPS(short, s16, n16)
EACH(LOOPS, unsigned short, u16)

static uint64_t h;

#define RUN(T, P, D)                                                 \
  {                                                                  \
    T q[N], r[N];                                                    \
    P##_##D(q, r, P);                                                \
    for (int i = 0; i < N; i++)                                      \
      h = (h ^ (uint64_t)q[i]) * 1099511628211u + (uint64_t)r[i]; \
    U(h);                                                            \
  }

int main(void) {
  int s32[N];
  unsigned u32[N];
  short s16[N];
  unsigned short u16[N];
  static const unsigned edge[] = {0, 1, 0x7fffffff, 0x80000000, 0x80000001, 0xffffffff, 0xfffffffb, 0x7fff, 0x8000, 0xfffe};
  unsigned x = 12345;
  for (int i = 0; i < N; i++) {
    x = x * 1664525u + 1013904223u;
    unsigned v = i < 10 ? edge[i] : x >> i % 20;
    s32[i] = (int)v;
    u32[i] = v;
    s16[i] = (short)v;
    u16[i] = (unsigned short)v;
  }
  EACH(RUN, int, s32)
  RUN(int, s32, n5)
  RUN(int, s32, n16)
  RUN(int, s32, big)
  NL;
  EACH(RUN, unsigned, u32)
  RUN(unsigned, u32, ubig)
  RUN(unsigned, u32, top)
  NL;
  EACH(RUN, short, s16)
  RUN(short, s16, n5)
  RUN(short, s16, n16)
  NL;
  EACH(RUN, unsigned short, u16)
  NL;
  return 0;
}
