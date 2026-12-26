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
#endif
