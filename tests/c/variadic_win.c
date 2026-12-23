// only: x86-64-windows i386-windows
// The '...' of Windows' ABIs: structs by value and by a pointer to a copy,
// floats before and in it, calls through a pointer; the integer keywords,
// long double as double, calling conventions of function types, i64 suffixes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <float.h>
#include <stdarg.h>
#include "rt.h"

typedef struct {
  int a, b;
} S8;
typedef struct {
  int a, b, c;
} S12;
typedef struct {
  char c[3];
} S3;
typedef int(__stdcall callback)(int, __int64);
typedef struct Later LATER;
int later(int n, LATER v[]);
struct Later {
  int x;
};

_Static_assert(sizeof(long double) == 8 && LDBL_MANT_DIG == 53, "long double");
_Static_assert(sizeof(__int8) == 1 && sizeof(__int16) == 2 && sizeof(__int32) == 4 && sizeof(unsigned __int64) == 8, "integers");

int later(int n, LATER v[]) { return v[n].x; }

static int __stdcall twice(int a, __int64 b) { return (int)(a + 2 * b); }

static __declspec(noinline) __int64 mix(double first, const char *kinds, ...) {
  va_list ap, again;
  __int64 s = (__int64)(first * 4);
  va_start(ap, kinds);
  va_copy(again, ap);
  for (int pass = 0; pass < 2; pass++) {
    for (const char *k = kinds; *k; k++) {
      s *= 3;
      if (*k == 'i')
        s += va_arg(ap, int);
      else if (*k == 'l')
        s += va_arg(ap, __int64);
      else if (*k == 'd')
        s += (__int64)(va_arg(ap, double) * 8);
      else if (*k == 'L')
        s += (__int64)(va_arg(ap, long double) * 8);
      else if (*k == '8') {
        S8 v = va_arg(ap, S8);
        s += v.a * 10 + v.b;
      } else if (*k == 'c') {
        S12 v = va_arg(ap, S12);
        s += v.a * 100 + v.b * 10 + v.c;
      } else if (*k == '3')
        s += va_arg(ap, S3).c[2];
    }
    va_end(ap);
    ap = again;
  }
  return s;
}

int main(void) {
  S8 a = {1, 2};
  S12 b = {3, 4, 5};
  S3 c = {{6, 7, 8}};
  LATER v[2] = {{11}, {12}};
  callback *volatile f = twice;
  __int64 (*volatile g)(double, const char *, ...) = mix;
  I(mix(1.5, "idl8c3L", 7, 2.25, 1ll << 40, a, b, c, 3.5L));
  I(g(2.5, "d", 0.5));
  I(g(2.5, "dcdc", 0.5, b, 1.5, b));
  I(mix(0.25, "888iii", a, a, a, 1, 2, 3));
  I(f(1, 20));
  I(later(1, v));
  I(sizeof 1i64 + sizeof 1i32 * 10);
  I(0xffffffffffffffffui64 > 0);
  NL;
  return 0;
}
