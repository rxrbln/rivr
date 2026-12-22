// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A value clipped to a range has no bits above it: steps that look for them go.
// codegen: x86-64 - clippedLog ops<=20
// codegen: x86-64 - signedLog ops<=22
// codegen: x86-64 - floatLog ops<=23
#include "rt.h"

static const unsigned char tab[256] = {0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, [16 ... 31] = 4, [32 ... 63] = 5, [64 ... 127] = 6, [128 ... 255] = 7};

static inline unsigned clip13(int a) {
  if (a & ~8191)
    return ~a >> 31 & 8191;
  return a;
}

static inline int ilog(unsigned v) {
  int n = 0;
  if (v & 0xffff0000) {
    v >>= 16;
    n += 16;
  }
  if (v & 0xff00) {
    v >>= 8;
    n += 8;
  }
  return n + tab[v];
}

__attribute__((noinline)) int clippedLog(int a) { return ilog(clip13(a)); }
__attribute__((noinline)) int signedLog(int a) {
  int c = clip13(a);
  return ilog(c) * 2 - 3;
}
__attribute__((noinline)) int floatLog(float a) {
  int c = clip13((int)a);
  return ilog(c) * 2 - 3;
}
__attribute__((noinline)) int below(unsigned a) { return ilog(a < 65536 ? a : 9); }
__attribute__((noinline)) int upTo(unsigned a) { return ilog(a <= 65536 ? a : 9); }
__attribute__((noinline)) int above(unsigned long long a) { return ilog(a > 65535 ? 9 : a); }
__attribute__((noinline)) int atLeast(unsigned long long a) { return ilog(a >= 0x100000001ull ? 9 : a); }
// The other arm is not bounded by the test.
__attribute__((noinline)) int wrongArm(unsigned a) { return ilog(a < 256 ? 9 : a); }
__attribute__((noinline)) long long wide(int a) { return ((unsigned)a < 0xfffffff0u ? a : 5) >> 16; }

int main() {
  static const int v[] = {0, 1, 7, 255, 256, 8191, 8192, 65535, 65536, 65537, 0x7fffffff, -1, -2, -8192, -65536, -2147483647 - 1};
  for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
    I(clippedLog(v[i]));
    I(signedLog(v[i]));
    I(floatLog(v[i] / 2));
    I(below(v[i]));
    I(upTo(v[i]));
    I(above(v[i]));
    I(above((unsigned long long)v[i] << 20));
    I(atLeast((unsigned)v[i]));
    I(atLeast((unsigned long long)v[i] << 8));
    I(wrongArm(v[i]));
    I(wide(v[i]));
    NL;
  }
  return 0;
}
