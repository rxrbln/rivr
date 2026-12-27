/* a function without parameters that returns a pointer to one with parameters,
   calls of functions that may be null
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

static int sub(int a, int b) {
  return a - b;
}
static int (*none(void))(int, int) {
  return sub;
}
int (*one(int k))(int, int) {
  return k ? sub : 0;
}
#define F __attribute__((noinline))
static int inc(int x) {
  return x + 1;
}
F int maybe(int (*f)(int), int x) {
  if (f)
    return f(x) + 1;
  return x;
}
F int through(int (**f)(int), int* x) {
  *x += 7;
  if (*f)
    *x = (*f)(*x) * 3;
  return *x;
}
F int tail(int (*f)(int), int x) {
  if (!f)
    return 5;
  return f(x);
}

int main(void) {
  int (*null)(int) = 0, (*f)(int) = inc;
  int x = 2;
  I(none()(5, 3));
  I(one(1)(9, 4));
  I(one(0) == 0);
  NL;
  I(maybe(null, 2)), I(maybe(f, 2)), I(through(&null, &x)), I(through(&f, &x)), I(tail(null, 2)), I(tail(f, 2));
  NL;
  return 0;
}
