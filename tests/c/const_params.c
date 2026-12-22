// parameters that every call of a private function passes the same constant
// are constants in it, not those that calls differ in, pass on changed or
// that calls through the address pass
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - scale !imul !shl
// codegen: x86-64 - parts ld16s !shr
#include "rt.h"

#define KEEP __attribute__((noinline))

KEEP static int scale(int x, int f, int s) { return (x * f) << s; }
KEEP static int inner(int x, int k) { return k > 3 ? x / k : x - k; }
KEEP static int outer(int x, int k) { return inner(x, k) + k; }
KEEP static int count(int n, int step, int lim) { return n >= lim ? n : count(n + step, step, lim); }
KEEP static int down(int n, int k) { return n ? down(n - 1, k + 1) : k; }
KEEP static int differs(int x, int k) { return x * k; }
KEEP static int taken(int x, int k) { return x + k; }
KEEP static long wide(long x, unsigned char k, short s) { return x * k + s; }
KEEP static double real(double x, double k) { return x * k; }
KEEP static int never(int x, int k) { return x ^ k; }
int (*volatile address)(int, int) = taken;

// halves of a word that is loaded as well
typedef union {
  unsigned long long w;
  short h[4];
} U;
KEEP int parts(const U* u) { return u->w ? u->h[1] * 3 + u->h[2] * 5 + u->h[0] : 0; }

int main() {
  static const U u[3] = {{.h = {1, -2, 3, 4}}, {.h = {-1, -32768, 32767, 0}}, {0}};
  for (int i = -2; i < 3; i++) {
    I(scale(i, 1, 0)); I(scale(i + 7, 1, 0)); I(outer(i * 100, 7)); I(outer(i, 7));
    I(count(i, 2, 9)); I(count(i * 3, 2, 9)); I(down(i + 2, 5)); NL;
    I(differs(i, 3)); I(differs(i, 4)); I(taken(i, 1)); I(address(i, 50));
    I((int)wide(i, 200, -5)); I((int)wide(i + 9, 200, -5)); I((int)real(i, 2.5)); I((int)real(i, 2.5)); NL;
  }
  if (address == 0)
    I(never(1, 2));
  for (int i = 0; i < 3; i++)
    I(parts(&u[i]));
  NL;
  return 0;
}
