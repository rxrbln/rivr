/* rivr - Intel's intrinsic functions: SSE4.1 and SSE4.2 (but its string comparisons)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_SMMINTRIN_H
#define _RIVR_SMMINTRIN_H
#include <tmmintrin.h>
#define _MM_FROUND_TO_NEAREST_INT 0
#define _MM_FROUND_TO_NEG_INF 1
#define _MM_FROUND_TO_POS_INF 2
#define _MM_FROUND_TO_ZERO 3
#define _MM_FROUND_CUR_DIRECTION 4
#define _MM_FROUND_RAISE_EXC 0
#define _MM_FROUND_NO_EXC 8
#define _MM_FROUND_NINT 0
#define _MM_FROUND_FLOOR 1
#define _MM_FROUND_CEIL 2
#define _MM_FROUND_TRUNC 3
#define _MM_FROUND_RINT 4
#define _MM_FROUND_NEARBYINT 12
#define _mm_round_ps(a, i) __RV_X(__m128, 0xd08 | __RV_1 | __RV_I(i), (__m128)(a))
#define _mm_round_pd(a, i) __RV_X(__m128d, 0xd09 | __RV_1 | __RV_I(i), (__m128d)(a))
#define _mm_round_ss(a, b, i) __RV_X(__m128, 0xd0a | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_round_sd(a, b, i) __RV_X(__m128d, 0xd0b | __RV_I(i), (__m128d)(a), (__m128d)(b))
#define _mm_floor_ps(a) _mm_round_ps(a, 1)
#define _mm_floor_pd(a) _mm_round_pd(a, 1)
#define _mm_floor_ss(a, b) _mm_round_ss(a, b, 1)
#define _mm_floor_sd(a, b) _mm_round_sd(a, b, 1)
#define _mm_ceil_ps(a) _mm_round_ps(a, 2)
#define _mm_ceil_pd(a) _mm_round_pd(a, 2)
#define _mm_ceil_ss(a, b) _mm_round_ss(a, b, 2)
#define _mm_ceil_sd(a, b) _mm_round_sd(a, b, 2)
#define _mm_blend_ps(a, b, i) __RV_X(__m128, 0xd0c | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_blend_pd(a, b, i) __RV_X(__m128d, 0xd0d | __RV_I(i), (__m128d)(a), (__m128d)(b))
#define _mm_blend_epi16(a, b, i) __RV_X(__m128i, 0xd0e | __RV_I(i), (__m128i)(a), (__m128i)(b))
/* the lanes of b where those of m are negative */
#define __RV_BLENDV(N, M, S, B)                                                \
  __RV_F M N(M a, M b, M m) {                                                  \
    B s_ = (B)((S)m < 0);                                                      \
    return (M)(((B)b & s_) | ((B)a & ~s_));                                    \
  }
__RV_BLENDV(_mm_blendv_epi8, __m128i, __v16qs, __v16qu)
__RV_F __m128 _mm_blendv_ps(__m128 a, __m128 b, __m128 m) {
  __v4su s = (__v4su)((__v4si)m < 0);
  return (__m128)(((__v4su)b & s) | ((__v4su)a & ~s));
}
__RV_F __m128d _mm_blendv_pd(__m128d a, __m128d b, __m128d m) {
  __m128 s = _mm_shuffle_ps((__m128)m, (__m128)m, 0xf5);
  return (__m128d)_mm_blendv_ps((__m128)a, (__m128)b, s);
}
#define _mm_dp_ps(a, b, i) __RV_X(__m128, 0xd40 | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_dp_pd(a, b, i) __RV_X(__m128d, 0xd41 | __RV_I(i), (__m128d)(a), (__m128d)(b))
#define _mm_mpsadbw_epu8(a, b, i) __RV_X(__m128i, 0xd42 | __RV_I(i), (__m128i)(a), (__m128i)(b))
#define _mm_insert_ps(a, b, i) __RV_X(__m128, 0xd21 | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_insert_epi8(a, b, i) __RV_X(__m128i, 0xd20 | __RV_I((i) & 15), (__m128i)(a), (int)(b))
#define _mm_insert_epi32(a, b, i) __RV_X(__m128i, 0xd22 | __RV_I((i) & 3), (__m128i)(a), (int)(b))
#define _mm_extract_epi8(a, i) __RV_X(int, 0xd14 | __RV_R | __RV_I((i) & 15), (__m128i)(a))
#define _mm_extract_epi32(a, i) __RV_X(int, 0xd16 | __RV_R | __RV_I((i) & 3), (__m128i)(a))
#define _mm_extract_ps(a, i) __RV_X(int, 0xd17 | __RV_R | __RV_I((i) & 3), (__m128)(a))
#ifdef __x86_64__
#define _mm_insert_epi64(a, b, i) __RV_X(__m128i, 0xd22 | __RV_W | __RV_I((i) & 1), (__m128i)(a), (long long)(b))
#define _mm_extract_epi64(a, i) __RV_X(long long, 0xd16 | __RV_W | __RV_R | __RV_I((i) & 1), (__m128i)(a))
#endif
#define _MM_EXTRACT_FLOAT(d, a, i) ((d) = ((__v4sf)(a))[(i) & 3])
#define _MM_MK_INSERTPS_NDX(s, d, m) ((s) << 6 | (d) << 4 | (m))
__RV_F2(__m128i, _mm_mul_epi32, __m128i, 0x928)
__RV_FO(__m128i, _mm_mullo_epi32, __v4su, *)
__RV_F2(__m128i, _mm_cmpeq_epi64, __m128i, 0x929)
__RV_F2(__m128i, _mm_cmpgt_epi64, __m128i, 0x937)
__RV_F2(__m128i, _mm_packus_epi32, __m128i, 0x92b)
__RV_F2(__m128i, _mm_min_epi8, __m128i, 0x938)
__RV_F2(__m128i, _mm_min_epi32, __m128i, 0x939)
__RV_F2(__m128i, _mm_min_epu16, __m128i, 0x93a)
__RV_F2(__m128i, _mm_min_epu32, __m128i, 0x93b)
__RV_F2(__m128i, _mm_max_epi8, __m128i, 0x93c)
__RV_F2(__m128i, _mm_max_epi32, __m128i, 0x93d)
__RV_F2(__m128i, _mm_max_epu16, __m128i, 0x93e)
__RV_F2(__m128i, _mm_max_epu32, __m128i, 0x93f)
__RV_F1(__m128i, _mm_minpos_epu16, __m128i, 0x941)
__RV_F1(__m128i, _mm_cvtepi8_epi16, __m128i, 0x920)
__RV_F1(__m128i, _mm_cvtepi8_epi32, __m128i, 0x921)
__RV_F1(__m128i, _mm_cvtepi8_epi64, __m128i, 0x922)
__RV_F1(__m128i, _mm_cvtepi16_epi32, __m128i, 0x923)
__RV_F1(__m128i, _mm_cvtepi16_epi64, __m128i, 0x924)
__RV_F1(__m128i, _mm_cvtepi32_epi64, __m128i, 0x925)
__RV_F1(__m128i, _mm_cvtepu8_epi16, __m128i, 0x930)
__RV_F1(__m128i, _mm_cvtepu8_epi32, __m128i, 0x931)
__RV_F1(__m128i, _mm_cvtepu8_epi64, __m128i, 0x932)
__RV_F1(__m128i, _mm_cvtepu16_epi32, __m128i, 0x933)
__RV_F1(__m128i, _mm_cvtepu16_epi64, __m128i, 0x934)
__RV_F1(__m128i, _mm_cvtepu32_epi64, __m128i, 0x935)
__RV_F int __rv_zero(__m128i a) { return _mm_movemask_epi8(_mm_cmpeq_epi8(a, _mm_setzero_si128())) == 0xffff; }
__RV_F int _mm_testz_si128(__m128i a, __m128i m) { return __rv_zero(_mm_and_si128(a, m)); }
__RV_F int _mm_testc_si128(__m128i a, __m128i m) { return __rv_zero(_mm_andnot_si128(a, m)); }
__RV_F int _mm_testnzc_si128(__m128i a, __m128i m) { return !_mm_testz_si128(a, m) && !_mm_testc_si128(a, m); }
__RV_F int _mm_test_all_zeros(__m128i a, __m128i m) { return _mm_testz_si128(a, m); }
__RV_F int _mm_test_all_ones(__m128i a) { return _mm_movemask_epi8(_mm_cmpeq_epi8(a, _mm_set1_epi8(-1))) == 0xffff; }
__RV_F int _mm_test_mix_ones_zeros(__m128i a, __m128i m) { return _mm_testnzc_si128(a, m); }
__RV_F __m128i _mm_stream_load_si128(const __m128i* p) { return *p; }

__RV_F unsigned _mm_crc32_u8(unsigned c, unsigned char v) { return __builtin_ia32_crc32qi(c, v); }
__RV_F unsigned _mm_crc32_u16(unsigned c, unsigned short v) { return __builtin_ia32_crc32hi(c, v); }
__RV_F unsigned _mm_crc32_u32(unsigned c, unsigned v) { return __builtin_ia32_crc32si(c, v); }
#ifdef __x86_64__
__RV_F unsigned long long _mm_crc32_u64(unsigned long long c, unsigned long long v) { return __builtin_ia32_crc32di(c, v); }
#endif
__RV_F int _mm_popcnt_u32(unsigned a) { return __builtin_popcount(a); }
__RV_F long long _mm_popcnt_u64(unsigned long long a) { return __builtin_popcountll(a); }
#endif
