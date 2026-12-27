// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: i386 i686+sse2 bgra pslld
// codegen: rv64 c906 every2 vsetvli
// modes: cpu ext
// structures whose fields are copied to other places, taken apart and put together
#include "rt.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;

#define N 131

static u8 b0[4 * N + 8], b1[4 * N + 8];
static u16 h0[4 * N + 8], h1[4 * N + 8];
static u32 w0[4 * N + 8], w1[4 * N + 8];
static float f0[4 * N + 8], f1[4 * N + 8], f2[4 * N + 8];
static double d0[4 * N + 8], d1[4 * N + 8];

#define COPY2(name, T, a, b)                                      \
  __attribute__((noinline)) void name(T* restrict d, const T* restrict s, int n) { \
    for (int i = 0; i < n; i++) {                                 \
      d[2 * i] = a;                                               \
      d[2 * i + 1] = b;                                           \
    }                                                             \
  }
#define COPY4(name, T, a, b, c, e)                                \
  __attribute__((noinline)) void name(T* restrict d, const T* restrict s, int n) { \
    for (int i = 0; i < n; i++) {                                 \
      d[4 * i] = a;                                               \
      d[4 * i + 1] = b;                                           \
      d[4 * i + 2] = c;                                           \
      d[4 * i + 3] = e;                                           \
    }                                                             \
  }

COPY4(bgra, u8, s[4 * i + 2], s[4 * i + 1], s[4 * i], s[4 * i + 3])
COPY4(opaque, u8, s[4 * i + 2], s[4 * i + 1], s[4 * i], 255)
COPY4(gray, u8, s[4 * i + 1], s[4 * i + 1], s[4 * i + 1], 7)
COPY4(rot8, u8, s[4 * i + 3], s[4 * i], s[4 * i + 1], s[4 * i + 2])
COPY4(rgbx, u8, s[3 * i], s[3 * i + 1], s[3 * i + 2], 255)
COPY4(some, u8, s[4 * i + 2], s[4 * i + 1] + 1, s[4 * i], s[4 * i + 3] ^ 85)
COPY4(dim, u8, s[4 * i] * 3 >> 2, s[4 * i + 1] * 5 >> 3, s[4 * i + 2] * 7 >> 4, s[4 * i + 3])
COPY2(swap8, u8, s[2 * i + 1], s[2 * i])
COPY2(wide8, u8, s[i], s[i] ^ 1)
COPY2(swap16, u16, s[2 * i + 1], s[2 * i])
COPY4(rev16, u16, s[4 * i + 3], s[4 * i + 2], s[4 * i + 1], s[4 * i])
COPY4(mix16, u16, s[4 * i + 3] + 1, s[4 * i + 2], s[4 * i + 1] - 9, 3)
COPY2(swap32, u32, s[2 * i + 1], s[2 * i])
COPY2(join32, u32, s[i], s[i] + 1)
COPY4(rev32, u32, s[4 * i + 3], s[4 * i + 2], s[4 * i + 1], s[4 * i])
COPY2(swapf, float, s[2 * i + 1], s[2 * i])
COPY4(fieldf, float, s[4 * i + 1] * 2, s[4 * i] + s[4 * i + 3], s[4 * i + 2], 1.0f)
COPY2(swapd, double, s[2 * i + 1] + 1, s[2 * i] * 2)

__attribute__((noinline)) void even(float* restrict d, const float* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[2 * i];
}
__attribute__((noinline)) void odd(u32* restrict d, const u32* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[2 * i + 1];
}
__attribute__((noinline)) void third(float* restrict d, const float* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[4 * i + 2] - s[4 * i];
}
__attribute__((noinline)) void luma(u8* restrict d, const u8* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (s[4 * i] * 77 + s[4 * i + 1] * 150 + s[4 * i + 2] * 29) >> 8;
}
__attribute__((noinline)) void evend(double* restrict d, const double* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[2 * i] + s[2 * i + 1];
}
__attribute__((noinline)) u32 every2(const u8* s, int n) {
  u8 r = 0;
  for (int i = 0; i < n; i++)
    r += s[2 * i];
  return r;
}
__attribute__((noinline)) void cmul(float* restrict d, const float* restrict a, const float* restrict b, int n) {
  for (int i = 0; i < n; i++) {
    d[2 * i] = a[2 * i] * b[2 * i] - a[2 * i + 1] * b[2 * i + 1];
    d[2 * i + 1] = a[2 * i] * b[2 * i + 1] + a[2 * i + 1] * b[2 * i];
  }
}
// in place: the later copy reads what the earlier one wrote
__attribute__((noinline)) void inplace(u8* d, u8* s, int n) {
  for (int i = 0; i < n; i++) {
    d[4 * i] = s[4 * i + 2];
    d[4 * i + 1] = s[4 * i + 1];
    d[4 * i + 2] = s[4 * i];
    d[4 * i + 3] = s[4 * i + 3];
  }
}
__attribute__((noinline)) void exchange(u8* p, int n) {
  for (int i = 0; i < n; i++) {
    u8 t = p[4 * i];
    p[4 * i] = p[4 * i + 2];
    p[4 * i + 2] = t;
    p[4 * i + 1] = p[4 * i + 1];
    p[4 * i + 3] = p[4 * i + 3];
  }
}

static u32 sum(const void* p, int n) {
  const u8* b = p;
  u32 h = 2166136261u;
  for (int i = 0; i < n; i++)
    h = (h ^ b[i]) * 16777619u;
  return h;
}
static u32 sumw(const u32* p, int n) {
  u32 h = 1;
  for (int i = 0; i < n; i++)
    h = h * 31 + p[i];
  return h;
}
static u32 sumh(const u16* p, int n) {
  u32 h = 1;
  for (int i = 0; i < n; i++)
    h = h * 31 + p[i];
  return h;
}
static u32 sumf(const float* p, int n) {
  u32 h = 1;
  for (int i = 0; i < n; i++)
    h = h * 31 + (u32)(int)(p[i] * 4);
  return h;
}
static u32 sumd(const double* p, int n) {
  u32 h = 1;
  for (int i = 0; i < n; i++)
    h = h * 31 + (u32)(int)(p[i] * 4);
  return h;
}

#define RUN(f, d, s, hash)               \
  for (int n = N; n > 100; n -= 30) {    \
    for (int i = 0; i < 4 * N + 8; i++)  \
      d[i] = 0;                          \
    f(d + 1, s + 1, n);                  \
    U(hash(d, 4 * N + 8));               \
  }                                      \
  NL;

int main(void) {
  for (int i = 0; i < 4 * N + 8; i++) {
    b0[i] = i * 37 + (i >> 5);
    h0[i] = i * 2459 + 11;
    w0[i] = i * 2654435761u;
    f0[i] = f2[i] = (i * 29 % 1021) - 300;
    d0[i] = (i * 31 % 1021) - 300;
  }
  RUN(bgra, b1, b0, sum)
  RUN(opaque, b1, b0, sum)
  RUN(gray, b1, b0, sum)
  RUN(rot8, b1, b0, sum)
  RUN(rgbx, b1, b0, sum)
  RUN(some, b1, b0, sum)
  RUN(dim, b1, b0, sum)
  RUN(swap8, b1, b0, sum)
  RUN(wide8, b1, b0, sum)
  RUN(luma, b1, b0, sum)
  RUN(swap16, h1, h0, sumh)
  RUN(rev16, h1, h0, sumh)
  RUN(mix16, h1, h0, sumh)
  RUN(swap32, w1, w0, sumw)
  RUN(join32, w1, w0, sumw)
  RUN(rev32, w1, w0, sumw)
  RUN(odd, w1, w0, sumw)
  RUN(swapf, f1, f0, sumf)
  RUN(fieldf, f1, f0, sumf)
  RUN(even, f1, f0, sumf)
  RUN(third, f1, f0, sumf)
  RUN(swapd, d1, d0, sumd)
  RUN(evend, d1, d0, sumd)
  U(every2(b0, 2 * N)), U(every2(b0 + 1, N));
  cmul(f1, f0, f2, N);
  U(sumf(f1, 4 * N + 8));
  inplace(b0, b0, N);
  U(sum(b0, sizeof b0));
  inplace(b0 + 4, b0, N);
  U(sum(b0, sizeof b0));
  exchange(b0, N);
  U(sum(b0, sizeof b0));
  NL;
  return 0;
}
