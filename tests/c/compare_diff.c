// compares as values of arguments and results the ABI extends, with constants at the
// edges of the immediates: the difference of the extended operands' sign
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

__attribute__((noinline)) static int same(int x) { return x; }
__attribute__((noinline)) static unsigned usame(unsigned x) { return x; }
__attribute__((noinline)) static short half(int x) { return (short)x; }

#define S(k) (same(x) < (k)) << 1 | (same(x) > (k)), -(x < (k)) - (x >= (k)) * 2
#define U(k) (usame(u) < (k)) << 1 | (usame(u) > (k)), -(u < (k)) - (u >= (k)) * 2

__attribute__((noinline)) static unsigned signeds(int x, int y) {
  const int r[] = {S(32767), S(32768), S(32769), S(-32767), S(-32768), S(-32769), S(0x7fffffff), S(-0x7fffffff - 1), S(1), S(y)};
  unsigned h = (unsigned)half(x) < 5u;
  for (unsigned k = 0; k < sizeof r / sizeof *r; k++)
    h = h * 31 + (unsigned)r[k];
  return h;
}
__attribute__((noinline)) static unsigned unsigneds(unsigned u, unsigned v) {
  const int r[] = {U(32767u), U(32768u), U(32769u), U(0xffff8000u), U(0xffff7fffu), U(0xffffffffu), U(1u), U(v)};
  unsigned h = 0;
  for (unsigned k = 0; k < sizeof r / sizeof *r; k++)
    h = h * 31 + (unsigned)r[k];
  return h;
}

int main(void) {
  static const int v[] = {0, 1, -1, 32766, 32767, 32768, 32769, -32767, -32768, -32769, 0x7fffffff, -0x7fffffff - 1};
  const unsigned n = sizeof v / sizeof *v;
  for (unsigned k = 0; k < n; k++) {
    I(signeds(v[k], v[n - 1 - k]) % 1000003);
    I(unsigneds((unsigned)v[k], (unsigned)v[n - 1 - k]) % 1000003);
  }
  NL;
  return 0;
}
