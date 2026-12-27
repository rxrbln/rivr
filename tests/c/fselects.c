// Selects of doubles by a bit test, a comparison and a value beside vectors (i386: on the x87 stack)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"

#define FN __attribute__((noinline)) double
int v[64];
static inline void add(int k) {
  for (int i = 0; i < 64; i++)
    v[i] += k;
}

FN mask(unsigned x, double a, double b) {
  add(1);
  return x & 0xff00 ? a : b;
}
FN bit(unsigned x, double a, double b) {
  add(2);
  return x & 4 ? a : b;
}
FN odd(unsigned x, double a, double b) {
  add(6);
  return x & 1 ? a : b;
}
FN clear(unsigned x, double a, double b) {
  add(3);
  return (x & 0x30) == 0 ? a : b;
}
FN less(int x, int y, double a, double b) {
  add(4);
  return x < y ? a : b;
}
FN value(int x, double a, double b) {
  add(5);
  return x ? a : b;
}
static inline double fmaxed(double a, double b) { return a > b ? a : b; }
FN most(int x, double a, double b) {
  add(7);
  int big = x > 200;
  double m = big ? a : b;
  return big ? 100 : fmaxed(a, m);
}

int main(void) {
  for (unsigned x = 0; x < 0x200; x += 0x5b) {
    I((int)mask(x, 1, 2));
    I((int)bit(x, 3, 4));
    I((int)clear(x, 5, 6));
    I((int)odd(x, 11, 12));
    I((int)less((int)x, 256, 7, 8));
    I((int)value((int)x, 9, 10));
    I((int)most((int)x, 13, 14));
    NL;
  }
  I(v[63]);
  NL;
  return 0;
}
