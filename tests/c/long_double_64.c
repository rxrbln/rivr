// -mlong-double-64: long double has double's format, and stays its own type
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -mlong-double-64
// not-on: bpf bpfel bpfeb
#include <float.h>
#include <stdarg.h>
#include "rt.h"

_Static_assert(sizeof(long double) == sizeof(double) && _Alignof(long double) == _Alignof(double), "size");
_Static_assert(LDBL_MANT_DIG == DBL_MANT_DIG && LDBL_MAX_EXP == DBL_MAX_EXP && LDBL_MAX == DBL_MAX, "limits");
_Static_assert(_Generic(1.0L, long double: 1, default: 0), "type");

struct S {
  char c;
  long double x;
} s = {1, 2.5L};

__attribute__((noinline)) long double mul(long double a, double b, float c) {
  return a * b + c;
}

__attribute__((noinline)) long double sum(int n, ...) {
  va_list ap;
  long double r = 0;
  va_start(ap, n);
  while (n--)
    r += va_arg(ap, long double);
  va_end(ap);
  return r;
}

int main(void) {
  union {
    long double x;
    unsigned long long u;
  } u = {mul(s.x, 4, 0.5f)};
  U(u.u);
  I(sum(3, 1.5L, u.x, 0x1p20L));
  I(__builtin_fabsl(-u.x) * 2);
  I((long long)(u.x / 0.25L));
  NL;
  return 0;
}
