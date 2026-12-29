/* rivr - Intel's intrinsic functions: SSSE3
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_TMMINTRIN_H
#define _RIVR_TMMINTRIN_H
#include <pmmintrin.h>
__RV_F2(__m128i, _mm_shuffle_epi8, __m128i, 0x900)
__RV_F2(__m128i, _mm_hadd_epi16, __m128i, 0x901)
__RV_F2(__m128i, _mm_hadd_epi32, __m128i, 0x902)
__RV_F2(__m128i, _mm_hadds_epi16, __m128i, 0x903)
__RV_F2(__m128i, _mm_maddubs_epi16, __m128i, 0x904)
__RV_F2(__m128i, _mm_hsub_epi16, __m128i, 0x905)
__RV_F2(__m128i, _mm_hsub_epi32, __m128i, 0x906)
__RV_F2(__m128i, _mm_hsubs_epi16, __m128i, 0x907)
__RV_F2(__m128i, _mm_sign_epi8, __m128i, 0x908)
__RV_F2(__m128i, _mm_sign_epi16, __m128i, 0x909)
__RV_F2(__m128i, _mm_sign_epi32, __m128i, 0x90a)
__RV_F2(__m128i, _mm_mulhrs_epi16, __m128i, 0x90b)
__RV_F1(__m128i, _mm_abs_epi8, __m128i, 0x91c)
__RV_F1(__m128i, _mm_abs_epi16, __m128i, 0x91d)
__RV_F1(__m128i, _mm_abs_epi32, __m128i, 0x91e)
#define _mm_alignr_epi8(a, b, i) __RV_X(__m128i, 0xd0f | __RV_I(i), (__m128i)(a), (__m128i)(b))
/* of __m64: the horizontal ones on both operands in one register */
__RV_FP(_mm_hadd_pi16, 0x901)
__RV_FP(_mm_hadd_pi32, 0x902)
__RV_FP(_mm_hadds_pi16, 0x903)
__RV_FP(_mm_hsub_pi16, 0x905)
__RV_FP(_mm_hsub_pi32, 0x906)
__RV_FP(_mm_hsubs_pi16, 0x907)
__RV_F2(__m64, _mm_maddubs_pi16, __m64, 0x904)
__RV_F2(__m64, _mm_mulhrs_pi16, __m64, 0x90b)
__RV_F2(__m64, _mm_sign_pi8, __m64, 0x908)
__RV_F2(__m64, _mm_sign_pi16, __m64, 0x909)
__RV_F2(__m64, _mm_sign_pi32, __m64, 0x90a)
__RV_F1(__m64, _mm_abs_pi8, __m64, 0x91c)
__RV_F1(__m64, _mm_abs_pi16, __m64, 0x91d)
__RV_F1(__m64, _mm_abs_pi32, __m64, 0x91e)
__RV_F __m64 _mm_shuffle_pi8(__m64 a, __m64 b) { return __RV_X(__m64, 0x900, a, _mm_and_si64(b, _mm_set1_pi8((char)0x87))); }
#define _mm_alignr_pi8(a, b, i) __RV_X(__m64, 0x573 | __RV_G(3) | __RV_I(i), __rv_pair((__m64)(b), (__m64)(a)))
#endif
