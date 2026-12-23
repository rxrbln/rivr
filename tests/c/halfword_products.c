// sums of products of signed halfwords and bytes (pmaddwd, vmsumshm): extreme
// values, constants, several terms, wider sums and values that do not fit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"
#define N 131
#define F __attribute__((noinline))
short a[N], b[N];
unsigned short u[N];
signed char c[N];
unsigned char d[N];

F int dot(int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i]; return s; }
F int square(int n) { int s = 1; for (int i = 0; i < n; i++) s += a[i] * a[i]; return s; }
F int constant(int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] * -32768; return s; }
F int large(int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] * 40000; return s; }
F int terms(int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i] + c[i] * 3 + a[i] * d[i]; return s; }
F int bytes(int n) { int s = 0; for (int i = 0; i < n; i++) s += c[i] * d[i]; return s; }
F int ssd(int n) { int s = 0; for (int i = 0; i < n; i++) { int e = c[i] - d[i]; s += e * e; } return s; }
F int over(int n) { int s = 0; for (int i = 0; i < n; i++) { int e = a[i] - b[i]; s += e * e; } return s; }
F unsigned unsig(int n) { unsigned s = 0; for (int i = 0; i < n; i++) s += u[i] * (unsigned)u[i]; return s; }
F long long wide(int n) { long long s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i]; return s; }
F int minus(int n) { int s = 0; for (int i = 0; i < n; i++) s -= a[i] * b[i]; return s; }
F int cond(int n) { int s = 0; for (int i = 0; i < n; i++) if (c[i] > 0) s += a[i] * b[i]; return s; }
F int shared(int n) { int s = 0; for (int i = 0; i < n; i++) { int p = a[i] * b[i]; s += p; u[i] = p; } return s; }
F int two(int n) { int s = 0, t = 0; for (int i = 0; i < n; i++) s += a[i] * b[i], t += b[i]; return s ^ t; }

int main(void) {
  for (int n = 0; n <= N; n = n * 2 + 1 + n % 3) {
    for (int i = 0; i < N; i++) {
      unsigned r = (i + n) * 0x9e3779b1u;
      a[i] = r >> 16, b[i] = r >> 8, u[i] = r, c[i] = r >> 24, d[i] = r >> 20;
      if (i % 5 == 2)
        a[i] = b[i] = -32768, c[i] = -128, d[i] = 255, u[i] = 65535;
    }
    I(dot(n)), I(square(n)), I(constant(n)), I(large(n)), I(terms(n)), I(bytes(n)), I(ssd(n));
    I(over(n)), U(unsig(n)), I((int)(wide(n) >> 7)), I(minus(n)), I(cond(n)), I(two(n)), I(shared(n)), U(u[0] + u[N / 2]);
    NL;
  }
  for (int i = 0; i < N; i++)
    a[i] = b[i] = -32768;
  I(dot(N)), I(square(N)), I((int)(wide(N) >> 20));
  NL;
  return 0;
}
