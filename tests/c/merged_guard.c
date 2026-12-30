// flags: -O3 --verify-mir
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* both ways of a loop's guard with several conditions are the same code: a conditional branch to where the block ends anyway */
#include "rt.h"

__attribute__((noinline)) void sums(float* restrict d, const float* a, const float* b, unsigned n, unsigned m) {
  for (unsigned i = 3; i < n; i++) {
    float s = a[i];
    for (unsigned k = 0; k < 2; k++) {
      if (b[k] > 1) s += 1;
      s += (float)i * a[2];
      for (unsigned l = 0; l < m % 6; l++)
        s += *a + a[i * 2 + l];
    }
    d[80 - i] = s;
  }
}

int main(void) {
  float a[64], b[2] = {1, 2}, d[96];
  for (int i = 0; i < 64; i++) a[i] = (float)(i % 7);
  volatile unsigned n = 9, m = 17;
  sums(d, a, b, n, m);
  for (int i = 72; i < 78; i++) I(d[i]);
  NL;
  return 0;
}
