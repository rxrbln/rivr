// sums of products with a counter narrowed to 8 bits, of three factors, with differences as unsigned short
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

#define SUM(f, T, e)                                          \
  __attribute__((noinline)) static int f(const T* a, int m) { \
    int s = 0;                                                \
    for (int j = 0; j < m; j++)                               \
      s += e;                                                 \
    return s;                                                 \
  }

SUM(t0, unsigned char, a[j] * (unsigned char)j)
SUM(t1, unsigned char, a[j] * (signed char)j)
SUM(t2, unsigned char, a[j] * (unsigned char)(j + 3))
SUM(t3, signed char, a[j] * (signed char)(200 - j))
SUM(t4, short, a[j] * (unsigned char)j)
SUM(t5, short, a[j] * (signed char)(j * 5))
SUM(t6, short, a[j] * (short)j - (unsigned char)j * (signed char)j)
SUM(t7, unsigned char, (unsigned char)j*(signed char)j)
SUM(t8, unsigned char, (a[j] & 15) * (a[j + 1] & 15) * a[j])
SUM(t9, unsigned char, (unsigned short)(a[j] - a[j + 1]) * (signed char)j)
SUM(u0, signed char, (unsigned short)a[j] * a[j])
SUM(u1, short, (unsigned short)(a[j] >> 9) * (a[j] & 7))

int main() {
  static unsigned char b[601];
  static signed char c[600];
  static short h[600];
  for (int i = 0; i < 600; i++)
    b[i] = i * 7 + 3, c[i] = i * 5 - 9, h[i] = i * 111 - 20000;
  for (int m = 0; m < 600; m = m * 2 + 5) {
    I(t0(b, m)), putstr(" "), I(t1(b, m)), putstr(" "), I(t2(b, m)), putstr(" "), I(t3(c, m)), putstr(" ");
    I(t4(h, m)), putstr(" "), I(t5(h, m)), putstr(" "), I(t6(h, m)), putstr(" "), I(t7(b, m)), NL;
    I(t8(b, m)), putstr(" "), I(t9(b, m)), putstr(" "), I(u0(c, m)), putstr(" "), I(u1(h, m)), NL;
  }
}
