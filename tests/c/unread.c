/* rivr - stores to arrays that nothing reads go, at any index and through moving pointers, all others stay;
   a value twice in an operation after a loop, a join of two equal vectors
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef int v4 __attribute__((vector_size(16)));
union U {
  v4 v;
  int i[4];
  float f[4];
};
struct Q {
  v4 x, y;
};

int calls;
long gate = 1;

__attribute__((weak)) int sum(const int* p, int n) {
  int s = 0;
  while (n-- > 0)
    s += *p++;
  calls++;
  return s;
}

__attribute__((noinline)) static int filled(int n, int* p) {
  double a[64];
  int c[16] = {0};
  char text[32], *t = text;
  for (int i = 0; i < n; i++) {
    a[i] = i;
    c[p[i] & 15] = 3;
    *t++ = (char)p[i];
  }
  return (int)(t - text);
}

// one array read, through a pointer that may be either's
__attribute__((noinline)) static int either(int n, int* p) {
  int a[8] = {0}, b[8] = {0}, *q = n & 1 ? a : b;
  for (int i = 0; i < 8; i++)
    q[i] = p[i] + n;
  a[1] += 100;
  return a[1] + a[7];
}

__attribute__((noinline)) static int passed(int n, int* p) {
  int a[8], *end = a + 8;
  for (int* q = a; q != end; q++)
    *q = *p++ * n;
  return sum(a, 8);
}

// the address of one array stored in another
__attribute__((noinline)) static int kept(int n) {
  int a[4], *at[4];
  for (int i = 0; i < 4; i++) {
    a[i] = i * n;
    at[i] = a + (3 - i);
  }
  return *at[n & 3];
}

__attribute__((noinline)) int twice(int* a, int* restrict b, int y) {
  int s = 0, t = 1;
  for (int i = 1; i != 6; i++) {
    int j = 1;
    do {
      if (b[j] == 0)
        t += a[j];
    } while (++j < 1);
    if (t == 0)
      s -= i;
    else if (t + t == y * s)
      continue;
  }
  return s;
}

__attribute__((noinline)) int joined(int x, int* p) {
  struct Q q = {{0}, {0}};
  union U u;
  v4 v = {x};
  if (gate > 0) {
    *p = 0;
    q.x = q.y;
  }
  if (p[1] < 9) {
    u.f[3] = x;
    while (sum(p, 1) < 3) {
      u.v = q.x - v;
      p[0] += (sum(u.i, 4) != 0) + 1;
    }
  }
  return p[0];
}

int main(void) {
  int p[8] = {3, 1, 4, 1, 5, 9, 2, 6}, z[8] = {0}, m[2] = {0, -1};
  I(filled(8, p)), I(either(1, p)), I(either(2, p)), I(passed(3, p)), NL;
  I(kept(5)), I(kept(6)), I(kept(7)), NL;
  I(twice(m, z, 7)), I(joined(7, z)), I(calls), NL;
  return 0;
}
