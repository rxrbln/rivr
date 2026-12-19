// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// C frontend audit regressions: u8 char literals, #elifdef/#elifndef,
// #if overshift check, _Generic default uneval, __typeof__/short-circuit uneval,
// inline asm +r single evaluation
#include "rt.h"

#define HAS_A 1

#if u8'A' != 65
#error "u8 char literal failed in #if"
#endif

#if 0 && (-9223372036854775807LL - 1) / -1
#error "short-circuited overflow in #if should not trigger"
#endif

#ifdef NO_SUCH_MACRO
#define PICKED 1
#elifdef HAS_A
#define PICKED 2
#else
#define PICKED 3
#endif

#ifdef NO_SUCH_MACRO
#define PICKED2 1
#elifndef ALSO_NO_SUCH
#define PICKED2 4
#else
#define PICKED2 5
#endif

#ifdef __x86_64__
static int calls = 0;
static int* get_ptr(int* p) {
  calls++;
  return p;
}
#endif

int main(void) {
  int c = u8'A';
  int g1 = _Generic(u8'A', unsigned char: 1, default: 0);
  int g2 = _Generic(1, default: 1.0L, int: 42);
  __typeof__(1.0L) *unused_ptr = 0;
  (void)unused_ptr;
  int sc1 = (0 && (int)1.0L);
  int sc2 = (1 || (int)1.0L);
  int asm_ok = 1;
#ifdef __x86_64__
  int val = 10;
  __asm__("addl $5, %0" : "+r"(*get_ptr(&val)));
  asm_ok = (val == 15 && calls == 1);
#endif
  if (c != 65 || g1 != 1 || g2 != 42 || PICKED != 2 || PICKED2 != 4 || sc1 != 0 || sc2 != 1 || !asm_ok)
    return 1;
  I(c);
  I(g2);
  I(PICKED + PICKED2);
  NL;
  return 0;
}
