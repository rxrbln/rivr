/* rivr - Intel's intrinsic functions: SSE3
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_PMMINTRIN_H
#define _RIVR_PMMINTRIN_H
#include <emmintrin.h>
#define _MM_DENORMALS_ZERO_MASK 0x0040
#define _MM_DENORMALS_ZERO_ON 0x0040
#define _MM_DENORMALS_ZERO_OFF 0x0000
#define _MM_SET_DENORMALS_ZERO_MODE(m) _mm_setcsr((_mm_getcsr() & ~_MM_DENORMALS_ZERO_MASK) | (m))
#define _MM_GET_DENORMALS_ZERO_MODE() (_mm_getcsr() & _MM_DENORMALS_ZERO_MASK)
__RV_F2(__m128, _mm_addsub_ps, __m128, 0x7d0)
__RV_F2(__m128d, _mm_addsub_pd, __m128d, 0x5d0)
__RV_F2(__m128, _mm_hadd_ps, __m128, 0x77c)
__RV_F2(__m128d, _mm_hadd_pd, __m128d, 0x57c)
__RV_F2(__m128, _mm_hsub_ps, __m128, 0x77d)
__RV_F2(__m128d, _mm_hsub_pd, __m128d, 0x57d)
__RV_F1(__m128, _mm_movehdup_ps, __m128, 0x616)
__RV_F1(__m128, _mm_moveldup_ps, __m128, 0x612)
__RV_F1(__m128d, _mm_movedup_pd, __m128d, 0x712)
__RV_F __m128d _mm_loaddup_pd(const double* p) { return _mm_set1_pd(*p); }
__RV_F __m128i _mm_lddqu_si128(const __m128i_u* p) { return *p; }
#endif
