// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386 m68k ia64
// modes: soft obj jit
// not-modes: cpu
#include <float.h>
#include <stdarg.h>
#include "rt.h"

#if defined(__x86_64__) || defined(__ia64__)
enum { SIZE = 16, ALIGN = 16 };
#elif defined(__i386__)
enum { SIZE = 12, ALIGN = 4 };
#else
enum { SIZE = 12, ALIGN = 2 };
#endif

_Static_assert(_Generic(__builtin_huge_val(), double: 1, default: 0), "huge_val");
_Static_assert(_Generic(__builtin_huge_valf(), float: 1, default: 0), "huge_valf");
_Static_assert(_Generic(__builtin_huge_vall(), long double: 1, default: 0), "huge_vall");
_Static_assert(_Generic(__builtin_inf(), double: 1, default: 0), "inf");

static volatile long double negative_zero = -0.0L;
static volatile long double zeros[] = { 0.0L, -0.0L };
static volatile long double one = 1.0L, next = 1.0L + LDBL_EPSILON;
static volatile long double fraction = 3.75L, tiny = LDBL_TRUE_MIN, nan = __builtin_nanl("");
static volatile unsigned long long top = 18446744073709551615ULL;

struct value {
  long double number;
};

static __attribute__((noinline)) struct value difference(struct value a, long double b) {
  struct value r = { a.number - b };
  return r;
}

#ifndef __m68k__  // no variadic functions yet
static __attribute__((noinline)) long double sum(int a, ...) {
  va_list ap;
  va_start(ap, a);
  int b = va_arg(ap, int);
  long double c = va_arg(ap, long double);
  double d = va_arg(ap, double);
  long double e = va_arg(ap, long double);
  va_end(ap);
  return a + b + c + d + e;
}
#else
#define sum(a, b, c, d, e) ((a) + (b) + (c) + (d) + (e))
#endif

int main(void) {
  if (!__builtin_signbit(negative_zero) || __builtin_signbit(zeros[0]) || !__builtin_signbit(zeros[1]))
    return 1;
  struct value v = { next };
  long double a = difference(v, one).number;
  I(sizeof a == SIZE);
  I(_Alignof(long double) == ALIGN);
  I(LDBL_MANT_DIG);
  I(a == 0x1p-63L);
  I(tiny != 0 && (double)tiny == 0);
  I((long long)-fraction);
  U((unsigned long long)(long double)top);
  I(sum(1, 2, 3.0L, 4.0, 5.0L) == 15.0L);
  if (nan == one)
    return 1;
  if (nan != one)
    I(1);
  I(__builtin_isnan(nan));
  I(__builtin_isfinite(LDBL_MAX));
  I(__builtin_isinf(__builtin_infl()));
  I(__builtin_signbit(-0.0L));
  I(__builtin_fabsl(-fraction) == fraction && __builtin_fabsl(one + 0x1p-63L) != one);
  I(__builtin_sqrtl(1 + 0x1p-62L) == 1 + 0x1p-63L);
  putstr("ok");
  NL;
}
