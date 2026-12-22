// what a loop's body and the code after it both compute stays out of the
// loop's test: no next element's address and value carried through the body
// codegen: x86-64 - predict !shli
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

__attribute__((noinline)) int predict(int *d, const int *c, int m, int n) {
  int j, s = 0;
  for (j = 0; j < m; j++)
    s += c[j] * d[j];
  d[j] += s >> n;
  return j;
}

int main(void) {
  int d[12], c[12];
  for (int m = 0; m < 11; m++) {
    for (int j = 0; j < 12; j++) {
      d[j] = j * 5 - 9;
      c[j] = 7 - j * 3;
    }
    I(predict(d, c, m, 2)), I(d[m]), I(d[m + 1]);
  }
  NL;
}
