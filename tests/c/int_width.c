// what follows from the width of int, which is 16 bits on the AVR: limits, the types of
// constants, promotions, variable arguments and the builtins of an unsigned int
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: avr32 bpf bpfel bpfeb
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "rt.h"

#define IS(T, x) _Generic((x), T: 1, default: 0)
#define SAME(T, U) _Static_assert(__builtin_types_compatible_p(T, U), #T)
#define CHECK(x) _Static_assert(x, #x)
CHECK(sizeof(int) == __SIZEOF_INT__ && sizeof(int) * CHAR_BIT == __INT_WIDTH__);
CHECK(INT_MIN + INT_MAX == -1 && UINT_MAX == (unsigned)-1 && UINT_MAX / 2 == INT_MAX);
CHECK(SHRT_MIN + SHRT_MAX == -1 && USHRT_MAX == (unsigned short)-1 && LONG_MAX >= 2147483647);
CHECK(sizeof(size_t) == sizeof(void*) && sizeof(ptrdiff_t) == sizeof(void*) && sizeof(intptr_t) == sizeof(void*));
CHECK(__SIZEOF_POINTER__ == sizeof(void*) && __SIZEOF_SIZE_T__ == sizeof(size_t) && __SIZE_WIDTH__ == CHAR_BIT * sizeof(size_t));
CHECK(SIZE_MAX == (size_t)-1 && UINTPTR_MAX == (uintptr_t)-1 && PTRDIFF_MAX == SIZE_MAX / 2 && INTPTR_MIN + INTPTR_MAX == -1);
CHECK(sizeof(int16_t) == 2 && sizeof(int32_t) == 4 && sizeof(uint32_t) == 4 && sizeof(int64_t) == 8);
CHECK(INT16_MAX == 32767 && UINT16_MAX == (uint16_t)-1 && INT32_MAX == 2147483647 && UINT32_MAX == (uint32_t)-1);
CHECK(sizeof(int_fast32_t) >= 4 && INT_FAST32_MAX >= INT32_MAX && sizeof INT32_C(1) == 4 && UINT32_C(1) - 2 == UINT32_MAX);
CHECK(sizeof(wchar_t) == __SIZEOF_WCHAR_T__ && WCHAR_MAX >= 32767 && (WCHAR_MIN < 0) == ((wchar_t)-1 < 0));
SAME(__typeof__(sizeof 0), size_t);
SAME(__typeof__((char*)0 - (char*)0), ptrdiff_t);
CHECK(IS(wchar_t, L'x') && IS(int, 'x') && IS(int, 1 < 2) && IS(int, !1L) && IS(long, 1L + 'x') && IS(unsigned long, 1ul + 1));
CHECK(IS(int, (short)1 + (short)1) && IS(int, -(char)1) && IS(int, ~(_Bool)1) && IS(int, (char)1 << 1L));
CHECK(IS(short, (short)1) && IS(unsigned short, (unsigned short)1) && IS(int, 32767) && IS(unsigned, 1u));
#if __INT_WIDTH__ == 16
CHECK(IS(long, 32768) && IS(unsigned, 0x8000) && IS(long, 0x10000) && IS(unsigned long, 0x80000000) && IS(long long, 2147483648));
CHECK(IS(unsigned, (unsigned short)1 + 1) && IS(long, 1u + 1L) && IS(int, +(short)1));
SAME(int16_t, int);
SAME(int32_t, long);
#ifdef __AVR__
CHECK(sizeof(long double) == 8 && _Alignof(long long) == 1 && __BIGGEST_ALIGNMENT__ == 1);
#endif
#else
CHECK(IS(int, 32768) && IS(int, 0x8000) && IS(int, 0x10000) && IS(unsigned, 0x80000000));
CHECK(IS(int, (unsigned short)1 + 1) && IS(int, (unsigned short)1 << 1));
#ifdef __BFIN__  // newlib
SAME(int32_t, long);
#else
SAME(int32_t, int);
#endif
#endif
enum Small { A, B = 127 };
enum Large { C = 100000 };
enum Signed { D = -1 };
CHECK(sizeof(enum Small) == sizeof(int) && sizeof(enum Large) == 4 && sizeof(enum Signed) == sizeof(int) && C == 100000 && D < 0);

struct Mixed {
  int a : 9;
  unsigned b : 7;
  long c : 20;
  int d;
} m = {-200, 100, -300000, 7};

__attribute__((noinline)) long long total(int n, ...) {
  va_list ap;
  va_start(ap, n);
  long long s = va_arg(ap, int);
  s = s * 10 + va_arg(ap, int);
  s = s * 10 + va_arg(ap, unsigned);
  s = s * 10 + va_arg(ap, long);
  s = s * 10 + va_arg(ap, long long);
  s = s * 10 + *va_arg(ap, int*);
  va_end(ap);
  return s + n;
}
__attribute__((noinline)) int counts(unsigned x) {
  return (__INT_WIDTH__ - __builtin_clz(x)) * 1000 + __builtin_ctz(x) * 100 + __builtin_popcount(x) * 10 + __builtin_ffs((int)x) + __builtin_parity(x);
}
__attribute__((noinline)) unsigned wrap(unsigned a, unsigned b) { return a * 2 + b; }
__attribute__((noinline)) int saturated(int a, int b) {
  int r;
  return __builtin_add_overflow(a, b, &r) ? a < 0 ? INT_MIN : INT_MAX : r;
}
__attribute__((noinline)) int choose(int x) {
  switch (x) {
  case INT_MAX: return 1;
  case INT_MIN: return 2;
  case -1: return 3;
  }
  return 4;
}

int main(void) {
  volatile char c = 1;
  volatile short s = 2;
  volatile unsigned u = UINT_MAX;
  int six = 6;
  I(total(0, c, s, 3u, 4L, 5LL, &six)), I(counts(0x1230)), I(counts(1)), NL;
  I(wrap(u, 2)), I(wrap(UINT_MAX / 2 + 1, 5)), I(u + 1), I(u + 1LL > 0), I(u / 2 == INT_MAX), NL;
  I(saturated(INT_MAX, s) == INT_MAX), I(saturated(INT_MIN, -s) == INT_MIN), I(saturated(-5, s)), NL;
  I(choose(INT_MAX)), I(choose(INT_MIN)), I(choose((int)u)), I(choose(0)), NL;
  I(m.a), I(m.b), I(m.c), I(m.d), I(m.a * 100L), NL;
  I((long)s * 30000), I((int32_t)s << 20), I(s * 1000 / 3), I(-s % 3), I((unsigned char)(c - 2)), NL;
  return 0;
}
