// switch on __int128: words apart, ranges, no default, falling through, from the
// middle of a loop, signed and unsigned order
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
typedef __int128 S;
typedef unsigned __int128 W;
#define BIG(hi, lo) (((S)(hi) << 64) | (lo))
int calls;
S next(S x) {
  calls++;
  return x;
}
int pick(S x) {
  switch (next(x)) {
  case 1: return 1;
  case -1: return 2;
  case BIG(1, 1): return 3;
  case BIG(-5, 7)... BIG(-5, 9): return 4;
  case BIG(2, 0)... BIG(3, 5): return 5;
  case (S)((W)1 << 127): return 6;
  default: return 0;
  }
}
int through(W x) {
  int n = 0;
  switch (x) {
  case ~(W)0: n += 1;
  case 5: n += 10; break;
  case (W)1 << 127 ... ((W)1 << 127) + 5: n += 100;
  }
  return n;
}
int loop(W x, int n) {
  int sum = 0;
  switch (x) {
    while (n > 0) {
    case 3: sum += 1; n--;
    case (W)3 << 64: sum += 10; n--;
    }
  }
  return sum;
}
int main(void) {
  static const S in[] = {0, 1, -1, BIG(1, 1), BIG(1, 0), BIG(0, 1) + 1, BIG(-5, 7), BIG(-5, 9), BIG(-5, 10), BIG(2, 0), BIG(2, ~0ull), BIG(3, 5), BIG(3, 6), (S)((W)1 << 127)};
  for (unsigned i = 0; i < sizeof in / sizeof *in; i++)
    I(pick(in[i])), putstr(" ");
  NL, I(calls), NL;
  I(through(-1)), I(through(5)), I(through(6)), I(through((W)1 << 127)), I(through(((W)1 << 127) + 5)), I(through(((W)1 << 127) + 6)), NL;
  I(loop(3, 4)), I(loop((W)3 << 64, 4)), I(loop(0, 4)), NL;
  return 0;
}
