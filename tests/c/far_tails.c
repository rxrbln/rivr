// equal ends of two blocks that start with a call's result, one out of a
// jump's reach (sh4: bra 4 KB, farther by an offset in r0, the result's register)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define N __attribute__((noinline))
#define S(k) v[(k) & 7] = v[((k) + 1) & 7] * 13 + (v[((k) + 3) & 7] ^ (k));
#define S8(k) S(k) S(k + 1) S(k + 2) S(k + 3) S(k + 4) S(k + 5) S(k + 6) S(k + 7)
#define S64(k) S8(k) S8(k + 8) S8(k + 16) S8(k + 24) S8(k + 32) S8(k + 40) S8(k + 48) S8(k + 56)

volatile unsigned v[8];

N unsigned f(unsigned a) { return a * 7 + v[0]; }
N unsigned g(unsigned a) { return a ^ 0x55; }

#define END(call)             \
  do {                        \
    r = call;                 \
    a ^= r;                   \
    b += r * 5;               \
    c -= b ^ r;               \
    v[1] = c;                 \
    return a + b * 3 + c * 5; \
  } while (0)

N unsigned run(unsigned n, unsigned a, unsigned b, unsigned c) {
  unsigned r;
  if (n & 1)
    END(f(a));
  S64(0)
  S64(64)
  S64(128)
  S64(192)
  END(g(b));
}

int main(void) {
  for (unsigned n = 0; n < 4; n++) {
    U(run(n, n + 10, n * 3, 99));
    U(v[1]);
  }
  NL;
  return 0;
}
