// inline definitions (C11 6.7.4p7) in two files
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// with: tests/c/inline_defs2.c
#include "rt.h"
// no external definition here: this file's own copy, or the other file's
inline int only(int x) { return x + 1; }
inline int both(int x) { return x + 2; }
extern inline __attribute__((gnu_inline)) int gnu(int x) { return x + 3; }
extern int gnu(int);
extern inline __attribute__((gnu_inline)) int redone(int x) { return x + 1000; }
int redone(int x) { return x + 4; }
inline int here(int x) { return x + 5; }
extern int here(int);
int other(int);
// defined nowhere: only a function calls it that nothing calls
int nowhere(int);
static inline int unused(int x) { return nowhere(x); }
int (*volatile p)(int) = only;
int main(void) {
  I(only(1)), I(p(1)), I(both(1)), I(gnu(1)), I(redone(1)), I(here(1)), I(other(1)), NL;
}
