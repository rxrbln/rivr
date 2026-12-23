// lanes shifted by an invariant count, those of the lane width and above in the scalar loop
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 generic sar32 psrad
// codegen: arm64 generic sar32 sshl.v
// codegen: arm64 generic weight8 sshl.v
// codegen: arm +neon shl32 vshl.u
// codegen: ppc64 power8 shr32 vsrw
// codegen: rv64 rva23 shr16 vsrl.vx
#include "rt.h"

#define N 37
#define LOOP(name, T, U, op)                                                    \
  __attribute__((noinline)) void name(T* restrict d, const T* restrict s, U k, int n) { \
    for (int i = 0; i < n; i++)                                                 \
      d[i] = (T)(s[i] op k);                                                    \
  }
LOOP(shl16, unsigned short, int, <<)
LOOP(shr16, unsigned short, int, >>)
LOOP(sar16, short, int, >>)
LOOP(shl32, unsigned, int, <<)
LOOP(shr32, unsigned, unsigned, >>)
LOOP(sar32, int, int, >>)
LOOP(shl64, unsigned long long, int, <<)
LOOP(shr64, unsigned long long, int, >>)
LOOP(sar64, long long, unsigned, >>)

// weighted prediction, the count of a sum of products
__attribute__((noinline)) void weight8(unsigned char* restrict d, const unsigned char* restrict a,
                                       const unsigned char* restrict b, int k, int w, int v, int n) {
  for (int i = 0; i < n; i++) {
    int x = (a[i] * w + b[i] * v + (1 << k)) >> (k + 1);
    d[i] = (unsigned char)(x < 0 ? 0 : x > 255 ? 255 : x);
  }
}
// two counts, one of them the count of two shifts
__attribute__((noinline)) unsigned mixed(const unsigned* a, int j, int k, int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++)
    s += (a[i] >> j ^ a[i] << k) + (a[i] >> k);
  return s;
}

#define RUN(name, T, top)                                  \
  {                                                        \
    static T s[N], d[N];                                   \
    unsigned long long h = 0;                              \
    for (int i = 0; i < N; i++)                            \
      s[i] = (T)(0x9E3779B97F4A7C15ull * (unsigned)(i + 1) >> (sizeof(T) < 8 ? 7 : 0)); \
    for (int k = 0; k < top; k++) {                        \
      name(d, s, k, N);                                    \
      for (int i = 0; i < N; i++)                          \
        h = h * 31 + (unsigned long long)d[i];             \
    }                                                      \
    U(h);                                                  \
    NL;                                                    \
  }

int main(void) {
  // the promoted operand allows counts beyond a lane of 16 bits
  RUN(shl16, unsigned short, 32)
  RUN(shr16, unsigned short, 32)
  RUN(sar16, short, 32)
  RUN(shl32, unsigned, 32)
  RUN(shr32, unsigned, 32)
  RUN(sar32, int, 32)
  RUN(shl64, unsigned long long, 64)
  RUN(shr64, unsigned long long, 64)
  RUN(sar64, long long, 64)
  static unsigned char a[N], b[N], d[N];
  static unsigned w[N];
  unsigned h = 0;
  for (int i = 0; i < N; i++) {
    a[i] = (unsigned char)(i * 53);
    b[i] = (unsigned char)(i * 91 + 7);
    w[i] = 0x9E3779B9u * (unsigned)(i + 1);
  }
  for (int k = 0; k < 8; k++) {
    weight8(d, a, b, k, 40 - k * 9, 24, N);
    for (int i = 0; i < N; i++)
      h = h * 31 + d[i];
  }
  U(h);
  NL;
  h = 0;
  for (int k = 0; k < 32; k++)
    h = h * 31 + mixed(w, k, 31 - k, N);
  U(h);
  NL;
  return 0;
}
