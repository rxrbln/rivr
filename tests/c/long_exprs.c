// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* chains of 90,000 operators: the compiler's walks recurse into them */
#include "rt.h"

#define X10(x) x x x x x x x x x x
#define X90000(x) X10(X10(X10(X10(x x x x x x x x x))))

struct S {
  struct S* n;
  int v;
};

int main(void) {
  struct S s = {&s, 42};
  I((s.n X90000(->n))->v);
  int x = 1;
  I((x X90000(+ 1)));
  NL;
  return 0;
}
