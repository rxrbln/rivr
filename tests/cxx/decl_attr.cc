// attributes after a declarator's name
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: m68k-amigaos
#include "tests/c/rt.h"

int a __attribute__((aligned(64))) = 1;
char pad, b [[gnu::aligned(32)]] = 2;
struct S {
  char c;
  int d __attribute__((aligned(16)));
  typedef int wide __attribute__((aligned(8)));
  static int s __attribute__((aligned(64)));
};
int S::s = 3;
typedef int g64 __attribute__((mode(__DI__)));

int main() {
  int l __attribute__((aligned(32))) = 4;
  I((unsigned long)&a % 64), I((unsigned long)&b % 32), I((unsigned long)&l % 32), I((unsigned long)&S::s % 64);
  I(sizeof(S)), I(alignof(S::wide)), I(sizeof(g64)), NL;
}
