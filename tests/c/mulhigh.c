// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: arm64 - below shrn.v
// codegen: arm64 - high uzp2.v
// modes: cpu ext
// shifts down of double-width products, in lanes by their high halves: against loops of volatile
// reads, over the factors at the ends of their ranges
#include "rt.h"
typedef short i16;
typedef unsigned short u16;
typedef unsigned u32;
typedef long long i64;
typedef unsigned long long u64;
#define N 1031
#define M (sizeof(ends) / sizeof(ends[0]))
static const int ends[] = {0, 1, -1, 2, -2, 0x7fff, -0x7fff, -0x8000, 0x4000, -0x4000, 0x5a82, 181, -181};
i16 a[N], b[N], d[N];
u16 ua[N], ub[N], ud[N];
int wa[N], wb[N], wd[N];
u32 xa[N], xb[N], xd[N];
int bad;

#define LOOP(name, T, F, expr) \
  __attribute__((noinline)) static void name(T* restrict r, const F* restrict p, const F* restrict q, int n) { \
    for (int i = 0; i < n; i++) { const int j = i; (void)j; r[i] = expr; } } \
  static void check_##name(T* r, const F* p, const F* q) { \
    name(r, p, q, N); \
    for (int i = 0; i < N; i++) { const volatile F *vp = p, *vq = q; T was = r[i]; \
      { const F p[1] = {vp[i]}, q[1] = {vq[i]}; const int j = i; (void)j; T now; { const int i = 0; now = (T)(expr); } bad += was != now; } } }

LOOP(high, i16, i16, (p[i] * q[i]) >> 16)
LOOP(above, i16, i16, (p[i] * q[i]) >> 19)
LOOP(below, i16, i16, (p[i] * q[i]) >> 11)
LOOP(q15, i16, i16, (p[i] * q[i] + 0x4000) >> 15)
LOOP(q15c, i16, i16, (p[i] * 0x5a82 + 0x4000) >> 15)
LOOP(round16, i16, i16, (p[i] * q[i] + 0x8000) >> 16)
LOOP(round12, i16, i16, (p[i] * q[i] + 0x800) >> 12)
LOOP(round20, i16, i16, (p[i] * q[i] + 0x80000) >> 20)
LOOP(logical, u16, i16, (u32)(p[i] * q[i]) >> 18)
LOOP(uhigh, u16, u16, ((u32)p[i] * q[i]) >> 16)
LOOP(uabove, u16, u16, ((u32)p[i] * q[i]) >> 21)
LOOP(ubelow, u16, u16, ((u32)p[i] * q[i]) >> 9)
LOOP(uround, u16, u16, ((u32)p[i] * q[i] + 0x8000) >> 16)
LOOP(uarith, i16, u16, (int)((u32)p[i] * q[i]) >> 18)
LOOP(whigh, int, int, ((i64)p[i] * q[i]) >> 32)
LOOP(wq31, int, int, ((i64)p[i] * q[i] + 0x40000000) >> 31)
LOOP(wq16, int, int, ((i64)p[i] * q[i]) >> 16)
LOOP(xhigh, u32, u32, ((u64)p[i] * q[i]) >> 32)
LOOP(xq16, u32, u32, ((u64)p[i] * q[i]) >> 16)
LOOP(counter, i16, i16, (j * 77) >> 5)
LOOP(chigh, i16, i16, ((j - 500) * 1000) >> 16)
LOOP(cq15, i16, i16, ((j - 500) * 1000 + 0x4000) >> 15)

// more factors that wait for the shifts of their products than a unit has registers
#define EACH(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17)
#define PRODUCT(k) const int t##k = p[i + k] * q[i + k];
#define SHIFTED(k) + (t##k >> 11)
__attribute__((noinline)) static void many(i16* restrict r, const i16* restrict p, const i16* restrict q, int n) {
  for (int i = 0; i < n; i++) {
    EACH(PRODUCT)
    r[i] = EACH(SHIFTED);
  }
}
static void check_many(void) {
  const volatile i16 *p = a, *q = b;
  many(d, a, b, N - 17);
  for (int i = 0; i < N - 17; i++) {
    int s = 0;
    for (int k = 0; k < 18; k++) s += (p[i + k] * q[i + k]) >> 11;
    bad += d[i] != (i16)s;
  }
}

int main(void) {
  u32 r = 12345;
  for (int i = 0; i < N; i++) {
    r = r * 1664525 + 1013904223;
    int x = i < (int)(M * M) ? ends[i / M] : (int)(r >> 16), y = i < (int)(M * M) ? ends[i % M] : (int)(r >> 3 & 0xffff);
    a[i] = x, b[i] = y;
    ua[i] = x, ub[i] = y;
    wa[i] = x * 65537u, wb[i] = y == -0x8000 ? 0x80000000 : y * 65539u;
    xa[i] = wa[i], xb[i] = wb[i];
  }
#define RUN(f, r, p, q) bad = 0, check_##f(r, p, q), I(bad)
  RUN(high, d, a, b), RUN(above, d, a, b), RUN(below, d, a, b), RUN(q15, d, a, b), RUN(q15c, d, a, b);
  RUN(round16, d, a, b), RUN(round12, d, a, b), RUN(round20, d, a, b), RUN(logical, ud, a, b), NL;
  RUN(uhigh, ud, ua, ub), RUN(uabove, ud, ua, ub), RUN(ubelow, ud, ua, ub), RUN(uround, ud, ua, ub), RUN(uarith, d, ua, ub), NL;
  RUN(whigh, wd, wa, wb), RUN(wq31, wd, wa, wb), RUN(wq16, wd, wa, wb), RUN(xhigh, xd, xa, xb), RUN(xq16, xd, xa, xb), NL;
  RUN(counter, d, a, b), RUN(chigh, d, a, b), RUN(cq15, d, a, b), NL;
  bad = 0, check_many(), I(bad), NL;
  return 0;
}
