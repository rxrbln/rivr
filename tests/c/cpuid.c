// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386
// cpuid.h: the leaves by its functions and macros agree
#include "rt.h"
#include <cpuid.h>

int main(void) {
  unsigned a, b, c, d, w, x, y, z, sig = 0;
  unsigned max = __get_cpuid_max(0, &sig), ext = __get_cpuid_max(0x80000000, 0);
  __cpuid(0, a, b, c, d);
  I(max >= 1), I(max == a), I(sig == b), I(__get_cpuid(0x80000001, &a, &b, &c, &d) == (ext > 0x80000000)), NL;
  I(__get_cpuid(1, &a, &b, &c, &d)), I(sizeof(void*) == 4 || (d & bit_SSE2)), I(!(d & bit_SSE2) || (d & bit_CMPXCHG8B)), NL;
  __cpuid_count(1, 0, w, x, y, z);
  I(a == w), I((b ^ x) << 8 == 0), I(d == z), NL;  // (the CPU's own number may change)
  if (max >= 7) {
    __get_cpuid_count(7, 0, &a, &b, &c, &d);
    __cpuid_count(7, 0, w, x, y, z);
    I(a == w && b == x);
  } else {
    I(1);
  }
  I(__get_cpuid(max + 1, &a, &b, &c, &d)), NL;
  return 0;
}
