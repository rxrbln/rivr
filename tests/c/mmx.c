// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386
// codegen: x86-64 - blend frame<=0 ops<=30
// codegen: x86-64 - dot frame<=0 ops<=23
// MMX's intrinsic functions, in mm registers or the low halves of SSE2's, against loops over lanes
#include "rt.h"

#ifdef __MMX__
#ifdef __SSE2__
#include <tmmintrin.h>
#else
#include <mmintrin.h>
#endif

typedef union {
  signed char sb[8];
  unsigned char b[8];
  short h[4];
  unsigned short uh[4];
  int w[2];
  unsigned uw[2];
  long long q;
  unsigned long long uq;
  __m64 m;
} V;

static V a, b, r, e;
static unsigned long long seed = 88172645463325252ull;
static int fails, n;

static unsigned rnd(void) {
  seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
  return (unsigned)(seed >> 16);
}

static int sat(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// the call X, expected e.L[i] = Y in N lanes
#define T(X, L, N, Y)                                                  \
  do {                                                                 \
    int k, i;                                                          \
    for (k = 0; k < 20; k++) {                                         \
      a.uw[0] = rnd(), a.uw[1] = rnd(), b.uw[0] = rnd(), b.uw[1] = rnd(); \
      if (k & 1)                                                       \
        a.uw[0] = 0x7fff8000, b.uw[k >> 1 & 1] = 0x8000ffff;            \
      n = (int)(rnd() % 40);                                           \
      r.m = X;                                                         \
      for (i = 0; i < (N); i++)                                        \
        e.L[i] = Y;                                                    \
      if (r.q != e.q) {                                                \
        puti(__LINE__), fails++;                                       \
        break;                                                         \
      }                                                                \
    }                                                                  \
  } while (0)

__attribute__((noinline)) void blend(__m64* d, const __m64* s, int count, short alpha) {
  __m64 z = _mm_setzero_si64(), al = _mm_set1_pi16(alpha);
  int i;
  for (i = 0; i < count; i++) {
    __m64 lo = _mm_srli_pi16(_mm_mullo_pi16(_mm_unpacklo_pi8(s[i], z), al), 8);
    __m64 hi = _mm_srli_pi16(_mm_mullo_pi16(_mm_unpackhi_pi8(s[i], z), al), 8);
    d[i] = _mm_adds_pu8(d[i], _mm_packs_pu16(lo, hi));
  }
  _mm_empty();
}

__attribute__((noinline)) int dot(const __m64* x, const __m64* y, int count) {
  __m64 s = _mm_setzero_si64();
  int i;
  for (i = 0; i < count; i++)
    s = _mm_add_pi32(s, _mm_madd_pi16(x[i], y[i]));
  return _mm_cvtsi64_si32(_mm_add_pi32(s, _mm_srli_si64(s, 32)));
}

static __attribute__((noinline)) __m64 value(__m64 x, __m64 y, int k) { return k ? _mm_sub_pi16(x, y) : y; }

static void loops(void) {
  static V s[9], d[9], w[9];
  int i, k, sum = 0;
  for (i = 0; i < 9; i++)
    for (k = 0; k < 2; k++)
      s[i].uw[k] = rnd(), w[i].uw[k] = d[i].uw[k] = rnd();
  blend(&d[0].m, &s[0].m, 9, 200);
  for (i = 0; i < 72; i++)
    if (d[i / 8].b[i % 8] != sat(w[i / 8].b[i % 8] + (s[i / 8].b[i % 8] * 200 >> 8), 0, 255))
      fails++;
  for (i = 0; i < 36; i++)
    sum += (s[i / 4].h[i % 4] /= 16) * (w[i / 4].h[i % 4] /= 16);
  if (dot(&s[0].m, &w[0].m, 9) != sum)
    fails++;
}

static void mmx(void) {
  T(_mm_add_pi8(a.m, b.m), b, 8, a.b[i] + b.b[i]);
  T(_mm_add_pi16(a.m, b.m), h, 4, a.h[i] + b.h[i]);
  T(_mm_add_pi32(a.m, b.m), uw, 2, a.uw[i] + b.uw[i]);
  T(_mm_sub_pi8(a.m, b.m), b, 8, a.b[i] - b.b[i]);
  T(_mm_sub_pi16(a.m, b.m), h, 4, a.h[i] - b.h[i]);
  T(_mm_sub_pi32(a.m, b.m), uw, 2, a.uw[i] - b.uw[i]);
  T(_mm_adds_pi8(a.m, b.m), sb, 8, sat(a.sb[i] + b.sb[i], -128, 127));
  T(_mm_adds_pi16(a.m, b.m), h, 4, sat(a.h[i] + b.h[i], -32768, 32767));
  T(_mm_adds_pu8(a.m, b.m), b, 8, sat(a.b[i] + b.b[i], 0, 255));
  T(_mm_adds_pu16(a.m, b.m), uh, 4, sat(a.uh[i] + b.uh[i], 0, 65535));
  T(_mm_subs_pi8(a.m, b.m), sb, 8, sat(a.sb[i] - b.sb[i], -128, 127));
  T(_mm_subs_pi16(a.m, b.m), h, 4, sat(a.h[i] - b.h[i], -32768, 32767));
  T(_mm_subs_pu8(a.m, b.m), b, 8, sat(a.b[i] - b.b[i], 0, 255));
  T(_mm_subs_pu16(a.m, b.m), uh, 4, sat(a.uh[i] - b.uh[i], 0, 65535));
  T(_mm_madd_pi16(a.m, b.m), uw, 2, (unsigned)(a.h[2 * i] * b.h[2 * i]) + (unsigned)(a.h[2 * i + 1] * b.h[2 * i + 1]));
  T(_mm_mulhi_pi16(a.m, b.m), h, 4, a.h[i] * b.h[i] >> 16);
  T(_mm_mullo_pi16(a.m, b.m), h, 4, a.h[i] * b.h[i]);
  T(_mm_packs_pi16(a.m, b.m), sb, 8, sat((i < 4 ? a.h : b.h)[i & 3], -128, 127));
  T(_mm_packs_pi32(a.m, b.m), h, 4, sat((i < 2 ? a.w : b.w)[i & 1], -32768, 32767));
  T(_mm_packs_pu16(a.m, b.m), b, 8, sat((i < 4 ? a.h : b.h)[i & 3], 0, 255));
  T(_mm_unpacklo_pi8(a.m, b.m), b, 8, (i & 1 ? b.b : a.b)[i >> 1]);
  T(_mm_unpacklo_pi16(a.m, b.m), h, 4, (i & 1 ? b.h : a.h)[i >> 1]);
  T(_mm_unpacklo_pi32(a.m, b.m), w, 2, (i & 1 ? b.w : a.w)[0]);
  T(_mm_unpackhi_pi8(a.m, b.m), b, 8, (i & 1 ? b.b : a.b)[4 + (i >> 1)]);
  T(_mm_unpackhi_pi16(a.m, b.m), h, 4, (i & 1 ? b.h : a.h)[2 + (i >> 1)]);
  T(_mm_unpackhi_pi32(a.m, b.m), w, 2, (i & 1 ? b.w : a.w)[1]);
  T(_mm_slli_pi16(a.m, 5), h, 4, a.uh[i] << 5);
  T(_mm_slli_pi32(a.m, n), uw, 2, n > 31 ? 0 : a.uw[i] << n);
  T(_mm_slli_si64(a.m, n), uw, 2, (a.uq << n) >> 32 * i);
  T(_mm_srai_pi16(a.m, n), h, 4, a.h[i] >> (n > 15 ? 15 : n));
  T(_mm_srai_pi32(a.m, 7), w, 2, a.w[i] >> 7);
  T(_mm_srai_pi32(a.m, 300), w, 2, a.w[i] >> 31);
  T(_mm_srli_pi16(a.m, 16), h, 4, 0);
  T(_mm_srli_pi16(a.m, n), h, 4, n > 15 ? 0 : a.uh[i] >> n);
  T(_mm_srli_pi32(a.m, 9), uw, 2, a.uw[i] >> 9);
  T(_mm_srl_si64(a.m, _mm_cvtsi32_si64(n)), uw, 2, (a.uq >> n) >> 32 * i);
  T(_mm_and_si64(a.m, b.m), w, 2, a.w[i] & b.w[i]);
  T(_mm_andnot_si64(a.m, b.m), w, 2, ~a.w[i] & b.w[i]);
  T(_mm_or_si64(a.m, b.m), w, 2, a.w[i] | b.w[i]);
  T(_mm_xor_si64(a.m, a.m), w, 2, 0);
  T(_mm_cmpeq_pi8(a.m, _mm_and_si64(a.m, b.m)), sb, 8, a.b[i] & ~b.b[i] ? 0 : -1);
  T(_mm_cmpeq_pi16(a.m, a.m), w, 2, -1);
  T(_mm_cmpgt_pi16(a.m, b.m), h, 4, a.h[i] > b.h[i] ? -1 : 0);
  T(_mm_cmpgt_pi32(a.m, b.m), w, 2, a.w[i] > b.w[i] ? -1 : 0);
  T(_mm_set_pi8(1, 2, 3, 4, 5, 6, 7, a.sb[0]), sb, 8, i ? 8 - i : a.sb[0]);
  T(_mm_setr_pi16(n, a.h[1], 3, -4), h, 4, i == 0 ? n : i == 1 ? a.h[1] : i == 2 ? 3 : -4);
  T(_mm_set_pi32(n, 5), w, 2, i ? n : 5);
  T(_mm_set1_pi8(n - 20), sb, 8, n - 20);
  T(_mm_set1_pi32(n), w, 2, n);
  T(_m_paddb(_m_psllwi(a.m, 1), _m_from_int(_m_to_int(b.m))), b, 8, (a.uh[i / 2] << 1 >> 8 * (i & 1)) + (i < 4 ? b.b[i] : 0));
  T(value(a.m, b.m, n & 1), h, 4, n & 1 ? a.h[i] - b.h[i] : b.h[i]);
}

#ifdef __SSE2__
static int max(int x, int y) { return x > y ? x : y; }
static int min(int x, int y) { return x < y ? x : y; }
static int absi(int x) { return x < 0 ? -x : x; }

static void sse(void) {
  union {
    __m128 f;
    __m128d d;
    __m128i i;
    float s[4];
    double t[2];
  } x = {{1.5f, -2.5f, 40000, -7}}, y;
  int i;
  T(_mm_avg_pu8(a.m, b.m), b, 8, (a.b[i] + b.b[i] + 1) >> 1);
  T(_mm_avg_pu16(a.m, b.m), uh, 4, (a.uh[i] + b.uh[i] + 1) >> 1);
  T(_mm_max_pi16(a.m, b.m), h, 4, max(a.h[i], b.h[i]));
  T(_mm_min_pu8(a.m, b.m), b, 8, min(a.b[i], b.b[i]));
  T(_mm_mulhi_pu16(a.m, b.m), uh, 4, (unsigned)a.uh[i] * b.uh[i] >> 16);
  T(_mm_shuffle_pi16(a.m, 0x1b), h, 4, a.h[3 - i]);
  T(_mm_insert_pi16(a.m, n, 2), h, 4, i == 2 ? n : a.h[i]);
  T(_mm_cvtsi32_si64(_mm_extract_pi16(a.m, 3)), w, 2, i ? 0 : a.uh[3]);
  T(_mm_cvtsi32_si64(_mm_movemask_pi8(a.m)), w, 2, i ? 0 : (a.sb[0] < 0) | (a.sb[1] < 0) << 1 | (a.sb[2] < 0) << 2 | (a.sb[3] < 0) << 3 | (a.sb[4] < 0) << 4 | (a.sb[5] < 0) << 5 | (a.sb[6] < 0) << 6 | (a.sb[7] < 0) << 7);
  T(_mm_sad_pu8(a.m, _mm_setzero_si64()), w, 2, i ? 0 : a.b[0] + a.b[1] + a.b[2] + a.b[3] + a.b[4] + a.b[5] + a.b[6] + a.b[7]);
  T(_mm_add_si64(a.m, b.m), uw, 2, (a.uq + b.uq) >> 32 * i);
  T(_mm_mul_su32(a.m, b.m), uw, 2, ((unsigned long long)a.uw[0] * b.uw[0]) >> 32 * i);
  T(_mm_movepi64_pi64(_mm_set_epi64(a.m, b.m)), w, 2, b.w[i]);
  T(_mm_cvtps_pi32(x.f), w, 2, i ? -2 : 2);
  T(_mm_cvttps_pi32(x.f), w, 2, i ? -2 : 1);
  T(_mm_cvtps_pi16(x.f), h, 4, i == 0 ? 2 : i == 1 ? -2 : i == 2 ? 32767 : -7);
  T((_mm_storeh_pi(&r.m, _mm_loadl_pi(_mm_loadh_pi(x.f, &a.m), &b.m)), r.m), w, 2, a.w[i]);
  T((_mm_storel_epi64(&y.i, _mm_loadl_epi64((__m128i*)&a)), *(__m64*)&y), w, 2, a.w[i]);
  y.f = _mm_cvtpi16_ps(a.m);
  for (i = 0; i < 4; i++)
    fails += y.s[i] != a.h[i];
  y.f = _mm_cvtpi32_ps(x.f, _mm_set_pi32(-9, 12));
  fails += y.s[0] != 12 || y.s[1] != -9 || y.s[2] != 40000 || y.s[3] != -7;
  y.d = _mm_cvtpi32_pd(_mm_set_pi32(-9, 12));
  fails += y.t[0] != 12 || y.t[1] != -9;
}
#endif

#ifdef __SSSE3__
static void ssse3(void) {
  T(_mm_abs_pi16(a.m), h, 4, absi(a.h[i]));
  T(_mm_shuffle_pi8(a.m, b.m), b, 8, b.sb[i] < 0 ? 0 : a.b[b.b[i] & 7]);
  T(_mm_alignr_pi8(a.m, b.m, 3), b, 8, (i < 5 ? b.b : a.b)[(i + 3) & 7]);
  T(_mm_hadd_pi16(a.m, b.m), h, 4, (i < 2 ? a.h : b.h)[2 * i & 3] + (i < 2 ? a.h : b.h)[(2 * i & 3) + 1]);
  T(_mm_hsubs_pi16(a.m, b.m), h, 4, sat((i < 2 ? a.h : b.h)[2 * i & 3] - (i < 2 ? a.h : b.h)[(2 * i & 3) + 1], -32768, 32767));
  T(_mm_maddubs_pi16(a.m, b.m), h, 4, sat(a.b[2 * i] * b.sb[2 * i] + a.b[2 * i + 1] * b.sb[2 * i + 1], -32768, 32767));
  T(_mm_sign_pi16(a.m, b.m), h, 4, b.h[i] < 0 ? -a.h[i] : b.h[i] ? a.h[i] : 0);
}
#endif
#endif

int main(void) {
#ifdef __MMX__
  mmx();
  loops();
#ifdef __SSE2__
  sse();
#endif
#ifdef __SSSE3__
  ssse3();
#endif
  puti(fails);
#else
  puti(0);
#endif
  return 0;
}
