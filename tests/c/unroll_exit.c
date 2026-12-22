// variables that rotate through each other, read after a loop of a constant
// trip count that is unrolled
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define ROUNDS(name, n, step)                                              \
  unsigned name(unsigned a, unsigned b, unsigned c, unsigned d) {          \
    for (unsigned i = 0; i < n; i++) {                                     \
      a += (b ^ c ^ d) + step;                                             \
      a = (a << 7 | a >> 25) + b;                                          \
      unsigned t = d;                                                      \
      d = c, c = b, b = a, a = t;                                          \
    }                                                                      \
    return (a ^ b) * 3 + (c ^ d);                                          \
  }
ROUNDS(r4, 4, 0xd76aa478u)
ROUNDS(r12, 12, 5)
ROUNDS(r40, 40, i * 7 + 0xd76aa478u)
ROUNDS(r64, 64, 0)
ROUNDS(r65, 65, i)

unsigned differ(unsigned a, unsigned b, unsigned c) {
  for (int i = 0; i < 96; i++) {
    unsigned t = (a ^ c) * 5 + i;
    a = b, b = c, c = t;
  }
  return a - b + (b == c);
}

int main(void) {
  U(r4(1, 2, 3, 4)); U(r12(1, 2, 3, 4)); U(r40(1, 2, 3, 4)); U(r64(1, 2, 3, 4)); U(r65(1, 2, 3, 4)); U(differ(1, 2, 3)); NL;
  return 0;
}
