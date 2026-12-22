// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// loops whose words are wider than the lanes that compute them
// codegen: x86-64 - to_float cvtdq2ps
// codegen: x86-64 - scale psrad pmulld|pmuludq
// codegen: x86-64 - rows pavgw
// codegen: x86-64 - lower pcmpgtb
// codegen: x86-64 - largest pcmpgtd
// codegen: x86-64 - down paddd
#include "rt.h"

typedef unsigned char u8;
typedef signed char i8;
typedef short i16;
typedef unsigned short u16;
typedef long long i64;
#define FN __attribute__((noinline))

// an index that is a value too
FN void up(int* d, int n) {
  for (int i = 0; i < n; i++)
    d[i + 1] += i + 1;
}
FN void down(int* d, int n) {
  for (int i = n - 1; i >= 0; i--)
    d[i] += i;
}
FN void odd(i16* d, int n) {
  for (int i = 0; i < n; i++)
    d[2 * i + 1] = 2 * i + 1;
}

// extremes, also without an instruction for them
FN int largest(const int* a, int n) {
  int m = a[0];
  for (int i = 1; i < n; i++)
    if (a[i] > m)
      m = a[i];
  return m;
}
FN int smallest(const int* a, int n) {
  int m = a[0];
  for (int i = 1; i < n; i++)
    if (a[i] < m)
      m = a[i];
  return m;
}
FN unsigned largestU(const unsigned* a, int n) {
  unsigned m = a[0];
  for (int i = 1; i < n; i++)
    if (a[i] > m)
      m = a[i];
  return m;
}
FN int largestB(const i8* a, int n) {
  i8 m = a[0];
  for (int i = 1; i < n; i++)
    if (a[i] > m)
      m = a[i];
  return m;
}

// range checks: differences below zero wrap
FN void lower(u8* restrict d, const u8* restrict s, int n) {
  for (int i = 0; i < n; i++) {
    u8 c = s[i];
    if (c >= 'A' && c <= 'Z')
      c += 32;
    d[i] = c;
  }
}
FN void wide(u8* restrict d, const u8* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (unsigned)(s[i] - 200) <= 100u ? 1 : s[i];
}
FN void below(unsigned* restrict d, const unsigned* restrict a, const unsigned* restrict b, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (i64)a[i] < (i64)b[i] ? a[i] : 7;
}

// shifts of which only low bits are stored
FN void scale(i16* restrict d, const i16* restrict a, int k, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (a[i] * k + 16384) >> 15;
}
FN void high(i16* restrict d, const int* restrict a, int k, int n) {
  for (int i = 0; i < n; i++)
    d[i] = ((i64)a[i] * k) >> 16;
}
FN void highU(u16* restrict d, const unsigned* restrict a, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (a[i] * 3ull) >> 15;
}

FN void to_float(float* restrict d, const int* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i] * 0.5f;
}

// fewer elements than lanes of their size
FN void rows(u8* restrict d, const u8* restrict s, int ds, int ss, int h) {
  for (int y = 0; y < h; y++, d += ds, s += ss)
    for (int x = 0; x < 8; x++)
      d[x] = (d[x] + s[x] + 1) >> 1;
}

unsigned seed = 1;
u8 b[1200], c[1200];
i16 h[300], g[300];
int w[300], v[300];
unsigned p[300], q[300], r[300];
float f[300];

FN int rnd(void) {
  seed = seed * 1103515245u + 12345;
  return (int)(seed ^ seed >> 15);
}

int main(void) {
  for (int n = 1; n < 70; n += n < 20 ? 1 : 7) {
    for (int i = 0; i < 1200; i++)
      b[i] = rnd(), c[i] = 0;
    for (int i = 0; i < 300; i++) {
      g[i] = rnd(), h[i] = 0;
      w[i] = rnd(), p[i] = rnd(), q[i] = rnd();
      r[i] = 0, f[i] = 0;
      v[i] = i;
    }
    up(v, n), down(v, n);
    for (int i = 0; i < 72; i++)
      U(v[i]);
    NL;
    I(largest(w, n)), I(smallest(w, n)), U(largestU(p, n)), I(largestB((const i8*)b, n));
    odd(h, n);
    for (int i = 0; i < 140; i++)
      I(h[i]);
    NL;
    unsigned x = 1;
    lower(c, b, n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + c[i];
    wide(c, b + 100, n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + c[i];
    U(x);
    below(r, p, q, n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + r[i];
    U(x);
    scale(h, g, (i16)rnd(), n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + (u16)h[i];
    U(x);
    high(h, w, rnd(), n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + (u16)h[i];
    U(x);
    highU((u16*)h, p, n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + (u16)h[i];
    U(x);
    to_float(f, w, n);
    for (int i = 0; i < 80; i++)
      x = x * 31 + (unsigned)(i64)f[i];
    U(x);
    rows(c, b, 16, 13, n);
    for (int i = 0; i < 1200; i++)
      x = x * 31 + c[i];
    U(x);
    NL;
  }
  return 0;
}
