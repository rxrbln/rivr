/* rivr - sums of inner loops in lanes of the outer loop's steps, or for many inner steps in the inner loop's own:
   by index, through pointers, of narrow values, of two inner loops; every count, values exact in any order
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
// flags: -O3
#include "rt.h"

#define NI __attribute__((noinline))
#define FIR(name, T, S)                                                                       \
  NI void name(T* restrict d, const S* a, const S* c, int n, int m) {                         \
    for (int i = 0; i < n; i++) {                                                             \
      T s = 0;                                                                                \
      for (int j = 0; j < m; j++)                                                             \
        s += (T)a[i + j] * c[j];                                                              \
      d[i] = s;                                                                               \
    }                                                                                         \
  }                                                                                           \
  NI void name##Walk(T* restrict d, const S* a, const S* c, int n, int m) {                   \
    for (int i = 0; i < n; i++) {                                                             \
      const S *p = a + i, *q = c;                                                             \
      T s = 1;                                                                                \
      for (int j = m; j > 0; j--)                                                             \
        s += (T) * p++ * *q++;                                                                \
      *d++ = s;                                                                               \
    }                                                                                         \
  }                                                                                           \
  NI void name##Two(T* restrict d, const S* a, const S* c, int n, int m) {                    \
    for (int i = 0; i < n; i++) {                                                             \
      T s = 0, t = a[i];                                                                      \
      for (int j = 0; j < 12; j++)                                                            \
        s += (T)a[i + j] * c[j];                                                              \
      for (int j = 2; j < m; j++)                                                             \
        t -= (T)a[i + j] * c[j - 2];                                                          \
      d[i] = s + t;                                                                           \
    }                                                                                         \
  }                                                                                           \
  static int name##Test(void) {                                                               \
    static S a[N + M], c[M];                                                                  \
    static T d[N + 1];                                                                        \
    int bad = 0;                                                                              \
    for (int i = 0; i < N + M; i++)                                                           \
      a[i] = (S)(i * 7 % 23 - 11);                                                            \
    for (int i = 0; i < M; i++)                                                               \
      c[i] = (S)(i * 5 % 17 - 8);                                                             \
    for (int n = 0; n <= N; n += n < 36 ? 1 : 13)                                             \
      for (int m = 0; m <= M; m += m < 10 ? 1 : 31)                                           \
        for (int k = 0; k < 3; k++) {                                                         \
          for (int i = 0; i <= N; i++)                                                        \
            d[i] = 99;                                                                        \
          (k == 0 ? name : k == 1 ? name##Walk                                                \
                                  : name##Two)(d, a, c, n, m);                                \
          for (int i = 0; i <= N; i++) {                                                      \
            long w = 99;                                                                      \
            if (i < n) {                                                                      \
              w = k == 1 ? 1 : k == 2 ? (long)a[i]                                            \
                                      : 0;                                                    \
              for (int j = k == 2 ? 2 : 0; j < m; j++)                                        \
                w += k == 2 ? -(long)a[i + j] * (long)c[j - 2] : (long)a[i + j] * (long)c[j]; \
              for (int j = 0; k == 2 && j < 12; j++)                                          \
                w += (long)a[i + j] * (long)c[j];                                             \
            }                                                                                 \
            bad += d[i] != (T)w;                                                              \
          }                                                                                   \
        }                                                                                     \
    return bad;                                                                               \
  }

enum { N = 75,
       M = 134 };
FIR(floats, float, float)
FIR(doubles, double, double)
FIR(ints, int, int)
FIR(shorts, int, short)
FIR(bytes, int, signed char)
FIR(longs, long, int)

int main(void) {
  I(floatsTest()), I(doublesTest()), I(intsTest()), I(shortsTest()), I(bytesTest()), I(longsTest()), NL;
  return 0;
}
