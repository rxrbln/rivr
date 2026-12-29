/* rivr - Intel's intrinsic functions: SHA
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_SHAINTRIN_H
#define _RIVR_SHAINTRIN_H
#include <emmintrin.h>
__RV_F2(__m128i, _mm_sha1nexte_epu32, __m128i, 0x8c8)
__RV_F2(__m128i, _mm_sha1msg1_epu32, __m128i, 0x8c9)
__RV_F2(__m128i, _mm_sha1msg2_epu32, __m128i, 0x8ca)
__RV_F2(__m128i, _mm_sha256msg1_epu32, __m128i, 0x8cc)
__RV_F2(__m128i, _mm_sha256msg2_epu32, __m128i, 0x8cd)
__RV_F __m128i _mm_sha256rnds2_epu32(__m128i a, __m128i b, __m128i k) { return __RV_X(__m128i, 0x8cb, a, b, k); }
#define _mm_sha1rnds4_epu32(a, b, i) __RV_X(__m128i, 0xccc | __RV_I((i) & 3), (__m128i)(a), (__m128i)(b))
#endif
