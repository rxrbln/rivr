/* rivr - Intel's intrinsic functions: AES and PCLMULQDQ
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_WMMINTRIN_H
#define _RIVR_WMMINTRIN_H
#include <emmintrin.h>
__RV_F1(__m128i, _mm_aesimc_si128, __m128i, 0x9db)
__RV_F2(__m128i, _mm_aesenc_si128, __m128i, 0x9dc)
__RV_F2(__m128i, _mm_aesenclast_si128, __m128i, 0x9dd)
__RV_F2(__m128i, _mm_aesdec_si128, __m128i, 0x9de)
__RV_F2(__m128i, _mm_aesdeclast_si128, __m128i, 0x9df)
#define _mm_aeskeygenassist_si128(a, i) __RV_X(__m128i, 0xddf | __RV_1 | __RV_I(i), (__m128i)(a))
#define _mm_clmulepi64_si128(a, b, i) __RV_X(__m128i, 0xd44 | __RV_I(i), (__m128i)(a), (__m128i)(b))
#endif
