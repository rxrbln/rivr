/* rivr - Intel's intrinsic functions: SSE4.2
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_NMMINTRIN_H
#define _RIVR_NMMINTRIN_H
#include <smmintrin.h>
#define _SIDD_UBYTE_OPS 0x00
#define _SIDD_UWORD_OPS 0x01
#define _SIDD_SBYTE_OPS 0x02
#define _SIDD_SWORD_OPS 0x03
#define _SIDD_CMP_EQUAL_ANY 0x00
#define _SIDD_CMP_RANGES 0x04
#define _SIDD_CMP_EQUAL_EACH 0x08
#define _SIDD_CMP_EQUAL_ORDERED 0x0c
#define _SIDD_POSITIVE_POLARITY 0x00
#define _SIDD_NEGATIVE_POLARITY 0x10
#define _SIDD_MASKED_POSITIVE_POLARITY 0x20
#define _SIDD_MASKED_NEGATIVE_POLARITY 0x30
#define _SIDD_LEAST_SIGNIFICANT 0x00
#define _SIDD_MOST_SIGNIFICANT 0x40
#define _SIDD_BIT_MASK 0x00
#define _SIDD_UNIT_MASK 0x40

/* string comparisons, the strings ending at a zero or of the lengths la and lb */
#define _mm_cmpistrm(a, b, i) __RV_X(__m128i, 0xd62 | __RV_I(i), (__m128i)(a), (__m128i)(b))
#define _mm_cmpistri(a, b, i) __RV_X(int, 0xd63 | __RV_I(i), (__m128i)(a), (__m128i)(b))
#define _mm_cmpestrm(a, la, b, lb, i) __RV_X(__m128i, 0xd60 | __RV_I(i), (__m128i)(a), (__m128i)(b), (int)(la), (int)(lb))
#define _mm_cmpestri(a, la, b, lb, i) __RV_X(int, 0xd61 | __RV_I(i), (__m128i)(a), (__m128i)(b), (int)(la), (int)(lb))
/* the flags from the index (carry: a result bit, overflow: the lowest) and
   the ends (zero: b's, sign: a's), so that one instruction serves all */
#define __RV_LANES(i) ((i) & 1 ? 8 : 16)
__RV_F int __rv_ends(__m128i a, int i) { return _mm_movemask_epi8(i & 1 ? _mm_cmpeq_epi16(a, _mm_setzero_si128()) : _mm_cmpeq_epi8(a, _mm_setzero_si128())) != 0; }
__RV_F int __rv_short(int n, int i) { return (n < 0 ? 0u - n : (unsigned)n) < __RV_LANES(i); }
#define _mm_cmpistrc(a, b, i) (_mm_cmpistri(a, b, i) != __RV_LANES(i))
#define _mm_cmpistro(a, b, i) (_mm_cmpistri(a, b, (i) & ~0x40) == 0)
#define _mm_cmpistrz(a, b, i) __rv_ends((__m128i)(b), i)
#define _mm_cmpistrs(a, b, i) __rv_ends((__m128i)(a), i)
#define _mm_cmpistra(a, b, i) (_mm_cmpistri(a, b, i) == __RV_LANES(i) && !_mm_cmpistrz(a, b, i))
#define _mm_cmpestrc(a, la, b, lb, i) (_mm_cmpestri(a, la, b, lb, i) != __RV_LANES(i))
#define _mm_cmpestro(a, la, b, lb, i) (_mm_cmpestri(a, la, b, lb, (i) & ~0x40) == 0)
#define _mm_cmpestrz(a, la, b, lb, i) __rv_short(lb, i)
#define _mm_cmpestrs(a, la, b, lb, i) __rv_short(la, i)
#define _mm_cmpestra(a, la, b, lb, i) (_mm_cmpestri(a, la, b, lb, i) == __RV_LANES(i) && !__rv_short(lb, i))
#endif
