/* quotient and remainder of the same 64-bit operands: one division
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef unsigned long long u64;
typedef long long i64;
#define NI __attribute__((noinline))

NI static void ud(u64 a, u64 b, u64* q, u64* r) {
  *q = a / b;
  *r = a % b;
}
NI static void sd(i64 a, i64 b, i64* q, i64* r) {
  *r = a % b;
  *q = a / b;
}
/* the remainder alone, and the quotient in another block */
NI static i64 cond(i64 a, i64 b, int c) {
  i64 r = a % b;
  if (c)
    r += a / b;
  return r;
}
/* signed and unsigned of the same operands are two divisions */
NI static u64 mixed(i64 a, i64 b) { return (u64)(a / b) + (u64)a % (u64)b; }
NI static int digits(u64 x, char* p) {
  int n = 0;
  do {
    p[n++] = (char)('0' + x % 10);
    x /= 10;
  } while (x);
  return n;
}
NI static u64 twice(u64 a, u64 b) { return a / b + a % b + a / b * 3 + a % b * 5; }

int main(void) {
  static const i64 v[] = {0, 1, -1, 7, -7, 10, 1000000007ll, -1000000007ll, 0x123456789abcdefll, -0x123456789abcdefll,
                          0x7fffffffffffffffll, -0x7fffffffffffffffll, 0x100000000ll, 0xffffffffll};
  char d[24];
  for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
    u64 h = 0;
    for (unsigned j = 1; j < sizeof v / sizeof *v; j++) {
      u64 q, r;
      i64 sq, sr;
      ud((u64)v[i], (u64)v[j], &q, &r);
      sd(v[i], v[j], &sq, &sr);
      h = h * 31 + q;
      h = h * 31 + r;
      h = h * 31 + (u64)sq;
      h = h * 31 + (u64)sr;
      h = h * 31 + (u64)cond(v[i], v[j], (int)(j & 1));
      h = h * 31 + mixed(v[i], v[j]);
      h = h * 31 + twice((u64)v[i], (u64)v[j]);
    }
    U(h);
    I(digits((u64)v[i], d));
    I(d[0]);
    NL;
  }
  return 0;
}
