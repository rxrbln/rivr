// comparisons of pointers with integers and of distinct pointer types, which warn
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -w
#include "rt.h"
typedef __INTPTR_TYPE__ word;
__attribute__((noinline)) int is(int* p, word n) { return p == n; }
__attribute__((noinline)) int all(int* p) { return p == -1; }
__attribute__((noinline)) int below(char* p, short n) { return p < n; }
__attribute__((noinline)) int same(int* p, unsigned char* c) { return p == c; }
int main(void) {
  int x[2];
  I(is(x, (word)x)), I(is(x, (word)&x[1])), NL;
  I(all((int*)-1L)), I(all(x)), NL;
  I(below((char*)4, 5)), I(below((char*)5, 5)), I(below((char*)5, -1)), NL;
  I(same(x, (unsigned char*)x)), I(same(x, (unsigned char*)&x[1])), NL;
  return 0;
}
