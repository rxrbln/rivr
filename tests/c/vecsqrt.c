// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* __builtin_elementwise_sqrt of vectors: each lane, also of vectors longer than the unit, and the bits of constant ones */
#include "rt.h"
typedef float f4 __attribute__((vector_size(16)));
typedef int i4 __attribute__((vector_size(16)));
typedef double d2 __attribute__((vector_size(16)));
typedef float f8 __attribute__((vector_size(32)));
typedef double d3 __attribute__((vector_size(64)));
static __attribute__((noinline)) f4 root(f4 a) { return __builtin_elementwise_sqrt(a); }
static __attribute__((noinline)) d2 len(d2 a, d2 b) { return __builtin_elementwise_sqrt(a * a + b * b); }
static __attribute__((noinline)) void many(f8* r, f8* a) { *r = __builtin_elementwise_sqrt(*a) + 1; }
int main(void) {
  f4 a = root((f4){1, 4, 9, 16});
  d2 b = len((d2){3, 5}, (d2){4, 12});
  f8 c, d = {1, 4, 9, 16, 25, 36, 49, 64};
  many(&c, &d);
  d3 e = __builtin_elementwise_sqrt((d3){4, 16, 64, 256, 1024, 4096, 16384, 65536});
  for (int i = 0; i < 4; i++) I(a[i]);
  I(b[0]), I(b[1]), NL;
  for (int i = 0; i < 8; i++) I(c[i]), I(e[i]);
  I(__builtin_elementwise_sqrt(81.0f)), NL;
  i4 bits = (i4)__builtin_elementwise_sqrt((f4){1, 4, 9, 16}), twice = (i4)(-__builtin_elementwise_sqrt((f4){1, 4, 9, 16}) * 2);
  i4 more = __builtin_elementwise_sqrt((f4){1, 4, 9, 16}) > 2;
  for (int i = 0; i < 4; i++) I(bits[i] >> 20), I(twice[i] >> 20), I(more[i]);
  NL;
  return 0;
}
