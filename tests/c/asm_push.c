// only: x86-64 i386
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* inline assembly that pushes leaves the locals of a leaf function alone;
   the flags through the stack */
#include "rt.h"
#ifdef __x86_64__
#define A "q"
#else
#define A "l"
#endif
#define NI __attribute__((noinline))

NI long keeps(const long* p) {
  long a[4];
  for (int i = 0; i < 4; i++) a[i] = p[i];
  long r;
  __asm__ volatile("push" A " $-1\n\tpop" A " %0" : "=r"(r));
  return a[p[3] & 3] * 10 + r;
}
NI long flags(const long* p, long x, long y) {
  long a[4];
  for (int i = 0; i < 4; i++) a[i] = p[i];
  unsigned long f, old;
  __asm__ volatile("pushf\n\tpop %0" : "=r"(old));
  __asm__ volatile("cmp" A " %2, %1\n\tpushf" A "\n\tpop" A " %0" : "=r"(f) : "r"(x), "r"(y) : "cc");
  __asm__ volatile("push" A " %0\n\tpopf" A : : "r"(old) : "cc", "memory");
  return a[p[2] & 3] * 100 + (f & 1) * 10 + (f >> 6 & 1);
}
// bytes that push, which only the clobber tells
NI long raw(const long* p) {
  long a[4];
  for (int i = 0; i < 4; i++) a[i] = p[i];
  __asm__ volatile(".byte 0x50, 0x58" : : : "redzone");
  return a[p[3] & 3];
}

int main(void) {
  static const long v[] = {5, 6, 7, 3};
  I(keeps(v)), I(flags(v, 1, 2)), I(flags(v, 2, 2)), I(flags(v, 3, 2)), I(raw(v)), NL;
  return 0;
}
