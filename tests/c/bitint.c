// C23's _BitInt(N): types, conversions, arithmetic modulo 2^N, constants
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=gnu23
// not-on: bpf bpfel bpfeb
#include <limits.h>
#include <stdarg.h>
#include "rt.h"
typedef unsigned _BitInt(5) u5;
typedef _BitInt(5) i5;
typedef unsigned _BitInt(37) u37;
typedef signed _BitInt(37) i37;
#define TYPE(x) _Generic((x), u5: 1, i5: 2, u37: 3, i37: 4, int: 5, unsigned: 6, long long: 7, _BitInt(32): 8, _BitInt(2): 9, \
                             _BitInt(4): 10, unsigned _BitInt(1): 11, _BitInt(64): 12, unsigned _BitInt(64): 13, double: 14, default: 0)
_Static_assert(BITINT_MAXWIDTH >= 64 && sizeof(u5) == 1 && sizeof(_BitInt(17)) == 4 && sizeof(u37) == 8);
#if 5wb + 1uwb != 6
#error constants in #if
#endif

u5 g = 31;
i5 tab[] = {15, -16, 7wb};
struct S {
  u5 a : 3;
  i37 b;
  _BitInt(12) c;
} s = {7, -5, -2048};

__attribute__((noinline)) u5 add5(u5 a, i5 b) { return a + (u5)b; }
__attribute__((noinline)) i37 mul37(i37 a, i5 b) { return a * b; }
__attribute__((noinline)) u37 shift(u37 x, int n) { return x << n; }
__attribute__((noinline)) i5 low(long long x) { return x; }
__attribute__((noinline)) int sum(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int r = va_arg(ap, i5);
  r = r * 100 + va_arg(ap, u5);
  r += va_arg(ap, i37) / 3;
  va_end(ap);
  return r;
}
__attribute__((noinline)) int pick(i5 x) {
  switch (x) {
  case -16: return 1;
  case 3: return 2;
  case 7 ... 9: return 3;
  }
  return 4;
}

int main() {
  I(TYPE(g)), I(TYPE(+g)), I(TYPE(g + g)), I(TYPE(g + 1)), I(TYPE(g + 1wb)), I(TYPE((u37)1 + 1)), I(TYPE((i37)1 + 1u)), I(TYPE((_BitInt(32))1 + 1)), NL;
  I(TYPE(1wb)), I(TYPE(7wb)), I(TYPE(0uwb)), I(TYPE(-(i5)3)), I(TYPE(~g)), I(TYPE((i37)1 << 1ll)), I(TYPE((_BitInt(64))1 + 1ll)), I(TYPE(+s.a)), I(TYPE(1 ? g : 1.0)), I(TYPE((i37)1 + (u5)1)), NL;
  I(g + (u5)1), I((u5)(g + 1)), I(g + 1), I(~g), I((u5)-g), I((u5)3 - (u5)5), I(g * g), I(g << 1), I(g >> 2), NL;
  I(add5(20, 15)), I(add5(0, -1)), I(mul37(-1000000, 15)), I(shift(~(u37)0, 4)), I(shift(1, 36)), I(low(47)), I(low(16)), I(low(-17)), NL;
  I(tab[0]), I(tab[1]), I(tab[2]), I(s.a), I(s.b), I(s.c), I(sum(3, (i5)-7, (u5)30, (i37)-300)), NL;
  g++;
  I(g), I(g--), I(g), I(g += 9), I(g -= 12), I(g *= 5), I(g <<= 1), I(g /= 3), I(g ^= 31), NL;
  s.b -= 1ll << 35, s.a += 3, s.c = s.c / 7;
  I(s.b), I(s.a), I(s.c), I(s.b < s.c), I(s.b == s.b + 0wb), I(!s.b), I(s.b ? 1 : 2), I(s.b && s.c), NL;
  I(pick(-16)), I(pick(3)), I(pick(8)), I(pick(0)), NL;
  double d = (i37)-68719476736;
  u37 all = -1;
  _Bool t = (u5)16;
  I(d), I((i5)-3.9), I((u37)1e10), I(t), I(all), I((float)(u37)all), I(tab[(u5)2]), I(all % 1000), NL;
  // the bits above the width in memory do not count
  union {
    unsigned char c;
    u5 u;
    i5 i;
  } u = {0xf3};
  I(u.u), I(u.i), I(u.u == 19), I(u.i < 0), NL;
  unsigned _BitInt(64) m = 0xffffffffffffffffuwb;
  _BitInt(64) n = m >> 1;
  I(m == -1), I(n), I(m + 2), I(m / 3 == 0x5555555555555555), NL;
  typeof(g + g) z = 33;
  for (u5 i = 0; i < 20; i += 3)
    z += i;
  I(z), NL;
  return 0;
}
