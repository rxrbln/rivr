// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Loops of a few steps with branches in their bodies are unrolled whole.
// codegen: x86-64 - twice ops<=62
// codegen: x86-64 - stores branches<=10
// codegen: x86-64 - three branches<=16
#include "rt.h"

#define FN __attribute__((noinline))
static const int tab[16] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3};

FN int twice(const int *p, int *q) {
  int s = 0, last = 0;
  for (int i = 0; i < 2; i++) {
    int x = p[i];
    if (x > 100) {
      x = tab[x & 15] * 7;
      s += x >> 2;
    } else if (x < 0)
      s -= tab[-x & 15];
    last = x + i;
    s += x;
  }
  *q = s;
  return last;
}
FN int three(const int *p) {
  int i = 0, s = 1;
  do {
    if (p[i] & 1)
      s = s * p[i] + tab[s & 15];
    else
      s ^= p[i] / 3;
  } while (++i < 3);
  return s + i;
}
FN int stores(int *p, int k) {
  int n = 2;
  while (n--) {
    if (p[n] > k) {
      p[n] = tab[p[n] & 15];
      k += n;
    } else
      p[n + 2] -= tab[k & 15] / (n + 1);
  }
  return k * 10 + n;
}
FN unsigned swapped(unsigned a, unsigned b, int k) {
  unsigned char i = 254;
  do {
    unsigned t = a;
    a = b;
    if (k > (int)(t & 7))
      b = t * 5 + tab[t & 15];
    else
      b = t >> 1;
  } while (++i);
  return a * 3 + b;
}
FN int nested(const int *p, int n) {
  int s = 0;
  for (int j = 0; j < n; j++)
    for (int i = 0; i < 2; i++)
      if (p[i + j] > j)
        s += tab[p[i + j] & 15] << i;
      else
        s -= tab[j & 15];
  return s;
}
FN double floats(const double *p, double k) {
  double s = 0;
  for (int i = 4; i > 0; i -= 2) {
    double t = p[i - 1] < 0 ? -p[i - 1] : p[i - 1];
    if (t == k)
      s += tab[(int)t & 15] / 2.0;
    else
      s -= t * k;
  }
  return s;
}

int main(void) {
  static const int v[] = {0, 5, 101, -3, 250, 77, -90, 12, 1000, 1001, 6, -7, 8};
  static const double d[] = {1.5, -2.0, 3.0, 2.0, -7.25, 9.0};
  for (int i = 0; i + 4 < (int)(sizeof v / sizeof *v); i++) {
    int q, m[4] = {v[i], v[i + 1], v[i + 2], v[i + 3]};
    I(twice(v + i, &q)), I(q);
    I(three(v + i));
    I(stores(m, v[i + 4])), I(m[0]), I(m[1]), I(m[2]), I(m[3]);
    U(swapped((unsigned)v[i], (unsigned)v[i + 1], i));
    I(nested(v, i));
    NL;
  }
  I(floats(d, 2.0) * 100), I(floats(d + 1, 3.0) * 100), NL;
  return 0;
}
