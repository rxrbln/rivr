// parameters with arrays of variable length
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386 arm64 rv64 rv32 ppc ppc64 ppc64be ppc-macos x86-64-windows i386-windows
#include "rt.h"
int trace(int n, int a[n][n]);
void clear(int n, int m, int a[*][*]);
int trace(int n, int a[n][n]) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s += a[i][i];
  return s + sizeof a[0];
}
void clear(int n, int m, int (*a)[m]) {
  for (int i = 0; i < n; i++)
    for (int k = 0; k < m; k++)
      a[i][k] = i * 10 + k;
}
double cube(int n, double a[static 1][n][n + 1], int i) { return a[i][n - 1][n]; }
int main(void) {
  int a[3][3], n = 4;
  clear(3, 3, a);
  I(trace(3, a)), I(a[2][1]), NL;
  int v[n][n];
  clear(n, n, v);
  I(trace(n, v)), I(v[3][2]), NL;
  double d[2][2][3] = {[1][1][2] = 6.5};
  I(cube(2, d, 1) * 10), NL;
}
