// an index that falls by a variable step is a counter of its own, not an
// invariant minus one
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define K __attribute__((noinline))

K int best(const int *a, const int *b, int from, int to, int edge, int step) {
  int r = -1, m = 1 << 30;
  for (int i = from; i < to; i++) {
    int c = a[i] + b[edge - i * step];
    if (c < m) {
      m = c;
      r = i;
    }
  }
  return r * 1000 + m;
}

// the product is used by itself too, and with two invariants
K int others(const int *b, int n, int edge, int far, int step) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s = s * 3 + b[edge - i * step] - b[far - (i + 1) * step] + i * step;
  return s;
}

int main(void) {
  int a[24], b[64];
  for (int i = 0; i < 24; i++)
    a[i] = i * 13 % 29;
  for (int i = 0; i < 64; i++)
    b[i] = i * 17 % 61;
  for (int step = -2; step < 4; step++)
    for (int from = 0; from < 3; from++)
      I(best(a, b, from, from + 9 + step, 40, step)), I(others(b, 7 + from, 40, 42, step));
  I(best(a, b, 5, 5, 0, 1));
  NL;
}
