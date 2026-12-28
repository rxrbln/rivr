// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: rv64 +v packed !vse32.v
// codegen: rv64 +v colmax vse32.v
// modes: cpu ext
// loops with loops inside, vectors of the outer one's steps
#include "rt.h"
typedef unsigned char u8;
typedef short i16;
typedef unsigned u32;
#define N 67
#define F __attribute__((noinline)) static void

static float fa[N][N], fb[N][N], fo[N + 1];
static double da[N][N], db[N][N], dc[N][N];
static int ia[N][N], ib[N][N], io[N + 1];
static i16 h[N][N], ho[N + 1];
static u8 b[N][N], bo[N + 1];

F colsum(float* restrict o, float (*restrict m)[N], int n) {
  for (int j = 0; j < n; j++) {
    float s = 0;
    for (int i = 0; i < 8; i++)
      s += m[i][j];
    o[j] = s;
  }
}
F colmax(int* restrict o, int (*restrict m)[N], int n, int k) {
  for (int j = 0; j < n; j++) {
    int s = -2147483647;
    for (int i = 0; i < k; i++)
      s = m[i][j] > s ? m[i][j] : s;
    o[j] = s;
  }
}
F matmul(double (*restrict c)[N], double (*restrict a)[N], double (*restrict e)[N], int n) {
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) {
      double s = 0;
      for (int k = 0; k < n; k++)
        s += a[i][k] * e[k][j];
      c[i][j] = s;
    }
}
F matmul64(double (*restrict c)[N], double (*restrict a)[N], double (*restrict e)[N]) {
  for (int i = 0; i < 64; i++)
    for (int j = 0; j < 64; j++) {
      double s = 1;
      for (int k = 0; k < 64; k++)
        s += a[i][k] * e[k][j];
      c[i][j] = s;
    }
}
F horner(float* restrict o, const float* restrict x, const float* restrict p, int n, int d) {
  for (int j = 0; j < n; j++) {
    float r = p[0];
    for (int k = 1; k <= d; k++)
      r = r * x[j] + p[k];
    o[j] = r;
  }
}
F strided(int* restrict o, int (*restrict m)[N], int n, int k, u32 q) {
  for (int j = 0; j < n; j++) {
    int s = j ? 5 : 5;
    for (int i = 0; i < k; i += 3) {
      s ^= m[i][j] * 7;
      if (q & 1)
        s += m[i][0];
      else
        s -= i;
    }
    o[j] = s;
  }
}
F deep(int* restrict o, int (*restrict m)[N], int (*restrict e)[N], int n) {
  for (int j = 0; j < n; j++) {
    u32 s = 0;
    for (int i = 0; i < 5; i++) {
      u32 t = 1;
      for (int k = i; k < 9; k++)
        t = t * m[k][j] + e[k][i];
      s += t;
    }
    o[j] = s;
  }
}
F narrowsum(i16* restrict o, i16 (*restrict m)[N], int n) {
  for (int j = 0; j < n; j++) {
    i16 s = 0;
    for (int i = 0; i < 40; i++)
      s += m[i][j];
    o[j] = s;
  }
}
F bytes(u8* restrict o, u8 (*restrict m)[N], int n) {
  for (int j = 0; j < n; j++) {
    int s = 0;
    for (int i = 0; i < 16; i++)
      s += m[i][j];
    o[j] = (s + 8) >> 4;
  }
}
// what an outer loop of vectors would read too early or write too late
F prefix(float (*m)[N], int n) {
  for (int j = 1; j < n; j++)
    for (int i = 0; i < 20; i++)
      m[i][j] += m[i][j - 1];
}
F diagonal(int (*m)[N], int n) {
  for (int j = 0; j < n; j++)
    for (int i = 0; i < 9; i++)
      m[i][j + 1] = m[i + 1][j] + 1;
}
F overlap(int* p, int n) {
  for (int j = 0; j < n; j++)
    for (int i = 0; i < 6; i++)
      p[2 * i + j] += j - i;
}
F rows(int (*m)[N], int n) {
  for (int j = 0; j < n; j++)
    for (int i = 1; i < 30; i++)
      m[i][j] = m[i][j] * 3 + i;
}
F above(int (*m)[N], int n) {
  for (int j = 0; j < n; j++)
    for (int i = 1; i < 30; i++)
      m[i][j] += m[i - 1][j];
}
F alias(int* o, int (*m)[N], int n) {
  for (int j = 0; j < n; j++) {
    int s = 0;
    for (int i = 0; i < 11; i++)
      s += m[i][j];
    o[j] = s;
  }
}

// elements at odd addresses
struct __attribute__((packed)) Odd { char c; int v[N]; };
static struct Odd odd;
F packed(struct Odd* restrict o, int (*restrict m)[N], int n) {
  for (int j = 0; j < n; j++) {
    u32 s = 1;
    for (int i = 0; i < 8; i++)
      s = s * 3 + m[i][j];
    o->v[j] = s;
  }
}
// near the largest nests, which variables' names must not count to
#define S(K) { u32 v = s ^ (K) * 77; s = (v << (K) % 5 + 1) + m[i][j]; }
#define S5(K) S(K) S(K + 1) S(K + 2) S(K + 3) S(K + 4)
F large(int* restrict o, int (*restrict m)[N], int n) {
  for (int j = 0; j < n; j++) {
    u32 s = 1;
    for (int i = 0; i < 20; i++) {
      S5(1) S5(6) S5(11) S5(16) S5(21) S5(26) S5(31) S5(36)
    }
    o[j] = s;
  }
}

// an inner sum of lanes that are zero or not, exact, beside a splat for all rounds
__attribute__((noinline)) int equals(const int* p, int m, int z) {
  int s = 0;
  for (int k = 0; k < m; k++)
    for (int j = z; j < 2; j++)
      if (p[0] == p[j])
        s += 7;
  return s;
}

static u32 mix(u32 r, u32 v) { return (r ^ v) * 16777619u + (r >> 13); }
#define SHOW(name, T, p, n) { u32 r = 7; const T* q = p; for (int i = 0; i < (n); i++) r = mix(r, (u32)(long long)(q[i] * 4ll)); U(r); }

int main(void) {
  u32 r = 99;
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++) {
      r = r * 1664525 + 1013904223;
      fa[i][j] = (int)(r >> 25) - 60, fb[i][j] = (r >> 24 & 7) * 0.5f;
      da[i][j] = (int)(r >> 26) - 30, db[i][j] = (r >> 20 & 15) * 0.25;
      ia[i][j] = (int)r >> 9, ib[i][j] = r >> 27;
      h[i][j] = r >> 16, b[i][j] = r >> 24;
    }
  for (int n = N; n > 0; n = n * 2 / 3) {
    for (int i = 0; i <= N; i++)
      fo[i] = 1, io[i] = 1, ho[i] = 1, bo[i] = 1;
    colsum(fo, fa, n); SHOW(colsum, float, fo, N + 1);
    colmax(io, ia, n, n); SHOW(colmax, int, io, N + 1);
    matmul(dc, da, db, n); SHOW(matmul, double, dc[0], N * N);
    horner(fo, fb[0], fa[1], n, 3); SHOW(horner, float, fo, N + 1);
    strided(io, ib, n, 31, n); SHOW(strided, int, io, N + 1);
    deep(io, ib, ia, n); SHOW(deep, int, io, N + 1);
    narrowsum(ho, h, n); SHOW(narrowsum, i16, ho, N + 1);
    bytes(bo, b, n); SHOW(bytes, u8, bo, N + 1);
    packed(&odd, ia, n); U(mix(odd.v[n - 1], odd.v[n / 2]));
    large(io, ia, n); SHOW(large, int, io, N + 1);
    NL;
  }
  matmul64(dc, da, db); SHOW(matmul64, double, dc[0], N * N);
  prefix(fa, N); SHOW(prefix, float, fa[0], N * N);
  diagonal(ib, N - 1); SHOW(diagonal, int, ib[0], N * N);
  overlap(ib[0], N); SHOW(overlap, int, ib[0], N * N);
  rows(ib, N); SHOW(rows, int, ib[0], N * N);
  above(ib, N); SHOW(above, int, ib[0], N * N);
  alias(ib[2] + 5, ib, N); SHOW(alias, int, ib[0], N * N);
  U(equals(ib[3], 5, -90));
  NL;
  return 0;
}
