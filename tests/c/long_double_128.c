// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: rv64 rv32 arm64 alpha mips64 mips64el sparc sparc64 hppa64 ppc ppc64 ppc64be ppc-macos
// modes: obj soft cpu
// long double of 128 bits: IEEE's, exactly, and PowerPC's sum of two doubles within its rounding
#include <float.h>
#include "rt.h"

typedef long double L;
#define N __attribute__((noinline))
#define IEEE (LDBL_MANT_DIG == 113)
_Static_assert(sizeof(L) == 16 && (IEEE || LDBL_MANT_DIG == 106), "128 bits");

struct S {
  char c;
  L x;
  short s;
};

static N int same(L a, L b) {
  L d = __builtin_fabsl(a - b);
  return IEEE ? a == b : d <= __builtin_fabsl(b) * 0x1p-101L;
}
static N L mixed(int i, L a, double b, float c, long long d, L e) { return i + a * b - c / e + d; }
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
static N double toF64(L a) { return a; }
static N float toF32(L a) { return a; }
static N int order(L a, L b) { return (a < b) | (a <= b) << 1 | (a == b) << 2 | (a != b) << 3 | (a > b) << 4 | (a >= b) << 5; }
static N int class(L a) {
  return !!__builtin_isnan(a) | !!__builtin_isinf(a) << 1 | !!__builtin_isfinite(a) << 2 | !!__builtin_isnormal(a) << 3 | !!__builtin_signbit(a) << 4;
}
static N L select(int c, L a, L b) { return c ? a : b; }
static N L factorial(int n) {
  L r = 1;
  for (int i = 2; i <= n; i++)
    r *= i;
  return r;
}
static N L harmonic(int n) { return n < 2 ? 1 : harmonic(n - 1) + 1 / (L)n; }
static N L dot(L* p, int n) {
  L s = 0;
  for (int i = 0; i < n; i++)
    s += p[i] * p[n - 1 - i];
  return s;
}
static N _Complex long double turn(_Complex long double z) { return z * z; }

// the C library's: no target has an instruction for it
L sqrtl(L x) {
  L r = x;
  for (int k = 0; k < 9; k++) r = (r + x / r) / 2;
  return r;
}
int main(void) {
  volatile L third = 1.0L / 3, big = 1e300L, zero = 0, one = 1;
  L nan = zero / zero, inf = one / zero, tab[] = { third, -2.5L, 1e40L, 7 };
  I(same(one / 3, 0.333333333333333333333333333333333333L) && one / 3 * 3 == 1);
  I(one + 0x1p-100L != 1 && one + 0x1p-100L - 1 == 0x1p-100L);
  I(same(mixed(3, third, 0.5, 1.5f, 1ll << 62, -0.75L), 4611686018427387909.16666666666666667L));
  struct S s = { 'x', third, 5 };
  s = scaled(s, 1.25L);
  I(s.c == 'x' && s.x == third * 1.25L && s.s == 6);
  I(toU64(0xffffffffffffffffp0L) == ~0ull && toU64(12345.9L) == 12345 && toU64(0x1p63L) == 1ull << 63);
  I(toU64(0x1.0000000000001p53L - 0x1p-10L) == 1ull << 53 | 1);
  I(toI64(-0x3ffffffffffffffe.8p0L) == -(1ll << 62) + 2 && toI64(-1.9L) == -1);
  I(toU32(4294967295.5L) == ~0u && toI32(-2147483647.9L) == -2147483647);
  I(fromU64(~0ull) == 0xffffffffffffffffp0L && fromI64(-(1ll << 62) - 1) == -0x1.0000000000000004p62L);
  I(toF64(third) == 1.0 / 3 && toF32(third) == 1.0f / 3 && toF32(0x1.000001p0L + 0x1p-90L) == 0x1.000002p0f);
  I(order(third, big));
  I(order(third + 0x1p-90L, third));
  I(order(-big, -big));
  I(order(third, nan));
  I(class(nan) & 15);
  I(class(-inf));
  I(class(-zero));
  I(class(LDBL_MAX));
  I(class(LDBL_MIN / 4));
  I(__builtin_copysignl(third, -zero) == -third && __builtin_fabsl(-big) == big);
  I(select(1, third, big) == third && select(0, third, big) == big);
  I(factorial(25) == 15511210043330985984000000.0L);
  I(same(harmonic(20), 3.59773965714368191148376906890838778L));
  I(same(dot(tab, 4), -5e40L + 14 * third));
  _Complex long double z;
  __real__ z = third;
  __imag__ z = 2;
  z = turn(z);
  I(same(__real__ z, -3.88888888888888888888888888888888889L) && same(__imag__ z, 1.33333333333333333333333333333333333L));
  I(__builtin_signbit(-0.0L) && !__builtin_signbit(-(-0.0L)) && __builtin_signbit((double)-0.0L));
  I(__builtin_sqrtl(9 * one) == 3 && __builtin_sqrtl(2.25L * one) == 1.5L);
}
