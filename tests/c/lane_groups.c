// Fields of structures in vector lanes from arrays of any alignment: permuted
// blocks, realigned from aligned vectors on AltiVec
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: ppc 7400 gray lvx
#include "rt.h"
#include <stdint.h>

enum { N = 53 };
typedef struct {
  uint8_t r, g, b;
} RGB;
typedef struct {
  int16_t x, y, z;
} P3;
typedef struct {
  float x, y, z, w;
} V4;

__attribute__((noinline)) void gray(uint8_t *restrict d, const RGB *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (s[i].r * 77 + s[i].g * 150 + s[i].b * 29) >> 8;
}
__attribute__((noinline)) void sum3(int16_t *restrict d, const P3 *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (int16_t)(s[i].x + 2 * s[i].y - s[i].z);
}
__attribute__((noinline)) void wide3(int *restrict d, const P3 *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i].x * 3 + s[i].z;
}
__attribute__((noinline)) void dot4(float *restrict d, const V4 *restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i].x * 2 + s[i].y * 4 + s[i].z - s[i].w;
}

int main(void) {
  static _Alignas(16) uint8_t in[N * 16 + 64], out[N * 4 + 64];
  static _Alignas(16) int16_t sh[N * 3 + 16];
  static _Alignas(16) float fl[N * 4 + 8];
  for (unsigned i = 0; i < sizeof in; i++)
    in[i] = (uint8_t)(i * 37 + i / 7);
  for (int i = 0; i < N * 3 + 16; i++)
    sh[i] = (int16_t)(i * 7919);
  for (int i = 0; i < N * 4 + 8; i++)
    fl[i] = i % 23 - 7;
  for (int o = 0; o < 16; o++) {
    uint64_t h = 0;
    for (int n = N - 3; n <= N; n++) {
      gray(out + 16 - o, (const RGB *)(in + o), n);
      for (int i = 0; i < n; i++)
        h = h * 31 + out[16 - o + i];
      int16_t *s = (int16_t *)(out + (o & 14));
      sum3(s, (const P3 *)(sh + (o * 3 & 7)), n);
      for (int i = 0; i < n; i++)
        h = h * 31 + (uint64_t)s[i];
      int *w = (int *)(out + (o & 12));
      wide3(w, (const P3 *)(sh + (o >> 1)), n);
      for (int i = 0; i < n; i++)
        h = h * 31 + (uint64_t)w[i];
      float *f = (float *)(out + (o * 4 & 12));
      dot4(f, (const V4 *)(fl + (o >> 2)), n);
      for (int i = 0; i < n; i++)
        h = h * 31 + (uint64_t)(int64_t)f[i];
    }
    U(h);
  }
  NL;
  return 0;
}
