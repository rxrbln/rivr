// loads that leave a loop for the vectorizer: those of its header also where
// the body never runs, those off one base as one range; the smaller and larger
// value by an exact difference: unsigned, and with bounds found in a loop
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define EACH(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11)
#define DECL(k) int t##k;
#define LOAD(k) t##k = p[k * 3],
#define SUM(k) +t##k
#define LAST(k) +t##k*(k + 1)

__attribute__((noinline)) int header(int* restrict a, int* restrict p, int n) {
  int i;
  EACH(DECL)
  for (i = 0; EACH(LOAD) i < n; i++)
    a[i] += 0 EACH(SUM);
  return i EACH(LAST);
}

// k[0] and k[far]: the check covers a store between them
__attribute__((noinline)) void apart(int* a, int* k, int n) {
  for (int i = 0; i < n; i++)
    a[i] = k[0] + k[1 << 12] * 3;
}

__attribute__((noinline)) unsigned umin100(short a) {
  unsigned x = a;
  return x < 100 ? x : 100;
}

__attribute__((noinline)) unsigned umin(short a, short b) {
  unsigned x = a, y = b;
  return x < y ? x : y;
}

__attribute__((noinline)) unsigned umax(short a, short b) {
  unsigned x = a, y = b;
  return x > y ? x : y;
}

__attribute__((noinline)) int bounds(short* a, int n, int q0) {
  int q = q0 & 0xffff, p = 40000, s = 0;
  for (int i = 0; i < n; i++) {
    int d = p - q, x = q + (d & (d >> 31));
    s += (x < 0) * 100 + ((x & 0xffff) == x);
    p = a[i];
  }
  return s;
}

int a[8], p[40], far[(1 << 12) + 8];
short v[] = {-1, 5, -3, 32767, -32768, 9, 0, 1};

int main(void) {
  for (int j = 0; j < 40; j++)
    p[j] = j + 1;
  I(header(a, p, 0)), I(header(a, p, 3)), NL;
  far[0] = 1;
  far[1 << 12] = 2;
  apart(far + (1 << 12), far, 6);
  for (int i = 0; i < 6; i++)
    I(far[(1 << 12) + i]);
  NL;
  U(umin100(-1)), U(umin100(7)), U(umin(0, -1)), U(umax(0, -1));
  I(bounds(v, 8, 100)), NL;
  return 0;
}
