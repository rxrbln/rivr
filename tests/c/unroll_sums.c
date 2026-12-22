// loops unrolled by hand with a sum per copy, `i + K - 1 < n` tests and int
// counters: re-rolled and vectorized, against the same steps one by one
// codegen: x86-64 - fzero mulps|vmulps
// codegen: x86-64 - ints2 paddd|vpaddd
// codegen: x86-64 - offset paddd|vpaddd
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define LOOP2(T, name, E, op, C)                                             \
  __attribute__((noinline)) T name(const E *a, const E *b, C i, C n, T *s) { \
    T x = s[0], y = s[1];                                                    \
    for (; i + 1 < n; i += 2) {                                              \
      x = x op(T) a[i] * b[i];                                               \
      y = y op(T) a[i + 1] * b[i + 1];                                       \
    }                                                                        \
    s[0] = x;                                                                \
    s[1] = y;                                                                \
    return (T)i;                                                             \
  }

LOOP2(float, fl2, float, +, int)
LOOP2(double, db2, double, -, long)
LOOP2(int, ints2, int, +, int)
LOOP2(int, sh2, short, +, unsigned)
LOOP2(unsigned, by2, unsigned char, -, int)
LOOP2(long long, ll2, long long, +, int)
LOOP2(unsigned, xo2, unsigned, ^, unsigned long)

__attribute__((noinline)) int four(const int *a, int n, int *s) {
  int x = s[0], y = s[1], z = s[2], w = s[3], i;
  for (i = 0; i < n - 3; i += 4) {
    x += a[i];
    y += a[i + 1];
    z += a[i + 2];
    w += a[i + 3];
  }
  s[0] = x, s[1] = y, s[2] = z, s[3] = w;
  return i;
}

__attribute__((noinline)) float fzero(const float *a, const float *b, int n) {
  float x = 0, y = 0, z = 0, w = 0;
  for (int i = 0; i + 3 < n; i += 4) {
    x += a[i] * b[i];
    y += a[i + 1] * b[i + 1];
    z += a[i + 2] * b[i + 2];
    w += a[i + 3] * b[i + 3];
  }
  return x + 2 * y + 4 * z + 8 * w;
}

__attribute__((noinline)) int three(const int *a, int n) {
  int x = 1, y = 2, z = 3;
  for (int i = 0; i + 2 < n; i += 3) {
    x += a[i];
    y += a[i + 1];
    z += a[i + 2];
  }
  return x + 3 * y + 5 * z;
}

// the sums use each other's elements: no ring
__attribute__((noinline)) int crossed(const int *a, int n) {
  int x = 1, y = 2;
  for (int i = 0; i + 1 < n; i += 2) {
    x += a[i + 1];
    y += a[i];
  }
  return x - 3 * y;
}

// the bound in memory, an offset added to the index
struct bank {
  const int *a, *b;
  int n;
};
__attribute__((noinline)) int offset(const struct bank *k, int from) {
  const int *a = k->a, *b = k->b;
  int x = 0, y = 0, i;
  for (i = 0; i + 1 < k->n; i += 2) {
    x += a[from + i] * b[i];
    y += a[from + i + 1] * b[i + 1];
  }
  if (i < k->n)
    x += a[from + i] * b[i];
  return x - 7 * y;
}

// the second index is one more than the first's element, not the next element
__attribute__((noinline)) int indirect(const int *a, const int *b, int n) {
  int x = 0, y = 0;
  for (int i = 0; i + 1 < n; i += 2) {
    long k = i + b[i];
    x += a[k];
    y += a[k + 1];
  }
  return x - 7 * y;
}

#define N 75
static volatile int sink;

#define CHECK(T, name, E, op, C)                                       \
  static int check_##name(void) {                                      \
    static E a[N + 8], b[N + 8];                                       \
    int bad = 0;                                                       \
    for (int j = 0; j < N + 8; j++) {                                  \
      a[j] = (E)(j * 7 % 31 + 1);                                      \
      b[j] = (E)(j * 5 % 13 + 2);                                      \
    }                                                                  \
    for (int from = 0; from < 4; from++)                               \
      for (int n = 0; n < N; n++) {                                    \
        T s[2] = {3, 9}, x = 3, y = 9;                                 \
        T e = name(a, b, (C)from, (C)n, s);                            \
        int i = from;                                                  \
        for (; i + 1 < n; i += 2) {                                    \
          sink = i;                                                    \
          x = x op(T) a[sink] * b[sink];                               \
          y = y op(T) a[sink + 1] * b[sink + 1];                       \
        }                                                              \
        bad += s[0] != x || s[1] != y || e != (T)i;                    \
      }                                                                \
    return bad;                                                        \
  }

CHECK(float, fl2, float, +, int)
CHECK(double, db2, double, -, long)
CHECK(int, ints2, int, +, int)
CHECK(int, sh2, short, +, unsigned)
CHECK(unsigned, by2, unsigned char, -, int)
CHECK(long long, ll2, long long, +, int)
CHECK(unsigned, xo2, unsigned, ^, unsigned long)

int main(void) {
  static int a[N];
  static int d[2 * N];
  static float f[N], g[N];
  int bad4 = 0, bad3 = 0, badc = 0, bado = 0, badi = 0, badf = 0, wrap = 0;
  for (int j = 0; j < N; j++) {
    a[j] = j * 1234567 ^ j << 27;
    d[j] = d[N + j] = j * 11 % 17;
    f[j] = j % 9;
    g[j] = j % 5 + 1;
  }
  for (int n = 0; n < N; n++) {
    unsigned s[4] = {1, 2, 3, 4}, t[3] = {1, 2, 3}, c[2] = {1, 2};
    int r[4] = {1, 2, 3, 4}, i;
    float q[4] = {0};
    for (i = 0; i < n / 4 * 4; i++) {
      sink = i;
      s[sink % 4] += a[sink];
      q[sink % 4] += f[sink] * g[sink];
    }
    bad4 += four(a, n, r) != i;
    for (int j = 0; j < 4; j++)
      bad4 += (unsigned)r[j] != s[j];
    badf += fzero(f, g, n) != q[0] + 2 * q[1] + 4 * q[2] + 8 * q[3];
    for (i = 0; i < n / 3 * 3; i++) {
      sink = i;
      t[sink % 3] += a[sink];
    }
    bad3 += (unsigned)three(a, n) != t[0] + 3 * t[1] + 5 * t[2];
    for (i = 0; i < n / 2 * 2; i++) {
      sink = i;
      c[sink % 2 ^ 1] += a[sink];
    }
    unsigned o[2] = {0, 0}, e[2] = {0, 0};
    struct bank k = {d, d + 5, n};
    for (i = 0; i < n; i++) {
      sink = i;
      o[sink % 2] += d[3 + sink] * d[5 + sink];
      if (i < n / 2 * 2)
        e[sink % 2] += d[(sink & ~1) + d[N + (sink & ~1)] + sink % 2];
    }
    bado += (unsigned)offset(&k, 3) != o[0] - 7 * o[1];
    badi += (unsigned)indirect(d, d + N, n) != e[0] - 7 * e[1];
    badc += (unsigned)crossed(a, n) != c[0] - 3 * c[1];
  }
  // a counter that wraps in the first test (32-bit pointers, a[-1] and a[0])
  short p[2] = {1, 2};
  int s[2] = {1, 4};
  wrap = 1;
  if (sizeof(p + 0) == 4) {
    s[0] = s[1] = 0;
    wrap = sh2(p + 1, p + 1, 4294967295u, 1, s);
  }
  I(check_fl2()), I(check_db2()), I(check_ints2()), I(check_sh2()), I(check_by2()), I(check_ll2()), I(check_xo2());
  NL;
  I(bad4), I(badf), I(bad3), I(badc), I(bado), I(badi), I(wrap), I(s[0]), I(s[1]);
  NL;
}
