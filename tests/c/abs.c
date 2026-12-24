/* absolute values: no library is linked
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
// flags-i386: -mieee
#include "rt.h"

static int sad(const unsigned char* a, const unsigned char* b, int n) {
  int s = 0;
  int i;
  for (i = 0; i < n; i++)
    s += __builtin_abs(a[i] - b[i]);
  return s;
}

int main(void) {
  static const int v[] = {0, 1, -1, 12345, -12345, 2147483647, -2147483647};
  unsigned char a[67], b[67];
  unsigned i;
  for (i = 0; i < sizeof v / sizeof *v; i++) {
    I(__builtin_abs(v[i]));
    I(__builtin_labs(v[i]));
    I(__builtin_llabs(v[i] * 4294967297ll));
    putd(__builtin_fabs(v[i] / 4.0));
    putd(__builtin_fabsf((float)v[i]));
    NL;
  }
  for (i = 0; i < sizeof a; i++) {
    a[i] = (unsigned char)(i * 37);
    b[i] = (unsigned char)(i * i * 11);
  }
  I(sad(a, b, sizeof a));
  I(sad(b, a, 5));
  NL;
  return 0;
}
