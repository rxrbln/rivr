// loops of integers converted to float lanes, of all widths, with sums,
// products and unsigned values that need more than 32 signed bits
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"
#define N 67
#define F __attribute__((noinline))
int a[N];
short h[N];
unsigned char b[N];
unsigned u[N];
long long l[N];
float x[N];
double d[N];

F void ints(int n) { for (int i = 0; i < n; i++) x[i] = a[i]; }
F void scaled(int n, float s) { for (int i = 0; i < n; i++) x[i] = a[i] * s; }
F void shorts(int n) { for (int i = 0; i < n; i++) x[i] = h[i] * 0.5f; }
F void bytes(int n) { for (int i = 0; i < n; i++) x[i] = b[i] * 0.25f; }
F void products(int n) { for (int i = 0; i < n; i++) x[i] = h[i] * b[i]; }
F void unsig(int n) { for (int i = 0; i < n; i++) x[i] = u[i]; }
F void longs(int n) { for (int i = 0; i < n; i++) x[i] = l[i]; }
F void doubles(int n) { for (int i = 0; i < n; i++) d[i] = a[i]; }
F void back(int n) { for (int i = 0; i < n; i++) h[i] = (short)(int)(h[i] * 0.5f); }

static void show(void) {
  unsigned s = 0;
  for (int i = 0; i < N; i++) {
    union { float f; unsigned u; } c;
    c.f = x[i];
    s = s * 31 + c.u;
    s = s * 31 + (unsigned)(int)(d[i] / 3) + h[i];
    x[i] = d[i] = 0;
  }
  U(s);
}
int main(void) {
  for (int i = 0; i < N; i++) {
    unsigned r = i * 0x9e3779b1u;
    a[i] = (int)(r >> i % 24) * (i & 1 ? -1 : 1), h[i] = r >> 16, b[i] = r >> 24, u[i] = r;
    l[i] = (long long)((unsigned long long)r << 21) * (i & 2 ? -1 : 1);
  }
  a[3] = -2147483647 - 1, a[4] = 2147483647, a[5] = 16777217, a[6] = -16777219;
  for (int n = 0; n <= N; n = n * 2 + 3) {
    ints(n), show(), scaled(n, 0.125f), show(), shorts(n), show(), bytes(n), show();
    products(n), show(), unsig(n), show(), longs(n), show(), doubles(n), show();
    NL;
  }
  back(N), show();
  NL;
  return 0;
}
