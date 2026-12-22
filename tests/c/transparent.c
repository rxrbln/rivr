// A parameter of a transparent union takes each of its pointers (GNU C), as
// glibc declares the socket functions.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef union {
  const int* i;
  const char* c;
} Arg __attribute__((__transparent_union__));

static int first(const void* p, int isInt) { return isInt ? *(const int*)p : *(const char*)p; }
static int (*take)(Arg a, int isInt) = (int (*)(Arg, int))first;

int main(void) {
  int i = 77;
  char c = 5;
  I(take(&i, 1));
  I(take(&c, 0));
  NL;
  return 0;
}
