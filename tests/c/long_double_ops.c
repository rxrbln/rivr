// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386 m68k ia64 ppc-macos
// modes: obj ext
// not-modes: cpu--fpu cpu--020 (long double has 64 bits without the FPU)
// x87 extended precision: conversions, more values than registers, arguments in memory
#include "rt.h"

typedef long double L;
struct S {
  char c;
  L x;
  short s;
};
#define N __attribute__((noinline))

static N L mixed(int i, L a, double b, float c, long long d, L e) {
  return i + a * b - c / e + d;
}
static N struct S scaled(struct S s, L k) {
  s.x = s.x * k;
  s.s++;
  return s;
}
static N unsigned long long toU64(L a) { return a; }
static N long long toI64(L a) { return a; }
static N unsigned toU32(L a) { return a; }
static N int toI32(L a) { return a; }
static N L fromU64(unsigned long long a) { return a; }
static N L fromI64(long long a) { return a; }
static N L fromU32(unsigned a) { return a; }
static N double toF64(L a) { return a; }
static N float toF32(L a) { return a; }
static N int order(L a, L b) {
  return (a < b) | (a <= b) << 1 | (a == b) << 2 | (a != b) << 3 | (a > b) << 4 | (a >= b) << 5;
}
static N L select(int c, L a, L b) { return c ? a : b; }
static N L factorial(int n) {
  L r = 1;
  for (int i = 2; i <= n; i++)
    r *= i;
  return r;
}
static N L harmonic(int n) { return n < 2 ? 1 : harmonic(n - 1) + 1 / (L)n; }
static N L many(L a, L b, L c, L d) {
  L e = a * b, f = c * d, g = a + c, h = b - d, i = a / c, j = b / d, k = a - d, l = b + c, m = a * c;
  return ((e + f) * (g + h)) / ((i + j) * (k + l)) + m * e - f * g + h / i - j * k + l;
}
// f64 results stay f64's beside extended ones
static N L both(double a, double b, L c) {
  volatile double q = a / b;
  L e = c / 3;
  return (L)q * 3 + e * c;
}
static N L dot(L* p, int n) {
  L s = 0;
  for (int i = 0; i < n; i++)
    s += p[i] * p[n - 1 - i];
  return s;
}

int main(void) {
  volatile L third = 1.0L / 3, big = 1e300L, top = 0x1.fffffffffffffffep63L, zero = 0;
  L nan = zero / zero, tab[] = { third, -2.5L, 1e40L, 7 };
  I(mixed(3, third, 0.5, 1.5f, 1ll << 62, -0.75L) == 0x8.00000000000000ap59L);
  struct S s = { 'x', third, 5 };
  s = scaled(s, 1.25L);
  I(s.c == 'x' && s.x == third * 1.25L && s.s == 6);
  I(toU64(top) == ~0ull && toU64(12345.9L) == 12345 && toU64(0x1p63L) == 1ull << 63);
  I(toI64(-top / 4) == -(1ll << 62) + 1 && toI64(-1.9L) == -1);
  I(toU32(4294967295.5L) == ~0u && toI32(-2147483647.9L) == -2147483647);
  I(fromU64(~0ull) == top && fromU64(1ull << 63 | 1) == 0x1.0000000000000002p63L);
  I(fromI64(-(1ll << 62) - 1) == -0x1.0000000000000004p62L && fromU32(~0u) == 0xffffffffL);
  I(toF64(third) == 1.0 / 3 && toF32(third) == 1.0f / 3);
  I(order(third, big));
  I(order(big, third));
  I(order(third, third));
  I(order(third, nan));
  I(select(1, third, big) == third && select(0, third, big) == big);
  I(factorial(25) == 0xc.d4a0619fb0907bcp80L);
  I(harmonic(30) == 0xf.fadde80cf9ce091p-2L);
  I(many(third, 2.5L, 1.25L, 0x1p-20L) == -0xd.55455c721d71c6bp16L);
  I(both(1, 3, third) == 0x8.4bda12f684bd813p-3L);
  I(dot(tab, 4) == -5e40L + 14 * third);
}
