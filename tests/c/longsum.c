// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: cpu ext
// long float sums, exact in any order
#include "rt.h"

#define N 64
static double a[N * 16], b[N * 16];
static float c[N * 4];

__attribute__((noinline)) double dot(const double* restrict x, const double* restrict y) {
  double s = 0;
  for (int k = 0; k < N; k++)
    s += x[k] * y[k * 16];
  return s;
}

__attribute__((noinline)) double line(const double* x, const double* y) {
  return x[0] * y[0] + x[1] * y[9] - x[2] * y[17] + x[3] * y[30] - x[4] * y[41] - x[5] * y[53] + x[6] * y[65] + x[7] * y[70] +
         x[8] * y[81] - x[9] * y[97] + x[10] * y[99] + x[11] * y[110];
}

// all terms subtracted, and a start from outside
__attribute__((noinline)) double less(double s, const double* x, const double* y) {
  for (int k = 0; k < 13; k++)
    s -= x[k] * y[k * 5];
  return s;
}

// one term with the first one's sign, then only others in its place
__attribute__((noinline)) double signs(double s, const double* x) {
  for (int k = 0; k < 5; k++)
    s = s - x[k] + x[k + 20] + x[k + 40] + x[k + 60];
  return s;
}

// a chain that recurs, a partial sum with a second use
__attribute__((noinline)) float steps(const float* x, int n, float* mid) {
  float s = 1;
  for (int k = 0; k < n; k += 10) {
    s = s + x[k] + x[k + 3] + x[k + 1] + x[k + 4] + x[k + 2];
    mid[k / 10] = s;
    s = x[k + 9] + (x[k + 5] + (x[k + 8] + (x[k + 6] + (x[k + 7] + s)))) - x[k + 1] - x[k + 2] - x[k + 4] + x[k];
  }
  return s;
}

// sums of sums
__attribute__((noinline)) double both(const double* x) {
  double s = 0, t = 0;
  for (int k = 0; k < 20; k += 2)
    s += x[k], t -= x[k + 1];
  return s - t;
}

int main() {
  float mid[6];
  for (int k = 0; k < N * 16; k++) {
    a[k] = k % 23 - 7;
    b[k] = k % 13 * 0.5;
  }
  for (int k = 0; k < N * 4; k++)
    c[k] = k % 17 * 0.25f;
  putd(dot(a, b));
  putd(line(a, b));
  putd(less(3, a, b));
  putd(signs(100, a));
  putd(both(a));
  putd(steps(c, 60, mid));
  for (int k = 0; k < 6; k++)
    putd(mid[k]);
  return 0;
}
