// lengths of variable-length types: evaluated once, where they are declared
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
int calls;
int side(int n) {
  calls++;
  return n;
}
int f(int n, int a[calls++], int b[n][side(n)]) { return sizeof b[0] / sizeof(int) + n; }
int g(int n, int a[static n], int* p[side(4)]) { return a[n - 1]; }
int main(void) {
  int n = 3, x[4][7], z = 0;
  for (int i = 0; i < 28; i++)
    x[i / 7][i % 7] = i;
  int (*a[2])[n] = {(void*)x, (void*)x[1]};
  n += 4;
  I(sizeof *a[0] / sizeof(int));
  I((*(a[0] + 1))[0]);
  I((*(a[1] + 2))[1]);
  I(calls);
  NL;
  I(f(2, 0, (void*)x));
  I(calls);
  I(g(2, x[1], 0));
  I(calls);
  NL;
  I(((int (*)[n++])x)[1][0]);
  I(n);
  I(sizeof(int[n--]));
  I(n);
  I(sizeof(char[side(3)][side(4)]));
  I(calls);
  NL;
  int (*(*pp)[2])[n] = &a;
  n = 1;
  I(sizeof *(*pp)[0]);
  typeof(int (*)[side(5)]) q = (void*)x;
  I(calls);
  I(q[2][1]);
  I(calls);
  NL;
  return 0;
}
