// several returns of a function with saved registers share one epilogue
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: rv64 - pick bytes<=170
// codegen: arm64 - pick bytes<=190
// codegen: ppc64 - pick bytes<=300
// codegen: mips - pick bytes<=240
#include "rt.h"
#define NI __attribute__((noinline))

int calls;
NI int g(int x) { return calls++, x * 3 & 7; }
NI int h(int x, int y) { return calls += 10, x - y * 2; }

NI int pick(int a, int b, int c) {
  int x = g(a);
  if (x == 1)
    return h(b, c) + 1;
  int y = g(b);
  if (y == 2)
    return h(a, c) + x;
  int z = g(c);
  if (z == 3)
    return h(x, y) + a;
  return h(z, a) + b + x;
}

int main() {
  for (int i = 0; i < 8; i++)
    I(pick(i, i * 5 + 2, 9 - i)), NL;
  I(calls), NL;
  return 0;
}
