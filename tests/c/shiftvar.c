// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 +avx2 sar32 vpsravd
// codegen: x86-64 +avx2+mmx sar32 !vpsravd
// modes: cpu ext
// shifts of each lane by its own count, against loops of volatile reads
#include "rt.h"
typedef unsigned char u8;
typedef short i16;
typedef unsigned short u16;
typedef unsigned u32;
typedef long long i64;
typedef unsigned long long u64;
#define N 517
static u8 b[N], bs[N], bd[N];
static i16 h[N], hd[N];
static u16 g[N], hs[N], gd[N];
static int w[N], ws[N], wl[N], wd[N];
static u32 v[N], vd[N];
static i64 x[N], xs[N], xd[N];
static u64 y[N], yd[N];
static int bad;

#define LOOP(name, T, F, C, expr) \
  __attribute__((noinline)) static void name(T* restrict r, const F* restrict p, const C* restrict s, int n) { \
    for (int i = 0; i < n; i++) r[i] = expr; } \
  static void check_##name(T* r, const F* p, const C* s) { \
    name(r, p, s, N); \
    for (int i = 0; i < N; i++) { const volatile F* vp = p; const volatile C* vs = s; T was = r[i]; \
      { const F p[1] = {vp[i]}; const C s[1] = {vs[i]}; T now; { const int i = 0; now = (T)(expr); } bad += was != now; } } }

LOOP(shl8, u8, u8, u8, p[i] << (s[i] & 7))
LOOP(shr8, u8, u8, u8, p[i] >> (s[i] & 7))
LOOP(shl16, i16, i16, u16, p[i] << (s[i] & 15))
LOOP(shr16, u16, u16, u16, p[i] >> (s[i] & 15))
LOOP(sar16, i16, i16, u16, p[i] >> (s[i] & 15))
LOOP(shl32, int, int, int, (int)((u32)p[i] << (s[i] & 31)))
LOOP(shr32, u32, u32, int, p[i] >> (s[i] & 31))
LOOP(sar32, int, int, int, p[i] >> (s[i] & 31))
LOOP(rot32, u32, u32, int, p[i] << (s[i] & 31) | p[i] >> (-s[i] & 31))
LOOP(bare, u32, u32, int, p[i] << s[i])  // counts below 32: C's others are undefined
LOOP(baresar, int, int, int, p[i] >> s[i])
LOOP(one, u32, u32, int, 1u << s[i] ^ p[i])
LOOP(wide, i64, int, int, (i64)p[i] << s[i])
LOOP(shl64, i64, i64, i64, (i64)((u64)p[i] << (s[i] & 63)))
LOOP(shr64, u64, u64, i64, p[i] >> (s[i] & 63))
LOOP(sar64, i64, i64, i64, p[i] >> (s[i] & 63))

// one word: a count of 32 bits and one of 64, the same operands
__attribute__((noinline)) static u64 both(u32 a, int s, int k) { return k ? (u64)1 << s : (u64)(1u << s) + a; }

int main(void) {
  u32 r = 99;
  for (int i = 0; i < N; i++) {
    r = r * 1664525 + 1013904223;
    b[i] = r >> 24, h[i] = r >> 16, g[i] = r >> 15, w[i] = r, v[i] = ~r;
    y[i] = (u64)r << 32 ^ r * 77, x[i] = y[i] * 3;
    bs[i] = i, hs[i] = i * 3, ws[i] = i & 31, wl[i] = i * 5, xs[i] = i;
  }
#define RUN(f, r, p, s) bad = 0, check_##f(r, p, s), I(bad)
  RUN(shl8, bd, b, bs), RUN(shr8, bd, b, bs), RUN(shl16, hd, h, hs), RUN(shr16, gd, g, hs), RUN(sar16, hd, h, hs), NL;
  RUN(shl32, wd, w, wl), RUN(shr32, vd, v, wl), RUN(sar32, wd, w, wl), RUN(rot32, vd, v, wl), RUN(bare, vd, v, ws), RUN(baresar, wd, w, ws);
  RUN(one, vd, v, ws), RUN(wide, xd, w, ws), NL;
  RUN(shl64, xd, x, xs), RUN(shr64, yd, y, xs), RUN(sar64, xd, x, xs), U(both(3, 40, 1)), U(both(3, 4, 0)), NL;
  return 0;
}
