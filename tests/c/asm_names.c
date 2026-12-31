// A function's assembler name on a later declaration, typeof of a function
// (glibc's headers rename their functions so where long double is a double),
// and a second C name of a symbol with a type of its own
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#ifndef __USER_LABEL_PREFIX__  // on Windows
#define __USER_LABEL_PREFIX__
#endif
#define NAME_(P, S) #P S
#define NAME(P, S) NAME_(P, S)

extern int twice(int);
extern __typeof(twice) twice __asm__(NAME(__USER_LABEL_PREFIX__, "real_twice"));
extern int count;
extern int count __asm__(NAME(__USER_LABEL_PREFIX__, "real_count"));
int real_count = 40;

int real_twice(int x) { return 2 * x; }
int twice_(int x) { return 3 * x; }

// never called: not the symbol's type
int outside(int);
double other(double, float) __asm__(NAME(__USER_LABEL_PREFIX__, "outside"));

typeof(twice_) *p = twice_;
typeof(twice_) later;

int main(void) {
  I(twice(4));
  NL;
  I(p(4));
  NL;
  I(later(4));
  NL;
  I(count);
  NL;
  I(sizeof(typeof(twice_) *) == sizeof(void *));
  NL;
  return 0;
}

int later(int x) { return x - 1; }
