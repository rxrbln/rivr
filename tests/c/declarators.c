// functions that give pointers to functions and arrays; volatile reads whose
// value is not used
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - comma ld32s
// codegen: x86-64 - twice ld32s
#include "rt.h"
int id(int x) { return x; }
int(id2)(int x) { return x + 1; }
int (*getf(void))(int) { return id; }
int (*getg(int k))(int) { return k ? id : id2; }
int (*geta(int a, int b))[3] {
  static int t[3] = {1, 2, 3};
  t[0] = a + b;
  return &t;
}
int (*(*getfp(void))(void))(int) { return getf; }

volatile int v;
int n;
void comma(void) { (n++, v); }
void twice(void) { v, v; }

int main(void) {
  I(getf()(3)), I(getg(0)(4)), I((*geta(3, 4))[0]), I(getfp()()(9));
  comma(), twice(), I(n), NL;
  return 0;
}
