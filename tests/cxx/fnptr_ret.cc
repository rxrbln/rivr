// a function without parameters that returns a pointer to one with parameters
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

static int sub(int a, int b) {
  return a - b;
}
static int (*none(void))(int, int) {
  return sub;
}
int (*one(int k))(int, int) {
  return k ? sub : 0;
}

int main(void) {
  I(none()(5, 3));
  I(one(1)(9, 4));
  I(one(0) == 0);
  NL;
  return 0;
}
