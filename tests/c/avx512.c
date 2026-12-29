// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32
// modes: cpu ext
// AVX-512's intrinsic functions, one or more of each kind of encoding, against loops over lanes (on a CPU with them)
#include "rt.h"

#ifdef __AVX512BW__
#include <immintrin.h>

typedef union {
  signed char sb[64];
  unsigned char b[64];
  short h[32];
  unsigned short uh[32];
  int w[16];
  unsigned uw[16];
  long long q[8];
  unsigned long long uq[8];
  float f[16];
  double d[8];
  __m512i m;
  __m512 ps;
  __m512d pd;
  __m256i y;
  __m256 yps;
  __m128i x;
  __m128 xps;
  __m128d xpd;
} V;

static V a, b, c, r, e, mem;
static unsigned long long k, l, seed = 88172645463325252ull;
static int fails;

static unsigned long long rnd(void) {
  seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
  return seed;
}

static void ints(void) {
  int i;
  for (i = 0; i < 8; i++)
    a.uq[i] = rnd(), b.uq[i] = rnd() >> (i & 1 ? 40 : 0), c.uq[i] = rnd();
  k = rnd(), l = rnd();
}

static void floats(void) {
  int i;
  for (i = 0; i < 16; i++)
    a.f[i] = (float)(int)(rnd() % 20001 - 10000) / 16, b.f[i] = (float)(int)(rnd() % 2001 - 1000) / 4, c.f[i] = (float)(int)(rnd() % 99);
  k = rnd();
}

static void doubles(void) {
  int i;
  for (i = 0; i < 8; i++)
    a.d[i] = (double)(int)(rnd() % 20001 - 10000) / 16, b.d[i] = (double)(int)(rnd() % 2001 + 1) / 4, c.d[i] = (double)(int)(rnd() % 99);
  k = rnd();
}

static int same(const V* x, const V* y, int n) {
  int i;
  for (i = 0; i < n; i++)
    if (x->b[i] != y->b[i])
      return 0;
  return 1;
}

#define BAD puti(__LINE__), fails++
#define BIT(m, i) ((m) >> (i) & 1)

// inputs of kind K, the call X into member M, expected e.L[i] = Y in N lanes
#define T(K, M, X, L, N, Y)            \
  do {                                 \
    int t, i;                          \
    for (t = 0; t < 8; t++) {          \
      K();                             \
      r.M = X;                         \
      for (i = 0; i < (N); i++)        \
        e.L[i] = Y;                    \
      if (!same(&r, &e, sizeof r.M)) { \
        BAD;                           \
        break;                         \
      }                                \
    }                                  \
  } while (0)
// a mask of N bits, bit i expected to be Y
#define TK(K, X, N, Y)                       \
  do {                                       \
    int t, i;                                \
    for (t = 0; t < 8; t++) {                \
      unsigned long long g, w = 0;           \
      K();                                   \
      g = X;                                 \
      for (i = 0; i < (N); i++)              \
        w |= (unsigned long long)!!(Y) << i; \
      if (g != w) {                          \
        BAD;                                 \
        break;                               \
      }                                      \
    }                                        \
  } while (0)
// a value X of N lanes folded by Y from s = I
#define TR(K, X, S, I, N, Y)    \
  do {                          \
    int t, i;                   \
    for (t = 0; t < 8; t++) {   \
      S s = I;                  \
      K();                      \
      for (i = 0; i < (N); i++) \
        s = (S)(Y);             \
      if ((X) != s) {           \
        BAD;                    \
        break;                  \
      }                         \
    }                           \
  } while (0)
#define MAX(x, y) ((x) > (y) ? (x) : (y))
#define MIN(x, y) ((x) < (y) ? (x) : (y))
#define SAT(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) \
                                                       : (v))

static unsigned pick(unsigned imm, unsigned x, unsigned y, unsigned z) {
  unsigned v = 0, i;
  for (i = 0; i < 32; i++)
    v |= (imm >> (BIT(x, i) << 2 | BIT(y, i) << 1 | BIT(z, i)) & 1) << i;
  return v;
}

static void lanes(void) {
  volatile unsigned count = 3;
  const unsigned n = count;
  T(ints, m, _mm512_mullo_epi64(a.m, b.m), uq, 8, a.uq[i] * b.uq[i]);
  T(ints, m, _mm512_mask_add_epi32(c.m, k, a.m, b.m), uw, 16, BIT(k, i) ? a.uw[i] + b.uw[i] : c.uw[i]);
  T(ints, y, _mm256_maskz_sub_epi16(k, a.y, b.y), h, 16, BIT(k, i) ? a.h[i] - b.h[i] : 0);
  T(ints, x, _mm_mask_max_epu8(c.x, k, a.x, b.x), b, 16, BIT(k, i) ? MAX(a.b[i], b.b[i]) : c.b[i]);
  T(ints, m, _mm512_mask_blend_epi8(k, a.m, b.m), b, 64, BIT(k, i) ? b.b[i] : a.b[i]);
  T(ints, m, _mm512_abs_epi64(a.m), uq, 8, a.q[i] < 0 ? -a.uq[i] : a.uq[i]);
  T(ints, m, _mm512_srai_epi64(a.m, 13), q, 8, a.q[i] >> 13);
  T(ints, m, _mm512_mask_slli_epi32(c.m, k, a.m, 5), uw, 16, BIT(k, i) ? a.uw[i] << 5 : c.uw[i]);
  T(ints, m, _mm512_mask_srli_epi16(c.m, k, a.m, n), uh, 32, BIT(k, i) ? a.uh[i] >> n : c.uh[i]);
  T(ints, y, _mm256_maskz_srai_epi64(k, a.y, 40), q, 4, BIT(k, i) ? a.q[i] >> 40 : 0);
  T(ints, m, _mm512_maskz_rol_epi32(k, a.m, 7), uw, 16, BIT(k, i) ? a.uw[i] << 7 | a.uw[i] >> 25 : 0);
  T(ints, m, _mm512_sllv_epi16(a.m, _mm512_and_si512(b.m, _mm512_set1_epi16(15))), uh, 32, a.uh[i] << (b.uh[i] & 15));
  T(ints, m, _mm512_ternarylogic_epi32(a.m, b.m, c.m, 0xca), uw, 16, pick(0xca, a.uw[i], b.uw[i], c.uw[i]));
  T(ints, m, _mm512_mask_ternarylogic_epi32(a.m, k, b.m, c.m, 0x96), uw, 16,
    BIT(k, i) ? pick(0x96, a.uw[i], b.uw[i], c.uw[i]) : a.uw[i]);
  T(ints, m, _mm512_alignr_epi32(a.m, b.m, 5), uw, 16, i < 11 ? b.uw[i + 5] : a.uw[i - 11]);
  T(ints, m, _mm512_shuffle_i64x2(a.m, b.m, 0x4e), uq, 8, i < 4 ? a.uq[(i + 4) & 7] : b.uq[i - 4]);
  T(ints, m, _mm512_permutexvar_epi16(a.m, b.m), uh, 32, b.uh[a.uh[i] & 31]);
  T(ints, m, _mm512_permutex2var_epi32(a.m, c.m, b.m), uw, 16, c.uw[i] & 16 ? b.uw[c.uw[i] & 15] : a.uw[c.uw[i] & 15]);
  T(ints, m, _mm512_mask2_permutex2var_epi32(a.m, c.m, k, b.m), uw, 16,
    !BIT(k, i) ? c.uw[i] : c.uw[i] & 16 ? b.uw[c.uw[i] & 15]
                                        : a.uw[c.uw[i] & 15]);
  T(ints, m, _mm512_lzcnt_epi32(b.m), w, 16, b.uw[i] ? __builtin_clz(b.uw[i]) : 32);
  T(ints, m, _mm512_maskz_set1_epi16(k, (short)a.h[0]), h, 32, BIT(k, i) ? a.h[0] : 0);
  T(ints, m, _mm512_movm_epi8(k), sb, 64, -(int)BIT(k, i));
  T(ints, m, _mm512_set4_epi32(a.w[3], a.w[2], a.w[1], a.w[0]), w, 16, a.w[i & 3]);
  T(ints, m, _mm512_setr4_epi64(a.q[0], a.q[1], a.q[2], a.q[3]), q, 8, a.q[i & 3]);
  T(ints, m, _mm512_andnot_si512(a.m, b.m), uq, 8, ~a.uq[i] & b.uq[i]);
  T(ints, x, _mm512_cvtsepi32_epi8(b.m), sb, 16, SAT(b.w[i], -128, 127));
  T(ints, y, _mm512_mask_cvtusepi16_epi8(c.y, k, a.m), b, 32, BIT(k, i) ? MIN(a.uh[i], 255) : c.b[i]);
  T(ints, m, _mm512_maskz_cvtepi8_epi32(k, a.x), w, 16, BIT(k, i) ? a.sb[i] : 0);
  T(ints, m, _mm512_dpbusd_epi32(c.m, a.m, b.m), uw, 16,
    c.uw[i] + a.b[4 * i] * b.sb[4 * i] + a.b[4 * i + 1] * b.sb[4 * i + 1] + a.b[4 * i + 2] * b.sb[4 * i + 2] +
        a.b[4 * i + 3] * b.sb[4 * i + 3]);
  T(floats, ps, _mm512_mask_fmadd_ps(a.ps, k, b.ps, c.ps), f, 16, BIT(k, i) ? a.f[i] * b.f[i] + c.f[i] : a.f[i]);
  T(floats, ps, _mm512_mask3_fmsub_ps(a.ps, b.ps, c.ps, k), f, 16, BIT(k, i) ? a.f[i] * b.f[i] - c.f[i] : c.f[i]);
  T(floats, m, _mm512_cvt_roundps_epi32(a.ps, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC), w, 16,
    (int)a.f[i] - (a.f[i] < (float)(int)a.f[i]));
  T(floats, ps, _mm512_floor_ps(a.ps), f, 16, (float)((int)a.f[i] - (a.f[i] < (float)(int)a.f[i])));
  T(floats, ps, _mm512_mask_ceil_ps(b.ps, k, a.ps), f, 16,
    BIT(k, i) ? (float)((int)a.f[i] + (a.f[i] > (float)(int)a.f[i])) : b.f[i]);
  T(floats, xps, _mm_mask_sub_ss(c.xps, k, a.xps, b.xps), f, 4, i ? a.f[i] : BIT(k, 0) ? a.f[0] - b.f[0]
                                                                                       : c.f[0]);
  T(doubles, pd, _mm512_div_round_pd(a.pd, _mm512_set1_pd(0.25), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC), d, 8, a.d[i] * 4);
  T(doubles, pd, _mm512_scalef_pd(a.pd, _mm512_set1_pd(3)), d, 8, a.d[i] * 8);
  T(doubles, pd, _mm512_mask_add_pd(c.pd, k, _mm512_set4_pd(4, 3, 2, 1), b.pd), d, 8, BIT(k, i) ? (i & 3) + 1 + b.d[i] : c.d[i]);
}

// the directed roundings of a sum that no double holds
static void roundings(void) {
  __m512d x = _mm512_set1_pd(1), y = _mm512_set1_pd(0x1p-60);
  r.pd = _mm512_add_round_pd(x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC);
  if (r.d[0] != 1 + 0x1p-52 || r.d[7] != r.d[0])
    BAD;
  r.pd = _mm512_sub_round_pd(x, y, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
  if (r.d[0] != 1 - 0x1p-53 || r.d[7] != r.d[0])
    BAD;
  r.xpd = _mm_add_round_sd(_mm_set1_pd(1), _mm_set1_pd(0x1p-60), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
  if (r.d[0] != 1)
    BAD;
  if (_mm512_cmp_round_pd_mask(x, y, _CMP_GT_OS, _MM_FROUND_NO_EXC) != 255)
    BAD;
}

static float nan(float x, int i) { return i % 3 ? x : __builtin_nanf(""); }

static void masks(void) {
  V n;
  int i;
  unsigned char cy;
  for (i = 0; i < 16; i++)
    n.f[i] = nan((float)(i & 3), i);
  TK(ints, _mm512_cmplt_epi8_mask(a.m, b.m), 64, a.sb[i] < b.sb[i]);
  TK(ints, _mm512_mask_cmpge_epu32_mask(k, a.m, b.m), 16, BIT(k, i) && a.uw[i] >= b.uw[i]);
  TK(ints, _mm256_mask_cmp_epi64_mask(k, a.y, b.y, _MM_CMPINT_NE), 4, BIT(k, i) && a.q[i] != b.q[i]);
  TK(ints, _mm512_test_epi16_mask(a.m, b.m), 32, a.h[i] & b.h[i]);
  TK(ints, _mm512_movepi32_mask(a.m), 16, a.w[i] < 0);
#define TC(O, Y)                                                       \
  TK(floats, _mm512_cmp##O##_ps_mask(_mm512_set1_ps(2), n.ps), 16, Y); \
  TK(floats, _mm512_mask_cmp##O##_ps_mask(k, _mm512_set1_ps(2), n.ps), 16, BIT(k, i) && (Y))
  TC(eq, 2 == n.f[i]);
  TC(neq, 2 != n.f[i]);
  TC(lt, 2 < n.f[i]);
  TC(le, 2 <= n.f[i]);
  TC(nlt, !(2 < n.f[i]));
  TC(nle, !(2 <= n.f[i]));
  TC(ord, n.f[i] == n.f[i]);
  TC(unord, n.f[i] != n.f[i]);
  TK(ints, _knot_mask16(k), 16, !BIT(k, i));
  TK(ints, _mm512_kandn(k, l), 16, !BIT(k, i) && BIT(l, i));
  TK(ints, _kxnor_mask64(k, l), 64, BIT(k, i) == BIT(l, i));
  TK(ints, _kshiftri_mask32(k, 5), 32, i < 27 && BIT(k, i + 5));
  TK(ints, _kadd_mask8(k, l), 8, BIT(k + l, i));
  TK(ints, _kunpackb_mask16(k, l), 16, i < 8 ? BIT(l, i) : BIT(k, i - 8));
  TK(ints, _kunpackw_mask32(k, l), 32, i < 16 ? BIT(l, i) : BIT(k, i - 16));
  TK(ints, _kunpackd_mask64(k, l), 64, i < 32 ? BIT(l, i) : BIT(k, i - 32));
  if (!_kortestz_mask8_u8(0x100, 0) || _kortestz_mask16_u8(0x100, 0) || !_kortestc_mask8_u8(0xf0, 0x0f) || _kortestc_mask16_u8(0xf0, 0x0f))
    BAD;
  if (_kortest_mask32_u8(0xffff0000, 0xffff, &cy) || cy != 1 || !_ktestz_mask16_u8(0xf0, 0x0f) || _ktestc_mask16_u8(0xf0, 0x0f))
    BAD;
  if (_ktest_mask64_u8(~0ull, 5, &cy) || cy != 1 || _mm512_kortestz(0, 1) || !_mm512_kortestc(0xff00, 0xff))
    BAD;
}

static void memory(void) {
  int i;
  T(ints, m, _mm512_mask_loadu_epi8(c.m, k, a.b), b, 64, BIT(k, i) ? a.b[i] : c.b[i]);
  T(ints, y, _mm256_maskz_load_epi32(k, a.w), w, 8, BIT(k, i) ? a.w[i] : 0);
  T(ints, m, (mem = c, _mm512_mask_storeu_epi16(mem.h, k, a.m), mem.m), h, 32, BIT(k, i) ? a.h[i] : c.h[i]);
  T(ints, m, (_mm512_store_si512(&mem, a.m), _mm512_loadu_si512(&mem)), q, 8, a.q[i]);
  T(ints, m, (mem = c, _mm512_mask_cvtepi32_storeu_epi8(mem.b, k, a.m), mem.m), b, 64, i < 16 && BIT(k, i) ? a.b[4 * i] : c.b[i]);
  T(ints, m, _mm512_i32gather_epi32(_mm512_and_si512(b.m, _mm512_set1_epi32(15)), a.w, 4), w, 16, a.w[b.w[i] & 15]);
  T(ints, m, _mm512_mask_i64gather_epi64(c.m, k, _mm512_and_si512(b.m, _mm512_set1_epi64(7)), a.q, 8), q, 8,
    BIT(k, i) ? a.q[b.q[i] & 7] : c.q[i]);
  T(ints, m, (mem = c, _mm512_mask_i32scatter_epi32(mem.w, k, _mm512_sub_epi32(_mm512_set1_epi32(15), _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)), a.m, 4), mem.m), w, 16,
    BIT(k, 15 - i) ? a.w[15 - i] : c.w[i]);
  // compressed to the front, and expanded again
  for (i = 0; i < 8; i++) {
    int j, n = 0;
    ints();
    e = c;
    for (j = 0; j < 16; j++)
      if (BIT(k, j))
        e.w[n++] = a.w[j];
    mem = c;
    _mm512_mask_compressstoreu_epi32(mem.w, k, a.m);
    r.m = _mm512_mask_compress_epi32(c.m, k, a.m);
    if (!same(&mem, &e, 64) || !same(&r, &e, n * 4))
      BAD;
    r.m = _mm512_mask_expand_epi32(a.m, k, e.m);
    b.m = _mm512_maskz_expandloadu_epi32(k, e.w);
    for (j = 0; j < 16; j++)
      if (r.w[j] != a.w[j] || b.w[j] != (BIT(k, j) ? a.w[j] : 0)) {
        BAD;
        break;
      }
  }
}

#define TI(P, N, E, S, L, M)                                                      \
  TR(ints, P##_reduce_add_##E(a.M), S, 0, N, s + a.L[i]);                         \
  TR(ints, P##_mask_reduce_add_##E(k, a.M), S, 0, N, BIT(k, i) ? s + a.L[i] : s); \
  TR(ints, P##_reduce_mul_##E(a.M), S, 1, N, (unsigned long long)s* a.L[i]);      \
  TR(ints, P##_reduce_and_##E(a.M), S, -1, N, s& a.L[i]);                         \
  TR(ints, P##_mask_reduce_or_##E(k, a.M), S, 0, N, BIT(k, i) ? s | a.L[i] : s)
#define TM(P, N, E, S, L, M, LO, HI)                           \
  TR(ints, P##_reduce_max_##E(a.M), S, LO, N, MAX(s, a.L[i])); \
  TR(ints, P##_mask_reduce_min_##E(k, a.M), S, HI, N, BIT(k, i) ? MIN(s, a.L[i]) : s)

static void reductions(void) {
  TI(_mm512, 16, epi32, int, uw, m);
  TI(_mm512, 8, epi64, long long, uq, m);
  TI(_mm256, 32, epi8, signed char, sb, y);
  TI(_mm256, 16, epi16, short, h, y);
  TI(_mm, 16, epi8, signed char, sb, x);
  TI(_mm, 8, epi16, short, h, x);
  TM(_mm512, 16, epi32, int, w, m, -0x7fffffff - 1, 0x7fffffff);
  TM(_mm512, 8, epu64, unsigned long long, uq, m, 0, -1);
  TM(_mm256, 32, epu8, unsigned char, b, y, 0, 255);
  TM(_mm256, 16, epi16, short, h, y, -32768, 32767);
  TM(_mm, 16, epi8, signed char, sb, x, -128, 127);
  TM(_mm, 8, epu16, unsigned short, uh, x, 0, 65535);
  TR(floats, _mm512_reduce_add_ps(a.ps), float, 0, 16, s + a.f[i]);
  TR(floats, _mm512_mask_reduce_max_ps(k | 1, a.ps), float, a.f[0], 16, i&& BIT(k, i) ? MAX(s, a.f[i]) : i ? s
                                                                                                           : a.f[0]);
  TR(doubles, _mm512_reduce_min_pd(a.pd), double, 1e9, 8, MIN(s, a.d[i]));
}

static unsigned cpuid(unsigned leaf, int reg) {
  unsigned r[4];
  __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "0"(leaf), "2"(0));
  return r[reg];
}
#endif

int main(void) {
#ifdef __AVX512BW__
  // F, DQ, CD, BW, VL and VNNI
  if (cpuid(0, 0) >= 7 && (cpuid(7, 1) & 0xd0030000) == 0xd0030000 && cpuid(7, 2) >> 11 & 1) {
    lanes();
    roundings();
    masks();
    memory();
    reductions();
  }
  puti(fails);
#else
  puti(0);
#endif
  return 0;
}
