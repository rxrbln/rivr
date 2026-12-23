// nested loops that the vectorizer's loop copies leave without blocks: a
// search loop was then analyzed by stale block numbers (memory error)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
static int h;
static int* const i = &h;
static long long j = -1, k = 7;
static int l = 5;
static unsigned short m = 6;
unsigned long long u;
signed char x;

static int find(void) {
  for (u = 0; 0 <= 1; u += 1) {
    for (j = 1; j >= 0; j -= 1)
      for (k = 1; k >= 0; k -= 1)
        for (x = 1; x >= 0; x -= 1)
          for (m = 0; m <= 2; m += 1)
            return 77;
    for (l = 0; l <= 1; l += 1)
      for (m = 0; m <= 1; m += 1) {
      }
  }
}

int main(void) {
  *i = find();
  I(h), I(j), I(k), I(l), U(m), U(u), I(x);
  NL;
  return 0;
}
