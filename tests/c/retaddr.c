// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* __builtin_return_address(0): behind the call, in functions with and without
   calls, a frame, stack arguments and '...' */
#include <stdarg.h>
#include "rt.h"

#if !__has_builtin(__builtin_return_address)
#error __has_builtin must agree with the parser
#endif

typedef __UINTPTR_TYPE__ addr;
#define NOT_INLINE __attribute__((noinline))
void* volatile seen;

NOT_INLINE static void* leaf(void) { return __builtin_return_address(0); }
NOT_INLINE static void keeps(int* a, int n) {
  int b[8] = {0};
  for (int i = 0; i < n; i++)
    b[i & 7] = a[i];
  puti(b[n & 7]);
  seen = __builtin_return_address(0);
}
NOT_INLINE static void* many(int a, int b, int c, int d, int e, int f, int g, int h, long long i, int j, int k, int l) {
  puti(a + b + c + d + e + f + g + h + i + j + k + l);
  return __builtin_return_address(0);
}
NOT_INLINE static void* open(int n, ...) {
  va_list ap;
  int s = 0;
  va_start(ap, n);
  while (n--)
    s += va_arg(ap, int);
  va_end(ap);
  puti(s);
  return __builtin_return_address(0);
}

/* each call returns further into this function: in the order of the calls,
   within its code */
NOT_INLINE static int ordered(int* a) {
  void* r[6];
  r[0] = leaf();
  keeps(a, 5);
  r[1] = seen;
  r[2] = many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
  r[3] = open(3, 1, 2, 3);
  keeps(a, 3);
  r[4] = seen;
  r[5] = leaf();
  int ok = 0;
  for (int i = 1; i < 6; i++)
    ok += (addr)r[i] - (addr)r[i - 1] - 1 < 2000;
  return ok;
}

int main(void) {
  int a[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  I(ordered(a)), NL;
  /* a function pointer may name a descriptor: the distance only bounds it */
  I(__builtin_return_address(1) == 0), I(leaf() != 0), NL;
  return 0;
}
