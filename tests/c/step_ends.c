// Steps of narrow counters at the ends of their types: a test before the step
// keeps it inside where it excludes the last value, and the extension stays
// where it does not (v <= n of a variable n, a test of another sign).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define N __attribute__((noinline))

// the values the counter takes, as 64 bits, for at most 6 steps
#define WALK(name, T, test, step)   \
  N long long name(T i, T n) {      \
    long long sum = 0;              \
    int k = 0;                      \
    while ((test) && k++ < 6) {     \
      step;                         \
      sum = sum * 3 + (long long)i; \
    }                               \
    return sum;                     \
  }

WALK(ltu, unsigned, i < n, i++)
WALK(leu, unsigned, i <= n, i++)
WALK(leuk, unsigned, i <= 0xfffffffeu, i++)
WALK(leumax, unsigned, i <= n || !n, i++)
WALK(neu, unsigned, i != 0xffffffffu, i++)
WALK(neother, unsigned, i != 0x7fffffffu, i++)
WALK(sless, unsigned, (int)i < (int)n, i++)
WALK(gtu, unsigned, i > n, i--)
WALK(geu, unsigned, i >= n, i--)
WALK(geuk, unsigned, i >= 1, i--)
WALK(downz, unsigned, i != 0, i--)
WALK(half, unsigned short, i <= n, i++)
WALK(halfk, unsigned short, i <= 0xfffe, i++)
WALK(byte, signed char, i <= n, i++)
WALK(bytek, signed char, i <= 126, i++)
WALK(bytedn, signed char, i >= n, i--)
WALK(bytednk, signed char, i >= -127, i--)

// the step is computed before the test guards its use
N long long before(unsigned i) {
  long long sum = 0;
  int k = 0;
  for (;;) {
    unsigned next = i - 1;
    if (i == 0 || k++ == 5)
      return sum + (long long)next;
    sum += (long long)next;
    i = next;
  }
}

int main(void) {
  unsigned top = 0xffffffffu;
  long long r[] = {ltu(top - 2, top), leu(top - 2, top), leuk(top - 2, 0), leumax(top - 2, 0),
                   neu(top - 2, 0), neother(top - 2, 0), sless(top - 2, 2), gtu(3, 0),
                   geu(3, 0), geuk(3, 0), downz(3, 0), half(65533, 65535),
                   halfk(65533, 0), byte(125, 127), bytek(125, 0), bytedn(-126, -128),
                   bytednk(-126, 0), before(3), before(0), before(9)};
  for (unsigned k = 0; k < sizeof r / sizeof *r; k++)
    I(r[k]);
  return 0;
}
