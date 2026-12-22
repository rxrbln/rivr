// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Shifts, clamps and compares of 32-bit sums run in 32 bits, without extending them first.
// codegen: x86-64 - scaled !movsxd
// codegen: x86-64 - clamped !movsxd
// codegen: x86-64 - pixels !movsxd
// codegen: x86-64 - high !mov32
// codegen: x86-64 - filter !test ops<=25
#include "rt.h"

#define FN __attribute__((noinline))
static unsigned char clip(int a) {
  if (a & ~255)
    return ~a >> 31;
  return a;
}
FN void scaled(int a, int b, int* p) { *p = (a + b) >> 20; }
FN void clamped(int a, int b, int* p) {
  int x = (a + b) >> 20;
  *p = x < 0 ? 0 : x;
}
FN void pixels(unsigned char* d, unsigned a, unsigned b) {
  d[0] = clip((int)(a + b) >> 20);
  d[1] = clip((int)(a - b) >> 20);
}
FN void filter(unsigned char* d, const unsigned char* s) {
  d[0] = clip(((s[0] + s[1]) * 20 - (s[2] + s[3]) * 5 + (s[4] + s[5]) + 16) >> 5);
}
FN void high(unsigned a, unsigned b, unsigned* p) { *p = (a + b) >> 12; }
FN long long wide(unsigned a, unsigned b) { return (int)(a + b) >> 3; }
FN int sign(unsigned a, unsigned b) { return ((int)(a + b) >> 31) < 0; }
FN int order(unsigned a, unsigned b, int c) { return (int)(a + b) >> 4 < c >> 4; }
FN long long both(unsigned a, unsigned b, int* p) {
  int s = (int)(a + b), t = s >> 5;
  *p = t;
  return (long long)s * 3 + t;
}
FN int least(long long a, long long b) { return (int)(a < b ? a : b); }
FN int most(int a, long long b) { return (int)(a > b ? a : b); }

int main() {
  static const unsigned v[] = {0, 1, 0xfffff, 0x100000, 0x7fffffff, 0x80000000, 0xfffffffe, 0xffffffff, 0x12345678, 0x0ff00000, 0x10000000};
  unsigned n = sizeof v / sizeof *v;
  for (unsigned i = 0; i < n; i++)
    for (unsigned j = 0; j < n; j += 2) {
      unsigned a = v[i], b = v[j];
      int p[3];
      unsigned h;
      unsigned char d[2];
      scaled((int)(a >> 1), (int)(b >> 1) - 5, p);
      clamped((int)(a >> 1), -(int)(b >> 1), p + 1);
      pixels(d, a, b);
      high(a, b, &h);
      long long t = both(a, b, p + 2);
      unsigned char s[] = {a, b, a >> 8, b >> 8, a >> 24, b >> 24}, f;
      filter(&f, s);
      I(f);
      I(p[0]);
      I(p[1]);
      I(p[2]);
      I(d[0]);
      I(d[1]);
      U(h);
      I(t);
      I(wide(a, b));
      I(sign(a, b) * 2 + order(a, b, (int)b));
      I(least((long long)a << 8, (int)b));
      I(most((int)a, (long long)b << 4));
      NL;
    }
  return 0;
}
