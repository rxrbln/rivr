// Byte swaps and descending arrays in vector lanes: byte reversal
// instructions, byte permutes, rotates of 16-bit lanes; counts of compares of
// words, clamps and conversions of float lanes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: ppc 7400 swap32 vperm
// codegen: arm64 - swap16 rev16.v
// codegen: arm64 - swap32 rev32.v
// codegen: arm64 - swap64 rev64.v
// codegen: rv64 rva23 swap32 vrev8.v
// codegen: rv64 rva23+xtheadvector swap32 !vrev8.v
#include "rt.h"
#include <stdint.h>

enum { N = 37 };

__attribute__((noinline)) void swap16(uint16_t *restrict d, const uint16_t *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = __builtin_bswap16(s[i]);
}
__attribute__((noinline)) void swap32(uint32_t *restrict d, const uint32_t *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = __builtin_bswap32(s[i]) + 1;
}
__attribute__((noinline)) void swap64(uint64_t *restrict d, const uint64_t *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = __builtin_bswap64(s[i]);
}
__attribute__((noinline)) void down32(int *restrict d, const int *restrict s, int n) {
  for (int i = n - 1; i >= 0; i--)
    d[i] = s[i] ^ i;
}
__attribute__((noinline)) void turn16(short *restrict d, const short *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[n - 1 - i];
}
__attribute__((noinline)) int above(const int *a, int n, int t) {
  int c = 0;
  for (int i = 0; i < n; i++)
    c += a[i] > t;
  return c;
}
__attribute__((noinline)) void clampf(float *restrict d, const float *restrict s, int n, float lo, float hi) {
  for (int i = 0; i < n; i++)
    d[i] = s[i] < lo ? lo : s[i] > hi ? hi
                                      : s[i];
}
__attribute__((noinline)) void to_float(float *restrict d, const int *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i] * 0.25f;
}
__attribute__((noinline)) void to_int(int *restrict d, const float *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (int)(s[i] * 8.0f);
}

int main(void) {
  uint16_t a[N], b[N];
  uint32_t c[N], d[N];
  uint64_t e[N], f[N];
  int g[N], h[N];
  short p[N], q[N];
  float x[N], y[N];
  for (int i = 0; i < N; i++) {
    a[i] = (uint16_t)(i * 0x1234 + 7);
    c[i] = i * 0x01234567u + 0x89u;
    e[i] = i * 0x0123456789abcdefull + 0x55;
    g[i] = i * 7919 % 101 - 50;
    p[i] = (short)(i * 1111);
  }
  swap16(b, a, N);
  swap32(d, c, N);
  swap64(f, e, N);
  down32(h, g, N);
  turn16(q, p, N);
  uint64_t s = 0;
  for (int i = 0; i < N; i++) {
    s = s * 31 + b[i];
    s = s * 31 + d[i];
    s = s * 31 + f[i];
    s = s * 31 + (uint64_t)h[i];
    s = s * 31 + (uint64_t)q[i];
  }
  U(s);
  NL;
  for (int t = -60; t <= 60; t += 30)
    I(above(g, N, t));
  NL;
  to_float(x, g, N);
  clampf(y, x, N, -6.5f, 9.25f);
  to_int(h, y, N);
  for (int i = 0; i < N; i++)
    I(h[i]);
  NL;
  return 0;
}
