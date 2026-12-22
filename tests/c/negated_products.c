// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A product by -k beside one by k is its negation, added as a subtraction.
// codegen: x86-64 - rotate !neg ops<=25
#include "rt.h"

__attribute__((noinline)) void rotate(int* d, const short* s) {
  unsigned a = 21407u * s[0], b = 8867u * s[0], c = 3000u * s[2];
  a += 8867u * s[1];
  b += 21407u * s[3];
  a += -21407u * s[3];
  b += -8867u * s[1];
  c += -8867u * s[1];
  a += -3000u * s[2];
  b += -21407u * s[4];
  c += 21407u * s[4];
  d[0] = a;
  d[1] = b;
  d[2] = c;
}

__attribute__((noinline)) long long wide(long long x, int c) {
  long long r = x * 1000003;
  if (c)
    r ^= x * -1000003;
  return r + (int)((unsigned)x * 77u) - (long long)((unsigned)x * -77u);
}

// The negative one first, and each on its own path.
__attribute__((noinline)) int paths(int x, int c) {
  if (c & 1)
    return x * -37 + c;
  if (c & 2)
    return x * 37 - c;
  int t = x * -91;
  return t ^ x * 91;
}

int main() {
  static const short v[] = {1, -2, 300, -32768, 32767, 7, 0, 12345, -999, 5, 6};
  for (unsigned i = 0; i + 5 <= sizeof v / sizeof *v; i++) {
    int d[3];
    rotate(d, v + i);
    I(d[0]);
    I(d[1]);
    I(d[2]);
    I(wide(v[i] * 1234567ll, v[i + 1] & 1));
    I(paths(v[i], 1));
    I(paths(v[i], 2));
    I(paths(v[i], 4));
    NL;
  }
  return 0;
}
