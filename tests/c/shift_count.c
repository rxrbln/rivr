// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A shift count used in a loop lives in the register the shifts take it from.
// codegen: x86-64 - scaled ops<=54
#include "rt.h"

#define FN __attribute__((noinline))
FN void scaled(int *d, const int **s, long n, int shift) {
  for (long i = 0; i < n; i++)
    d[i] = s[i][1] << shift;
}
FN int both(const int *s, int n, int a, int b) {
  int r = 0;
  for (int i = 0; i < n; i++)
    r = (r ^ s[i] << a) + (s[i] >> b);
  return r;
}
// The count changes while a shift uses its old value.
FN unsigned stepped(unsigned x, int n, unsigned k) {
  unsigned r = 0;
  while (n--) {
    unsigned c = k++;
    r += x << (c & 31);
    r ^= x >> (k & 31);
  }
  return r + k;
}
FN int id(int x) { return x; }
FN int called(const int *s, int n, int a) {
  int r = 0;
  for (int i = 0; i < n; i++)
    r += id(s[i] << a) + (a / (i + 1));
  return r * a;
}
FN long long wide(long long x, int n, int a) {
  while (n--)
    x = (x << a) - (x >> a) + a;
  return x;
}

int main(void) {
  static const int v[] = {3, -7, 100, 12345, -99999, 0, 17, 1 << 20};
  const int *p[7];
  int d[7];
  for (int i = 0; i < 7; i++)
    p[i] = v + i;
  for (int k = 0; k < 12; k++) {
    scaled(d, p, 7, k);
    for (int i = 0; i < 7; i++)
      I(d[i]);
    I(both(v, 8, k, 11 - k)), U(stepped(0x81234567u + (unsigned)k, 40, (unsigned)k)), I(called(v, 8, k)), I(wide(k * 77 - 5, 9, k));
    NL;
  }
  return 0;
}
