// only: x86-64-windows i386-windows
// flags: -std=c++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

static int __cdecl f(int a, int b, int c, int d) { return a + 2 * b + 3 * c + 4 * d; }
static int __cdecl g(int a, int b, int c, int d) noexcept { return 1 + a + 2 * b + 3 * c + 4 * d; }

int main() {
  for (int i = 0; i < 20; i++) {
    auto p = (i & 1) ? &f : &g;
    putstr(i ? " " : "");
    putstr(p(1, 2, 3, 4) == 30 ? "30" : "31");
  }
  NL;
  return 0;
}
