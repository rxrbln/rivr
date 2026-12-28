// Loops over what is made of their counter where an operation takes its
// operands' operands: differences, sums of products; sums of counters shared
// by several stores
// flags: -O3
// modes: cpu ext
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define F __attribute__((noinline))
typedef unsigned char u8;
typedef unsigned short u16;
static u8 b[1000], o8[1000];
static short s[1000], t[1000];
static u16 o16[1000];
F void diff8(u8* restrict o) {
  for (int j = 0; j < 200; j++) {
    int d = j - (200 - j);
    o[j] = d < 0 ? -d : d;
  }
}
F void diff16(u16* restrict o) {
  for (int j = 0; j < 1000; j++) {
    int d = j - (1000 - j);
    o[j] = d < 0 ? -d : d;
  }
}
F void pick8(u8* restrict o) {
  for (int j = 0; j < 200; j++)
    o[j] = j < 200 - j ? (200 - j) - j : j - (200 - j);
}
F int diffs(void) {
  int r = 0;
  for (int j = 0; j < 200; j++) {
    int d = j - (200 - j);
    r += d < 0 ? -d : d;
    r += b[j];
  }
  return r;
}
F int products(const short* a, const short* c) {
  unsigned r = 0;
  for (int j = 0; j < 1000; j++) {
    r += a[j] * c[j];
    r += j * 5;
  }
  return r;
}
F unsigned shared(const short* restrict a, u8* restrict o) {
  unsigned r = 0;
  for (int j = 0; j < 200; j++) {
    o[j] = (a[j] + (j + 4)) + (j + a[j]);
    r += (u8)j * 100;
  }
  return r;
}
static unsigned hash(const u16* p, const u8* q, int n) {
  unsigned h = 0;
  for (int i = 0; i < n; i++)
    h = h * 31 + (p ? p[i] : q[i]);
  return h;
}
int main(void) {
  for (int i = 0; i < 1000; i++)
    b[i] = i * 7 + 3, s[i] = i * 111 - 20000, t[i] = 9999 - i * 57;
  diff8(o8), U(hash(0, o8, 200));
  diff16(o16), U(hash(o16, 0, 1000));
  pick8(o8), U(hash(0, o8, 200));
  I(diffs()), I(products(s, t)), U(shared(s, o8)), U(hash(0, o8, 200)), NL;
  return 0;
}
