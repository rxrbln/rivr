// -fwrapv: signed sums and products wrap around
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -fwrapv
#include "rt.h"

// an index of i + 1 and i + k after the largest int
int next(const char *p, int i) { return p[i + 1]; }
int at(const char *p, int i, int k) { return p[i + k]; }
int twice(const char *p, int i) { return p[i * 2 - 1]; }

int main(void) {
  static const char text[] = "wrap";
  volatile int top = 2147483647, one = 1;
  // as numbers: there is no such object around the text
  const char *low = (const char *)((unsigned long)text + 2147483648ul);
  I(next(low, top)); I(at(low, top, one + 1)); I(twice(text, top - top + 1));
  if (sizeof(long) == 8)
    I(twice(text + 3, top));
  else
    I(text[0]);
  NL;
  return 0;
}
