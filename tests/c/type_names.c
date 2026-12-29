// the types behind the standard names: the predefined macros, <stdint.h>, <limits.h> and the types of
// sizeof, pointer differences and wide literals say the same
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include "rt.h"

#define CHECK(x) _Static_assert(x, #x)
#define SAME(T, U) CHECK(__builtin_types_compatible_p(T, U))
// a limit has the type that a value of its type promotes to
#define LIMIT(N) SAME(__typeof__(__##N##_MAX__), __typeof__(+(__##N##_TYPE__)0))
#define BITS(N) CHECK(sizeof(__##N##_TYPE__) * CHAR_BIT == __##N##_WIDTH__)
#define SIGNED(N) \
  LIMIT(N); \
  CHECK((__##N##_TYPE__) - 1 < 0 && __##N##_MAX__ == ~0ull >> (65 - sizeof(__##N##_TYPE__) * CHAR_BIT))
#define UNSIGNED(N) \
  LIMIT(N); \
  CHECK(__##N##_MAX__ == (__##N##_TYPE__) - 1 && (__##N##_TYPE__) - 1 > 0)
#define PAIR(N) \
  SIGNED(N); \
  UNSIGNED(U##N)
#define CONST(N) \
  SAME(__typeof__(N##_C(1)), __typeof__(N##_MAX)); \
  SAME(__typeof__(U##N##_C(1)), __typeof__(U##N##_MAX))
#define WIDTH(N) \
  PAIR(INT##N); \
  PAIR(INT_LEAST##N); \
  PAIR(INT_FAST##N); \
  CONST(INT##N); \
  BITS(INT_LEAST##N); \
  BITS(INT_FAST##N); \
  SAME(int##N##_t, __INT##N##_TYPE__); \
  SAME(uint_least##N##_t, __UINT_LEAST##N##_TYPE__); \
  SAME(int_fast##N##_t, __INT_FAST##N##_TYPE__); \
  CHECK(sizeof(int##N##_t) == N / 8 && INT##N##_MIN + INT##N##_MAX == -1 && UINT_FAST##N##_MAX >= UINT##N##_MAX)
WIDTH(8);
WIDTH(16);
WIDTH(32);
WIDTH(64);
PAIR(INTMAX);
PAIR(INTPTR);
CONST(INTMAX);
UNSIGNED(SIZE);
SIGNED(PTRDIFF);
LIMIT(WCHAR);
LIMIT(WINT);
SIGNED(SIG_ATOMIC);
BITS(INTMAX);
BITS(INTPTR);
BITS(SIZE);
BITS(PTRDIFF);
BITS(WCHAR);
BITS(WINT);
BITS(SIG_ATOMIC);
SAME(size_t, __typeof__(sizeof 0));
SAME(size_t, __typeof__(_Alignof(int)));
SAME(ptrdiff_t, __typeof__((int*)8 - (int*)4));
SAME(ptrdiff_t, __typeof__((char*)8 - (char*)4));
SAME(wchar_t, __typeof__(L'x'));
SAME(wchar_t*, __typeof__(&L"x"[0]));
CHECK(sizeof(size_t) == __SIZEOF_SIZE_T__ && sizeof(void*) == __SIZEOF_POINTER__ && sizeof(wchar_t) == __SIZEOF_WCHAR_T__);
CHECK((__WCHAR_MIN__ < 0) == ((wchar_t)-1 < 0) && (__WINT_MIN__ < 0) == ((__WINT_TYPE__)-1 < 0));
CHECK(sizeof(long) == __SIZEOF_LONG__ && ULONG_MAX == -1ul && LONG_MIN + LONG_MAX == -1 && ULLONG_MAX == -1ull && UCHAR_MAX == 255);

struct Default {
  char c;
  char d __attribute__((aligned));
};
CHECK(_Alignof(struct Default) == __BIGGEST_ALIGNMENT__ && sizeof(struct Default) == 2 * __BIGGEST_ALIGNMENT__);

SAME(size_t, __typeof__(offsetof(struct Default, d)));

int main(void) {
  struct Default d[2] = {{1, 2}, {3, 4}};
  volatile int k = 1;
  I(d[k].d);
  I((char*)&d[k] - (char*)d == sizeof(struct Default));
  NL;
  return 0;
}
