// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// vectors copied to and from addresses without their alignment
// modes: ext
#include "tests/c/rt.h"
typedef short S __attribute__((vector_size(8)));
typedef short Su __attribute__((vector_size(8), aligned(1), may_alias));
typedef float F __attribute__((vector_size(32)));
typedef float Fu __attribute__((vector_size(32), aligned(1), may_alias));
typedef long long L __attribute__((vector_size(16)));
typedef long long Lu __attribute__((vector_size(16), aligned(1), may_alias));
unsigned char m[64];

int main(int argc, char** argv) {
  S a = {1, 2, 3, 4}, b;
  F c = {1, 2, 3, 4, 5, 6, 7, 8}, d;
  L e = {5, 6}, f;
  unsigned char l[40], *p = m + argc;
  *(Su*)p = a;
  b = *(Su*)p;
  I(b[2]);
  *(Fu*)(p + 2) = c;
  d = *(Fu*)(p + 2);
  I(d[5]);
  *(Lu*)(l + argc) = e;
  f = *(Lu*)(l + argc) + e;
  I(f[1]);
  NL;
  return 0;
}
