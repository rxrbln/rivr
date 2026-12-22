// rivr C++ test: extern "C" before a definition is the function's, not its locals'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

static int next() {
  static int n = 40;
  return ++n;
}

extern "C" int twice() {
  int a = next();
  struct {
    int b = 2;
  } s;
  auto sum = [&](int k) {
    int c = a + s.b;
    return c + k;
  };
  return sum(1) + sum(2);
}

extern "C" int main() {
  int r = twice();
  puti(r);
  putstr("\n");
  return 0;
}
