// initialized globals of a smaller alignment than a zeroed one, all within
// reach of the global pointer (RV64)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: m68k-amigaos
#include "tests/c/rt.h"

int big[1025] = {1};  // too large for the window, the next ones not at 16 bytes
_Alignas(16) long long zero;
int four = 4;
short two = 2;
unsigned char one = 1;

__attribute__((noinline)) void step(int n) {
  zero += n * four + big[n * 200];
  four += n;
  two++;
  one++;
}

int main(void) {
  for (int i = 0; i < 5; i++)
    step(i);
  I(zero);
  I(four);
  I(two);
  I(one);
  I((unsigned long)&zero % 16);
  NL;
  return 0;
}
