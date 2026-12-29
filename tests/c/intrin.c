// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386
// codegen: x86-64 x86-64-v3 sad vmach ops<=6
// codegen: x86-64 x86-64-v3 pick vmach ops<=6 frame<=0
// Intel's intrinsic functions of the enabled units against loops over lanes
#include "rt.h"

#ifdef __SSE2__
#include <immintrin.h>

typedef union {
  unsigned char b[32];
  signed char sb[32];
  short h[16];
  unsigned short uh[16];
  int w[8];
  unsigned uw[8];
  long long q[4];
  unsigned long long uq[4];
  float f[8];
  double d[4];
  __m128i x;
  __m128 xf;
  __m128d xd;
#ifdef __AVX__
  __m256i y;
  __m256 yf;
  __m256d yd;
#endif
} V;

static V a, b, c, r, e;
static unsigned long long seed = 88172645463325252ull;

static unsigned rnd(void) {
  seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
  return (unsigned)(seed >> 16);
}

static void fill(int floats) {
  int i;
  for (i = 0; i < 8; i++) {
    a.uw[i] = rnd(), b.uw[i] = rnd(), c.uw[i] = rnd();
    // some lanes of small and of extreme values
    if (rnd() % 4 == 0)
      a.uw[i] = 0x7fff8000, b.uw[i] = 0x8000ffff;
    if (floats)
      a.f[i] = (float)((int)(a.uw[i] & 0xffff) - 32768) / 16, b.f[i] = (float)((int)(b.uw[i] & 0xffff) - 32768) / 8;
    r.uw[i] = e.uw[i] = 0;
  }
}

static int fails;

static void same(int line, int n) {
  int i;
  for (i = 0; i < n; i++)
    if (r.b[i] != e.b[i]) {
      puti(line), fails++;
      return;
    }
}

static int sat(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// the call X into r.R, expected e.L[i] = Y in N lanes
#define T(R, X, L, N, Y)        \
  do {                          \
    int k;                      \
    for (k = 0; k < 20; k++) {  \
      int i;                    \
      fill(R##_FLOATS);         \
      r.R = X;                  \
      for (i = 0; i < (N); i++) \
        e.L[i] = Y;             \
      same(__LINE__, sizeof r.R); \
    }                           \
  } while (0)
#define x_FLOATS 0
#define y_FLOATS 0
#define xf_FLOATS 1
#define yf_FLOATS 1
#define xd_FLOATS 1
#define yd_FLOATS 1

void sad(__m128i* s, const __m128i* p, const __m128i* q) { *s = _mm_sad_epu8(_mm_loadu_si128(p), _mm_loadu_si128(q)); }

// the macro's own names are not the user's
static __m128 second(void) {
  __m128 p_ = a.xf, q_ = b.xf, r_ = c.xf, s_ = a.xf;
  _MM_TRANSPOSE4_PS(p_, q_, r_, s_);
  return q_;
}

static int signs(void) {
  int i, m = 0;
  for (i = 0; i < 16; i++)
    m |= a.b[i] >> 7 << i;
  return m;
}

static int dist(int at) {
  int i, s = 0;
  for (i = at; i < at + 8; i++)
    s += a.b[i] > b.b[i] ? a.b[i] - b.b[i] : b.b[i] - a.b[i];
  return s;
}

// no operation on what is above the operands in wider registers
__attribute__((noinline)) static __m128 over(__m128 a, __m128 b) {
  return _mm_div_ps(a, b);
}
static int raises(void) {
  static volatile float f[8] = {1, 2, 3, 4, 2, 4, 8, 16};
  __m128 x = _mm_loadu_ps((float*)f), y = _mm_loadu_ps((float*)f + 4), q;
  _MM_SET_EXCEPTION_STATE(0);
  q = over(x, y);
  q = _mm_add_ps(_mm_sqrt_ps(_mm_div_ps(q, y)), q);
  f[0] = _mm_cvtss_f32(q);
  return (_MM_GET_EXCEPTION_STATE() & _MM_EXCEPT_INVALID) != 0 || f[0] != 1;
}

static void sse2(void) {
  if (raises())
    puti(__LINE__), fails++;
  T(xf, second(), w, 4, (i == 1 ? b : i == 2 ? c : a).w[1]);
  T(x, _mm_add_epi8(a.x, b.x), b, 16, a.b[i] + b.b[i]);
  T(x, _mm_sub_epi64(a.x, b.x), uq, 2, a.uq[i] - b.uq[i]);
  T(x, _mm_adds_epi16(a.x, b.x), h, 8, sat(a.h[i] + b.h[i], -32768, 32767));
  T(x, _mm_subs_epu8(a.x, b.x), b, 16, sat(a.b[i] - b.b[i], 0, 255));
  T(x, _mm_mulhi_epi16(a.x, b.x), h, 8, a.h[i] * b.h[i] >> 16);
  T(x, _mm_mul_epu32(a.x, b.x), uq, 2, (unsigned long long)a.uw[2 * i] * b.uw[2 * i]);
  T(x, _mm_madd_epi16(a.x, b.x), uw, 4, (unsigned)(a.h[2 * i] * b.h[2 * i]) + (unsigned)(a.h[2 * i + 1] * b.h[2 * i + 1]));
  T(x, _mm_avg_epu8(a.x, b.x), b, 16, (a.b[i] + b.b[i] + 1) >> 1);
  T(x, _mm_packs_epi32(a.x, b.x), h, 8, sat((i < 4 ? a.w : b.w)[i & 3], -32768, 32767));
  T(x, _mm_packus_epi16(a.x, b.x), b, 16, sat((i < 8 ? a.h : b.h)[i & 7], 0, 255));
  T(x, _mm_unpackhi_epi16(a.x, b.x), h, 8, (i & 1 ? b.h : a.h)[4 + i / 2]);
  T(x, _mm_andnot_si128(a.x, b.x), uq, 2, ~a.uq[i] & b.uq[i]);
  T(x, _mm_cmpgt_epi8(a.x, b.x), sb, 16, a.sb[i] > b.sb[i] ? -1 : 0);
  T(x, _mm_slli_epi32(a.x, 7), uw, 4, a.uw[i] << 7);
  T(x, _mm_srai_epi16(a.x, 40), h, 8, a.h[i] >> 15);
  T(x, _mm_srl_epi64(a.x, _mm_cvtsi32_si128(13)), uq, 2, a.uq[i] >> 13);
  T(x, _mm_srli_si128(a.x, 5), b, 16, i < 11 ? a.b[i + 5] : 0);
  T(x, _mm_shuffle_epi32(a.x, _MM_SHUFFLE(0, 1, 3, 2)), w, 4, a.w["\2\3\1\0"[i]]);
  T(x, _mm_shufflehi_epi16(a.x, 0x1b), h, 8, a.h[i < 4 ? i : 11 - i]);
  T(x, _mm_insert_epi16(a.x, 77, 3), h, 8, i == 3 ? 77 : a.h[i]);
  T(x, _mm_set_epi16(7, 6, 5, 4, 3, 2, 1, b.h[0]), h, 8, i ? i : b.h[0]);
  T(x, _mm_set1_epi8(b.sb[3]), b, 16, b.b[3]);
  T(x, _mm_castps_si128(_mm_cmplt_ps(a.xf, b.xf)), w, 4, a.f[i] < b.f[i] ? -1 : 0);
  T(x, _mm_cvtsi32_si128(_mm_movemask_epi8(a.x)), w, 1, signs());
  T(x, (sad(&c.x, &a.x, &b.x), c.x), q, 2, dist(8 * i));
  T(xf, _mm_shuffle_ps(a.xf, b.xf, _MM_SHUFFLE(3, 0, 2, 1)), f, 4, (i < 2 ? a.f : b.f)["\1\2\0\3"[i]]);
  T(xf, _mm_add_ss(a.xf, b.xf), f, 4, i ? a.f[i] : a.f[i] + b.f[i]);
  T(xf, _mm_max_ps(a.xf, b.xf), f, 4, a.f[i] > b.f[i] ? a.f[i] : b.f[i]);
  T(xf, _mm_loadh_pi(a.xf, (const __m64*)&b.d[1]), f, 4, i < 2 ? a.f[i] : b.f[i]);
  T(xf, _mm_cvtepi32_ps(_mm_srai_epi32(a.x, 12)), f, 4, (float)(a.w[i] >> 12));
  T(xd, _mm_cvtps_pd(a.xf), d, 2, a.f[i]);
  T(xd, _mm_cvtsi32_sd(b.xd, a.w[1]), d, 2, i ? b.d[1] : a.w[1]);
  T(xf, _mm_castsi128_ps(_mm_cvttps_epi32(a.xf)), w, 4, (int)a.f[i]);
}

#ifdef __SSE4_2__
void pick(__m128i* p, const __m128i* q) { *p = _mm_shuffle_epi8(*p, *q); }

static void sse4(void) {
  T(x, _mm_shuffle_epi8(a.x, b.x), b, 16, b.b[i] & 128 ? 0 : a.b[b.b[i] & 15]);
  T(x, _mm_alignr_epi8(a.x, b.x, 5), b, 16, i < 11 ? b.b[i + 5] : a.b[i - 11]);
  T(x, _mm_maddubs_epi16(a.x, b.x), h, 8, sat(a.b[2 * i] * b.sb[2 * i] + a.b[2 * i + 1] * b.sb[2 * i + 1], -32768, 32767));
  T(x, _mm_mulhrs_epi16(a.x, b.x), h, 8, ((a.h[i] * b.h[i] >> 14) + 1) >> 1);
  T(x, _mm_abs_epi16(a.x), h, 8, a.h[i] < 0 ? -a.h[i] : a.h[i]);
  T(x, _mm_hadd_epi32(a.x, b.x), uw, 4, (i < 2 ? a.uw : b.uw)[2 * i & 3] + (i < 2 ? a.uw : b.uw)[(2 * i & 3) + 1]);
  T(x, _mm_blendv_epi8(a.x, b.x, c.x), b, 16, (c.b[i] & 128 ? b.b : a.b)[i]);
  T(x, _mm_blend_epi16(a.x, b.x, 0x5a), h, 8, (0x5a >> i & 1 ? b.h : a.h)[i]);
  T(x, _mm_cvtepu8_epi32(a.x), w, 4, a.b[i]);
  T(x, _mm_cvtepi16_epi64(a.x), q, 2, a.h[i]);
  T(x, _mm_max_epu32(a.x, b.x), uw, 4, a.uw[i] > b.uw[i] ? a.uw[i] : b.uw[i]);
  T(x, _mm_packus_epi32(a.x, b.x), uh, 8, (unsigned short)sat((i < 4 ? a.w : b.w)[i & 3], 0, 65535));
  T(x, _mm_cmpgt_epi64(a.x, b.x), q, 2, a.q[i] > b.q[i] ? -1 : 0);
  T(x, _mm_insert_epi32(a.x, _mm_extract_epi32(b.x, 3), 1), w, 4, i == 1 ? b.w[3] : a.w[i]);
  T(xf, _mm_floor_ps(a.xf), f, 4, __builtin_floorf(a.f[i]));
  // halves away from zero
  T(xf, _mm_round_ps(_mm_add_ps(a.xf, _mm_or_ps(_mm_and_ps(a.xf, _mm_set1_ps(-0.0f)), _mm_set1_ps(0.49999997f))), _MM_FROUND_TO_ZERO), f, 4, __builtin_roundf(a.f[i]));
  // the check values of CRC-32C and of "123456789"
  if (~_mm_crc32_u8(_mm_crc32_u32(_mm_crc32_u32(~0u, 0x34333231), 0x38373635), 0x39) != 0xe3069283)
    puti(__LINE__), fails++;
  if (_mm_testz_si128(a.x, _mm_andnot_si128(a.x, b.x)) != 1 || _mm_testc_si128(a.x, a.x) != 1)
    puti(__LINE__), fails++;
}
#endif

#ifdef __AVX2__
static int mixed(void) {
  int i, and = 0, not = 0;
  for (i = 0; i < 8; i++)
    and |= a.w[i] & b.w[i], not |= ~a.w[i] & b.w[i];
  return and < 0 && not < 0;
}

// a store of integers to floats
static float punned(void) {
  float f[4];
  f[0] = 1, f[1] = 2;
  _mm_maskstore_epi32((int*)f, _mm_set1_epi32(-1), _mm_set1_epi32(0x40a00000));
  return f[1];
}

// 32 bytes on one way, 16 with nothing above them on the other
__attribute__((noinline)) __m256 merged(const float* p, __m256 x, __m256 y, int narrow) {
  __m256 v = narrow ? _mm256_castps128_ps256(_mm_loadu_ps(p)) : x;
  return _mm256_add_ps(v, y);
}
__attribute__((noinline)) __m256 splats(const float* p, float x, float y, int narrow) {
  __m256 v = narrow ? _mm256_castps128_ps256(_mm_loadu_ps(p)) : _mm256_mul_ps(_mm256_set1_ps(x), _mm256_set1_ps(y));
  return _mm256_add_ps(v, _mm256_set1_ps(y));
}

static void avx2(void) {
  if (punned() != 5)
    puti(__LINE__), fails++;
  T(yf, merged(a.f, a.yf, b.yf, 0), f, 8, a.f[i] + b.f[i]);
  T(yf, splats(a.f, 3, 2, 0), f, 8, 8);
  T(y, _mm256_or_si256(_mm256_castsi128_si256(a.x), _mm256_set1_epi32(-1)), w, 8, -1);
  T(y, _mm256_add_epi32(_mm256_zextsi128_si256(a.x), _mm256_set1_epi32(1)), uw, 8, i < 4 ? a.uw[i] + 1 : 1);
  T(y, _mm256_andnot_si256(_mm256_zextsi128_si256(a.x), b.y), w, 8, i < 4 ? ~a.w[i] & b.w[i] : b.w[i]);
  T(y, _mm256_add_epi16(a.y, b.y), h, 16, a.h[i] + b.h[i]);
  T(y, _mm256_cmpeq_epi64(a.y, _mm256_blend_epi32(a.y, b.y, 0x30)), q, 4, i == 2 && a.q[2] != b.q[2] ? 0 : -1);
  T(y, _mm256_shuffle_epi8(a.y, b.y), b, 32, b.b[i] & 128 ? 0 : a.b[(i & 16) + (b.b[i] & 15)]);
  T(y, _mm256_srlv_epi32(a.y, _mm256_and_si256(b.y, _mm256_set1_epi32(63))), uw, 8, (b.w[i] & 63) > 31 ? 0 : a.uw[i] >> (b.w[i] & 63));
  T(y, _mm256_permutevar8x32_epi32(a.y, b.y), w, 8, a.w[b.w[i] & 7]);
  T(y, _mm256_permute4x64_epi64(a.y, 0x1b), q, 4, a.q[3 - i]);
  T(y, _mm256_permute2x128_si256(a.y, b.y, 0x31), q, 4, (i < 2 ? a.q : b.q)[2 + (i & 1)]);
  T(y, _mm256_inserti128_si256(a.y, _mm256_extracti128_si256(b.y, 1), 0), q, 4, i < 2 ? b.q[i + 2] : a.q[i]);
  T(y, _mm256_cvtepu8_epi16(a.x), h, 16, a.b[i]);
  T(y, _mm256_i32gather_epi32(a.w, _mm256_and_si256(b.y, _mm256_set1_epi32(7)), 4), w, 8, a.w[b.w[i] & 7]);
  T(y, _mm256_mask_i32gather_epi32(c.y, a.w, _mm256_and_si256(b.y, _mm256_set1_epi32(7)), b.y, 4), w, 8, b.w[i] < 0 ? a.w[b.w[i] & 7] : c.w[i]);
  T(yd, _mm256_mask_i64gather_pd(c.yd, a.d, _mm256_and_si256(b.y, _mm256_set1_epi64x(3)), b.yd, 8), q, 4, b.q[i] < 0 ? a.q[b.q[i] & 3] : c.q[i]);
  T(y, _mm256_maskload_epi32(a.w, b.y), w, 8, b.w[i] < 0 ? a.w[i] : 0);
  T(y, (r.y = c.y, _mm256_maskstore_epi32(r.w, b.y, a.y), r.y), w, 8, b.w[i] < 0 ? a.w[i] : c.w[i]);
  T(y, (_mm256_storeu2_m128i(&e.x, &r.x, a.y), _mm256_set_m128i(r.x, e.x)), q, 4, a.q[i ^ 2]);
  T(x, _mm_cvtsi32_si128(_mm256_testnzc_ps(a.yf, b.yf)), w, 1, mixed());
  T(y, _mm256_set_epi8(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, a.sb[0]), b, 32, i ? 32 - i : a.b[0]);
  T(yf, _mm256_hadd_ps(a.yf, b.yf), f, 8, (i & 2 ? b.f : a.f)[(i & 4) + (i & 1) * 2] + (i & 2 ? b.f : a.f)[(i & 4) + (i & 1) * 2 + 1]);
  T(yf, _mm256_blendv_ps(a.yf, b.yf, _mm256_castsi256_ps(c.y)), f, 8, (c.w[i] < 0 ? b.f : a.f)[i]);
  T(yf, _mm256_cmp_ps(a.yf, b.yf, _CMP_GE_OQ), w, 8, a.f[i] >= b.f[i] ? -1 : 0);
  T(yd, _mm256_cvtepi32_pd(a.x), d, 4, a.w[i]);
#ifdef __FMA__
  T(yf, _mm256_fnmadd_ps(a.yf, b.yf, _mm256_set1_ps(3)), f, 8, __builtin_fmaf(-a.f[i], b.f[i], 3));
#endif
#ifdef __BMI2__
  if (_pext_u32(0x12345678, 0xff00fff0) != 0x12567 || _pdep_u32(0x12567, 0xff00fff0) != 0x12005670)
    puti(__LINE__), fails++;
#endif
}
#endif
#endif

int main(void) {
#ifdef __SSE2__
  sse2();
#ifdef __SSE4_2__
  sse4();
#endif
#ifdef __AVX2__
  avx2();
#endif
  puti(fails);
#else
  puti(0);
#endif
  return 0;
}
