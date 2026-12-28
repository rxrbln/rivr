// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: i386 m68k
// flags: -mieee
// not-modes: cpu--fpu cpu--020 (long double has 64 bits without the FPU)
// extended operations keep 64 bits among f64 ones at 53, and in functions these call
#include "rt.h"

#define N __attribute__((noinline))

static N long double sum(long double a, long double b) { return a + b; }
static N double mix(double a, double b, long double* x) {
  double q = a / b;
  *x = sum(*x, 0x1p-63L) * (1 + (long double)q);
  return q * 3 - 1;
}
static N unsigned long long round64(double a, double b, long double x) {
  double t = a * b;
  return (unsigned long long)x + (unsigned long long)(t + 0.5);
}
static N long double wide(unsigned long long u, double a) {
  double t = a * a;
  return (long double)u - t;
}

int main(void) {
  volatile double one = 1, three = 3;
  long double x = one;
  I(mix(one, three, &x) == 0);
  I(x == 0x1.0000000000000002p0L * (1 + (long double)0x1.5555555555555p-2));
  I(__builtin_sqrtl(three * 0x1p0L) == 0xd.db3d742c265539ep-3L);
  I(round64(three, three, 0xf.fffffffffffffe1p60L) == 0xffffffffffffffeaull);
  I(wide(0xffffffffffffffffull, three) == 0xf.ffffffffffffff6p60L);
}
