/* rivr - Intel's intrinsic functions: AVX-512 F, BW, CD, DQ and VL, and VNNI, IFMA, VBMI, VBMI2,
   BITALG, VPOPCNTDQ, VAES, VPCLMULQDQ and GFNI, included by immintrin.h
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_AVX512INTRIN_H
#define _RIVR_AVX512INTRIN_H
typedef float __m512 __attribute__((__vector_size__(64), __may_alias__));
typedef float __m512_u __attribute__((__vector_size__(64), __may_alias__, __aligned__(1)));
typedef double __m512d __attribute__((__vector_size__(64), __may_alias__));
typedef double __m512d_u __attribute__((__vector_size__(64), __may_alias__, __aligned__(1)));
typedef long long __m512i __attribute__((__vector_size__(64), __may_alias__));
typedef long long __m512i_u __attribute__((__vector_size__(64), __may_alias__, __aligned__(1)));
typedef float __v16sf __attribute__((__vector_size__(64)));
typedef double __v8df __attribute__((__vector_size__(64)));
typedef long long __v8di __attribute__((__vector_size__(64)));
typedef unsigned long long __v8du __attribute__((__vector_size__(64)));
typedef int __v16si __attribute__((__vector_size__(64)));
typedef unsigned __v16su __attribute__((__vector_size__(64)));
typedef short __v32hi __attribute__((__vector_size__(64)));
typedef unsigned short __v32hu __attribute__((__vector_size__(64)));
typedef char __v64qi __attribute__((__vector_size__(64)));
typedef unsigned char __v64qu __attribute__((__vector_size__(64)));
typedef unsigned char __mmask8;
typedef unsigned short __mmask16;
typedef unsigned __mmask32;
typedef unsigned long long __mmask64;

#define _MM_CMPINT_EQ 0
#define _MM_CMPINT_LT 1
#define _MM_CMPINT_LE 2
#define _MM_CMPINT_UNUSED 3
#define _MM_CMPINT_NE 4
#define _MM_CMPINT_NLT 5
#define _MM_CMPINT_GE 5
#define _MM_CMPINT_NLE 6
#define _MM_CMPINT_GT 6
typedef int _MM_CMPINT_ENUM;
typedef int _MM_PERM_ENUM;
typedef enum { _MM_MANT_NORM_1_2,
               _MM_MANT_NORM_p5_2,
               _MM_MANT_NORM_p5_1,
               _MM_MANT_NORM_p75_1p5 } _MM_MANTISSA_NORM_ENUM;
typedef enum { _MM_MANT_SIGN_src,
               _MM_MANT_SIGN_zero,
               _MM_MANT_SIGN_nan } _MM_MANTISSA_SIGN_ENUM;

/* Encodings beyond those of mmintrin.h, __RV_E: EVEX, __RV_Z: of 512 bits. Operands in this order: with
   __RV_T the one the result replaces, one or two others, with __RV_KM the one whose lanes the mask
   keeps (__RV_KZ: zeros), the mask, __RV_C1 or __RV_C2: one or two constants, an immediate byte and,
   with __RV_RC, the rounding (__RV_SA: only its suppression of exceptions). __RV_KD: the result is
   a mask, __RV_KU: the operand is, __RV_LD, __RV_ST: memory at the first one, __RV_IX: indexed */
#define __RV_E 0x100000000ull
#define __RV_Z 0x300000000ull
#define __RV_KD 0x400000000ull
#define __RV_KU 0x800000000ull
#define __RV_KK 0x1000000000ull
#define __RV_KZ 0x3000000000ull
#define __RV_KM 0x5000000000ull
#define __RV_T 0x8000000000ull
#define __RV_RC 0x4000010000000000ull
#define __RV_SA 0x20000000000ull
#define __RV_LD 0x40000000000ull
#define __RV_ST 0x80000000000ull
#define __RV_IX 0x100000000000ull
#define __RV_C1 0x4000000000000000ull
/* (with __RV_RC, that is __RV_C1 + __RV_C1) */
#define __RV_C2 0x8000010000000000ull

/* the functions of P's vectors: _n the plain one too, _o: masked ones only. R: the result, A, B: the operands, K: the mask */
#define __RV_1_o(P, N, R, A, B, K, X)
#define __RV_1_n(P, N, R, A, B, K, X) \
  __RV_F R P##N(A a) { return __RV_X(R, (X) | __RV_1, a); }
#define __RV_A1(O, P, N, R, A, B, K, X)                                                          \
  __RV_1##O(P, N, R, A, B, K, X)                                                                 \
      __RV_F R P##_mask##N(R s, K k, A a) { return __RV_X(R, (X) | __RV_1 | __RV_KM, a, s, k); } \
  __RV_F R P##_maskz##N(K k, A a) { return __RV_X(R, (X) | __RV_1 | __RV_KZ, a, k); }
#define __RV_1I_o(P, N, R, A, B, K, X)
#define __RV_1I_n(P, N, R, A, B, K, X) \
  __RV_F R P##N(A a, int i) { return __RV_X(R, (X) | __RV_1 | __RV_C1, a, i); }
#define __RV_A1I(O, P, N, R, A, B, K, X)                                                                             \
  __RV_1I##O(P, N, R, A, B, K, X)                                                                                    \
      __RV_F R P##_mask##N(R s, K k, A a, int i) { return __RV_X(R, (X) | __RV_1 | __RV_KM | __RV_C1, a, s, k, i); } \
  __RV_F R P##_maskz##N(K k, A a, int i) { return __RV_X(R, (X) | __RV_1 | __RV_KZ | __RV_C1, a, k, i); }
#define __RV_2_o(P, N, R, A, B, K, X)
#define __RV_2_n(P, N, R, A, B, K, X) \
  __RV_F R P##N(A a, B b) { return __RV_X(R, X, a, b); }
#define __RV_A2(O, P, N, R, A, B, K, X)                                                         \
  __RV_2##O(P, N, R, A, B, K, X)                                                                \
      __RV_F R P##_mask##N(R s, K k, A a, B b) { return __RV_X(R, (X) | __RV_KM, a, b, s, k); } \
  __RV_F R P##_maskz##N(K k, A a, B b) { return __RV_X(R, (X) | __RV_KZ, a, b, k); }
#define __RV_2I_o(P, N, R, A, B, K, X)
#define __RV_2I_n(P, N, R, A, B, K, X) \
  __RV_F R P##N(A a, B b, int i) { return __RV_X(R, (X) | __RV_C1, a, b, i); }
#define __RV_A2I(O, P, N, R, A, B, K, X)                                                                            \
  __RV_2I##O(P, N, R, A, B, K, X)                                                                                   \
      __RV_F R P##_mask##N(R s, K k, A a, B b, int i) { return __RV_X(R, (X) | __RV_KM | __RV_C1, a, b, s, k, i); } \
  __RV_F R P##_maskz##N(K k, A a, B b, int i) { return __RV_X(R, (X) | __RV_KZ | __RV_C1, a, b, k, i); }
/* of three operands, the masked ones keep the first's lanes */
#define __RV_3_o(P, N, R, A, B, K, X)
#define __RV_3_n(P, N, R, A, B, K, X) \
  __RV_F R P##N(R a, A b, B c) { return __RV_X(R, (X) | __RV_T, a, b, c); }
#define __RV_A3(O, P, N, R, A, B, K, X)                                                                  \
  __RV_3##O(P, N, R, A, B, K, X)                                                                         \
      __RV_F R P##_mask##N(R a, K k, A b, B c) { return __RV_X(R, (X) | __RV_T | __RV_KK, a, b, c, k); } \
  __RV_F R P##_maskz##N(K k, R a, A b, B c) { return __RV_X(R, (X) | __RV_T | __RV_KZ, a, b, c, k); }
#define __RV_A3I(O, P, N, R, A, B, K, X)                                                                                 \
  __RV_F R P##N(R a, A b, B c, int i) { return __RV_X(R, (X) | __RV_T | __RV_C1, a, b, c, i); }                          \
  __RV_F R P##_mask##N(R a, K k, A b, B c, int i) { return __RV_X(R, (X) | __RV_T | __RV_KK | __RV_C1, a, b, c, k, i); } \
  __RV_F R P##_maskz##N(K k, R a, A b, B c, int i) { return __RV_X(R, (X) | __RV_T | __RV_KZ | __RV_C1, a, b, c, k, i); }
/* the lanes of b under the mask, else a's */
#define __RV_AB(O, P, N, R, A, B, K, X) \
  __RV_F R P##_mask_blend##N(K k, A a, B b) { return __RV_X(R, (X) | __RV_KK, a, b, k); }
/* those whose result is a mask: of one operand, two, and compares */
#define __RV_K1(O, P, N, R, A, B, K, X) \
  __RV_F K P##N(A a) { return __RV_X(K, (X) | __RV_1 | __RV_KD, a); }
#define __RV_K1I(O, P, N, R, A, B, K, X)                                                  \
  __RV_F K P##N(A a, int i) { return __RV_X(K, (X) | __RV_1 | __RV_KD | __RV_C1, a, i); } \
  __RV_F K P##_mask##N(K k, A a, int i) { return __RV_X(K, (X) | __RV_1 | __RV_KD | __RV_KK | __RV_C1, a, k, i); }
#define __RV_K2(O, P, N, R, A, B, K, X)                              \
  __RV_F K P##N(A a, B b) { return __RV_X(K, (X) | __RV_KD, a, b); } \
  __RV_F K P##_mask##N(K k, A a, B b) { return __RV_X(K, (X) | __RV_KD | __RV_KK, a, b, k); }
#define __RV_KI(O, P, N, R, A, B, K, X)                                                  \
  __RV_F K P##N(A a, B b, int i) { return __RV_X(K, (X) | __RV_KD | __RV_C1, a, b, i); } \
  __RV_F K P##_mask##N(K k, A a, B b, int i) { return __RV_X(K, (X) | __RV_KD | __RV_KK | __RV_C1, a, b, k, i); }
#define __RV_KC(O, P, N, R, A, B, K, X)                  \
  __RV_KI(O, P, _cmp##N, R, A, B, K, X)                  \
  __RV_K2(O, P, _cmpeq##N, R, A, B, K, (X) | __RV_I(0))  \
  __RV_K2(O, P, _cmplt##N, R, A, B, K, (X) | __RV_I(1))  \
  __RV_K2(O, P, _cmple##N, R, A, B, K, (X) | __RV_I(2))  \
  __RV_K2(O, P, _cmpneq##N, R, A, B, K, (X) | __RV_I(4)) \
  __RV_K2(O, P, _cmpge##N, R, A, B, K, (X) | __RV_I(5))  \
  __RV_K2(O, P, _cmpgt##N, R, A, B, K, (X) | __RV_I(6))
/* masked loads and stores */
#define __RV_AL(O, P, N, R, A, B, K, X)                                                                                \
  __RV_F R P##_mask##N(R s, K k, const void* p) { return __RV_X(R, (X) | __RV_LD | __RV_KM, (__SIZE_TYPE__)p, s, k); } \
  __RV_F R P##_maskz##N(K k, const void* p) { return __RV_X(R, (X) | __RV_LD | __RV_KZ, (__SIZE_TYPE__)p, k); }
#define __RV_AS(O, P, N, R, A, B, K, X) \
  __RV_F void P##_mask##N(void* p, K k, A a) { __RV_X(void, (X) | __RV_ST | __RV_KK, (__SIZE_TYPE__)p, a, k); }

/* the functions M at three sizes, at two and at one: S gives the types at each */
#define __RV_AT3(M, O, N, R5, A5, B5, K5, R2, A2, B2, K2, R1, A1, B1, K1, X) \
  __RV_##M(_n, _mm512, N, R5, A5, B5, K5, (X) | __RV_Z)                      \
      __RV_##M(O, _mm256, N, R2, A2, B2, K2, (X) | __RV_E | __RV_L)          \
          __RV_##M(O, _mm, N, R1, A1, B1, K1, (X) | __RV_E)
#define __RV_AT2(M, O, N, R5, A5, B5, K5, R2, A2, B2, K2, R1, A1, B1, K1, X) \
  __RV_##M(_n, _mm512, N, R5, A5, B5, K5, (X) | __RV_Z)                      \
      __RV_##M(O, _mm256, N, R2, A2, B2, K2, (X) | __RV_E | __RV_L)
/* masked ones only */
#define __RV_AT0(M, N, R5, A5, B5, K5, R2, A2, B2, K2, R1, A1, B1, K1, X) \
  __RV_##M(_o, _mm512, N, R5, A5, B5, K5, (X) | __RV_Z)                   \
      __RV_##M(_o, _mm256, N, R2, A2, B2, K2, (X) | __RV_E | __RV_L)      \
          __RV_##M(_o, _mm, N, R1, A1, B1, K1, (X) | __RV_E)
#define __RV_3S(...) __RV_AT3(__VA_ARGS__)
#define __RV_2S(...) __RV_AT2(__VA_ARGS__)
#define __RV_0S(...) __RV_AT0(__VA_ARGS__)
#define __RV_S(R, A, B, K5, K2, K1) __m512##R, __m512##A, __m512##B, K5, __m256##R, __m256##A, __m256##B, K2, __m128##R, __m128##A, __m128##B, K1
#define __RV_B __RV_S(i, i, i, __mmask64, __mmask32, __mmask16)
#define __RV_H __RV_S(i, i, i, __mmask32, __mmask16, __mmask8)
#define __RV_D __RV_S(i, i, i, __mmask16, __mmask8, __mmask8)
#define __RV_Q __RV_S(i, i, i, __mmask8, __mmask8, __mmask8)
#define __RV_PS __RV_S(, , , __mmask16, __mmask8, __mmask8)
#define __RV_PD __RV_S(d, d, d, __mmask8, __mmask8, __mmask8)
/* with integers as the last or as the first operand */
#define __RV_PSI __RV_S(, , i, __mmask16, __mmask8, __mmask8)
#define __RV_PDI __RV_S(d, d, i, __mmask8, __mmask8, __mmask8)
#define __RV_IPS __RV_S(, i, , __mmask16, __mmask8, __mmask8)
#define __RV_IPD __RV_S(d, i, d, __mmask8, __mmask8, __mmask8)
/* a count in 128 bits */
#define __RV_CNT(K5, K2, K1) __m512i, __m512i, __m128i, K5, __m256i, __m256i, __m128i, K2, __m128i, __m128i, __m128i, K1
/* 128 bits in all, and all from 128 bits */
#define __RV_ALL(R, A, B, K5, K2, K1) __m512##R, __m128##A, __m128##B, K5, __m256##R, __m128##A, __m128##B, K2, __m128##R, __m128##A, __m128##B, K1
/* from half as wide, to half and to a quarter */
#define __RV_UP(R, A, K5, K2, K1) __m512##R, __m256##A, __m256##A, K5, __m256##R, __m128##A, __m128##A, K2, __m128##R, __m128##A, __m128##A, K1
#define __RV_DN(R, A, K5, K2, K1) __m256##R, __m512##A, __m512##A, K5, __m128##R, __m256##A, __m256##A, K2, __m128##R, __m128##A, __m128##A, K1
#define __RV_DN4(R, A, K5, K2, K1) __m128##R, __m512##A, __m512##A, K5, __m128##R, __m256##A, __m256##A, K2, __m128##R, __m128##A, __m128##A, K1
/* lanes of 32 and of 64 bits */
#define __RV_DQ(M, O, N, X)           \
  __RV_3S(M, O, N##_epi32, __RV_D, X) \
  __RV_3S(M, _n, N##_epi64, __RV_Q, (X) | __RV_W)
#define __RV_SD(M, O, N, X)         \
  __RV_3S(M, O, N##_ps, __RV_PS, X) \
  __RV_3S(M, O, N##_pd, __RV_PD, (X) | __RV_W)
/* (those of the first opcode map: pd by its prefix) */
#define __RV_SD1(M, O, N, X)        \
  __RV_3S(M, O, N##_ps, __RV_PS, X) \
  __RV_3S(M, O, N##_pd, __RV_PD, (X) | 0x100 | __RV_W)
/* operators of C and their masked forms */
#define __RV_OP(N, T, V, O, S, X) \
  __RV_FO(T, _mm512##N, V, O)     \
  __RV_0S(A2, N, S, X)

__RV_OP(_add_epi8, __m512i, __v64qu, +, __RV_B, 0x5fc)
__RV_OP(_add_epi16, __m512i, __v32hu, +, __RV_H, 0x5fd)
__RV_OP(_add_epi32, __m512i, __v16su, +, __RV_D, 0x5fe)
__RV_OP(_add_epi64, __m512i, __v8du, +, __RV_Q, 0x5d4 | __RV_W)
__RV_OP(_sub_epi8, __m512i, __v64qu, -, __RV_B, 0x5f8)
__RV_OP(_sub_epi16, __m512i, __v32hu, -, __RV_H, 0x5f9)
__RV_OP(_sub_epi32, __m512i, __v16su, -, __RV_D, 0x5fa)
__RV_OP(_sub_epi64, __m512i, __v8du, -, __RV_Q, 0x5fb | __RV_W)
__RV_OP(_mullo_epi16, __m512i, __v32hu, *, __RV_H, 0x5d5)
__RV_OP(_mullo_epi32, __m512i, __v16su, *, __RV_D, 0x940)
__RV_3S(A2, _n, _mullo_epi64, __RV_Q, 0x940 | __RV_W)
__RV_OP(_and_epi32, __m512i, __v8du, &, __RV_D, 0x5db)
__RV_OP(_and_epi64, __m512i, __v8du, &, __RV_Q, 0x5db | __RV_W)
__RV_OP(_or_epi32, __m512i, __v8du, |, __RV_D, 0x5eb)
__RV_OP(_or_epi64, __m512i, __v8du, |, __RV_Q, 0x5eb | __RV_W)
__RV_OP(_xor_epi32, __m512i, __v8du, ^, __RV_D, 0x5ef)
__RV_OP(_xor_epi64, __m512i, __v8du, ^, __RV_Q, 0x5ef | __RV_W)
__RV_FO(__m256i, _mm256_and_epi32, __v4du, &)
__RV_FO(__m256i, _mm256_and_epi64, __v4du, &)
__RV_FO(__m256i, _mm256_or_epi32, __v4du, |)
__RV_FO(__m256i, _mm256_or_epi64, __v4du, |)
__RV_FO(__m256i, _mm256_xor_epi32, __v4du, ^)
__RV_FO(__m256i, _mm256_xor_epi64, __v4du, ^)
__RV_FO(__m128i, _mm_and_epi32, __v2du, &)
__RV_FO(__m128i, _mm_and_epi64, __v2du, &)
__RV_FO(__m128i, _mm_or_epi32, __v2du, |)
__RV_FO(__m128i, _mm_or_epi64, __v2du, |)
__RV_FO(__m128i, _mm_xor_epi32, __v2du, ^)
__RV_FO(__m128i, _mm_xor_epi64, __v2du, ^)
__RV_FO(__m512i, _mm512_and_si512, __v8du, &)
__RV_FO(__m512i, _mm512_or_si512, __v8du, |)
__RV_FO(__m512i, _mm512_xor_si512, __v8du, ^)
__RV_DQ(A2, _n, _andnot, 0x5df)
#define _mm512_andnot_si512 _mm512_andnot_epi64
__RV_OP(_add_ps, __m512, __v16sf, +, __RV_PS, 0x458)
__RV_OP(_add_pd, __m512d, __v8df, +, __RV_PD, 0x558 | __RV_W)
__RV_OP(_sub_ps, __m512, __v16sf, -, __RV_PS, 0x45c)
__RV_OP(_sub_pd, __m512d, __v8df, -, __RV_PD, 0x55c | __RV_W)
__RV_OP(_mul_ps, __m512, __v16sf, *, __RV_PS, 0x459)
__RV_OP(_mul_pd, __m512d, __v8df, *, __RV_PD, 0x559 | __RV_W)
__RV_OP(_div_ps, __m512, __v16sf, /, __RV_PS, 0x45e)
__RV_OP(_div_pd, __m512d, __v8df, /, __RV_PD, 0x55e | __RV_W)
__RV_SD1(A2, _o, _min, 0x45d)
__RV_SD1(A2, _o, _max, 0x45f)
__RV_SD1(A2, _o, _and, 0x454)
__RV_SD1(A2, _o, _andnot, 0x455)
__RV_SD1(A2, _o, _or, 0x456)
__RV_SD1(A2, _o, _xor, 0x457)
__RV_SD1(A2, _o, _unpacklo, 0x414)
__RV_SD1(A2, _o, _unpackhi, 0x415)
__RV_SD1(A1, _o, _sqrt, 0x451)

/* saturating, averages, minima and maxima */
__RV_3S(A2, _o, _adds_epi8, __RV_B, 0x5ec)
__RV_3S(A2, _o, _adds_epi16, __RV_H, 0x5ed)
__RV_3S(A2, _o, _adds_epu8, __RV_B, 0x5dc)
__RV_3S(A2, _o, _adds_epu16, __RV_H, 0x5dd)
__RV_3S(A2, _o, _subs_epi8, __RV_B, 0x5e8)
__RV_3S(A2, _o, _subs_epi16, __RV_H, 0x5e9)
__RV_3S(A2, _o, _subs_epu8, __RV_B, 0x5d8)
__RV_3S(A2, _o, _subs_epu16, __RV_H, 0x5d9)
__RV_3S(A2, _o, _avg_epu8, __RV_B, 0x5e0)
__RV_3S(A2, _o, _avg_epu16, __RV_H, 0x5e3)
__RV_3S(A2, _o, _max_epi8, __RV_B, 0x93c)
__RV_3S(A2, _o, _max_epi16, __RV_H, 0x5ee)
__RV_3S(A2, _o, _max_epu8, __RV_B, 0x5de)
__RV_3S(A2, _o, _max_epu16, __RV_H, 0x93e)
__RV_3S(A2, _o, _max_epu32, __RV_D, 0x93f)
__RV_3S(A2, _n, _max_epu64, __RV_Q, 0x93f | __RV_W)
__RV_DQ(A2, _o, _max, 0x93d)
__RV_3S(A2, _o, _min_epi8, __RV_B, 0x938)
__RV_3S(A2, _o, _min_epi16, __RV_H, 0x5ea)
__RV_3S(A2, _o, _min_epu8, __RV_B, 0x5da)
__RV_3S(A2, _o, _min_epu16, __RV_H, 0x93a)
__RV_3S(A2, _o, _min_epu32, __RV_D, 0x93b)
__RV_3S(A2, _n, _min_epu64, __RV_Q, 0x93b | __RV_W)
__RV_DQ(A2, _o, _min, 0x939)
__RV_3S(A1, _o, _abs_epi8, __RV_B, 0x91c)
__RV_3S(A1, _o, _abs_epi16, __RV_H, 0x91d)
__RV_3S(A1, _o, _abs_epi32, __RV_D, 0x91e)
__RV_3S(A1, _n, _abs_epi64, __RV_Q, 0x91f | __RV_W)
__RV_DQ(A1, _n, _conflict, 0x9c4)
__RV_DQ(A1, _n, _lzcnt, 0x944)
__RV_DQ(A1, _n, _popcnt, 0x955)
__RV_3S(A1, _n, _popcnt_epi8, __RV_B, 0x954)
__RV_3S(A1, _n, _popcnt_epi16, __RV_H, 0x954 | __RV_W)

/* products */
__RV_3S(A2, _o, _mulhi_epi16, __RV_H, 0x5e5)
__RV_3S(A2, _o, _mulhi_epu16, __RV_H, 0x5e4)
__RV_3S(A2, _o, _mulhrs_epi16, __RV_H, 0x90b)
__RV_3S(A2, _o, _madd_epi16, __RV_D, 0x5f5)
__RV_3S(A2, _o, _maddubs_epi16, __RV_H, 0x904)
__RV_3S(A2, _o, _mul_epi32, __RV_Q, 0x928 | __RV_W)
__RV_3S(A2, _o, _mul_epu32, __RV_Q, 0x5f4 | __RV_W)
__RV_3S(A3, _n, _dpbusd_epi32, __RV_D, 0x950)
__RV_3S(A3, _n, _dpbusds_epi32, __RV_D, 0x951)
__RV_3S(A3, _n, _dpwssd_epi32, __RV_D, 0x952)
__RV_3S(A3, _n, _dpwssds_epi32, __RV_D, 0x953)
__RV_3S(A3, _n, _madd52lo_epu64, __RV_Q, 0x9b4 | __RV_W)
__RV_3S(A3, _n, _madd52hi_epu64, __RV_Q, 0x9b5 | __RV_W)
__RV_F __m512i _mm512_mullox_epi64(__m512i a, __m512i b) { return (__m512i)((__v8du)a * (__v8du)b); }
__RV_F __m512i _mm512_mask_mullox_epi64(__m512i s, __mmask8 k, __m512i a, __m512i b) { return _mm512_mask_mullo_epi64(s, k, a, b); }

/* fused multiply-adds: the masked ones keep a, those with mask3 keep c */
#define __RV_FM3(P, N, R, K, X) \
  __RV_F R P##_mask3##N(R a, R b, R c, K k) { return __RV_X(R, (X) | __RV_T | __RV_KK, c, a, b, k); }
#define __RV_FMA(O, N, X)                                                             \
  __RV_SD(A3, O, N, 0x900 | (X))                                                      \
  __RV_FM3(_mm512, N##_ps, __m512, __mmask16, 0x910 + (X) | __RV_Z)                   \
  __RV_FM3(_mm256, N##_ps, __m256, __mmask8, 0x910 + (X) | __RV_E | __RV_L)           \
  __RV_FM3(_mm, N##_ps, __m128, __mmask8, 0x910 + (X) | __RV_E)                       \
  __RV_FM3(_mm512, N##_pd, __m512d, __mmask8, 0x910 + (X) | __RV_Z | __RV_W)          \
  __RV_FM3(_mm256, N##_pd, __m256d, __mmask8, 0x910 + (X) | __RV_E | __RV_L | __RV_W) \
  __RV_FM3(_mm, N##_pd, __m128d, __mmask8, 0x910 + (X) | __RV_E | __RV_W)
__RV_FMA(_o, _fmadd, 0xa8)
__RV_FMA(_o, _fmsub, 0xaa)
__RV_FMA(_o, _fnmadd, 0xac)
__RV_FMA(_o, _fnmsub, 0xae)
__RV_FMA(_o, _fmaddsub, 0xa6)
__RV_FMA(_o, _fmsubadd, 0xa7)

/* shifts and rotations; a constant count in a register becomes an immediate one */
#define __RV_SH(N, S, X)                   \
  __RV_3S(A2, _o, _sll##N, S, 0x5f0 | (X)) \
  __RV_3S(A2, _o, _srl##N, S, 0x5d0 | (X))
__RV_SH(_epi16, __RV_CNT(__mmask32, __mmask16, __mmask8), 1)
__RV_SH(_epi32, __RV_CNT(__mmask16, __mmask8, __mmask8), 2)
__RV_SH(_epi64, __RV_CNT(__mmask8, __mmask8, __mmask8), 3 | __RV_W)
__RV_3S(A2, _o, _sra_epi16, __RV_CNT(__mmask32, __mmask16, __mmask8), 0x5e1)
__RV_3S(A2, _o, _sra_epi32, __RV_CNT(__mmask16, __mmask8, __mmask8), 0x5e2)
__RV_3S(A2, _n, _sra_epi64, __RV_CNT(__mmask8, __mmask8, __mmask8), 0x5e2 | __RV_W)
#define __RV_SHN(P, S, N, R, K)                                                                                         \
  __RV_F R P##_mask##S##i##N(R s, K k, R a, unsigned n) { return P##_mask##S##N(s, k, a, _mm_cvtsi32_si128((int)n)); } \
  __RV_F R P##_maskz##S##i##N(K k, R a, unsigned n) { return P##_maskz##S##N(k, a, _mm_cvtsi32_si128((int)n)); }
#define __RV_SHI(O, P, N, R, A, B, K, X) \
  __RV_SHN(P, _sll, N, R, K)             \
  __RV_SHN(P, _srl, N, R, K)             \
  __RV_SHN(P, _sra, N, R, K)
__RV_0S(SHI, _epi16, __RV_H, 0)
__RV_0S(SHI, _epi32, __RV_D, 0)
__RV_0S(SHI, _epi64, __RV_Q, 0)
__RV_SHIFTS(_mm512, __m512i, __v32hu, __v32hi, __v16su, __v16si, __v8du)
#define __RV_SRAI(P, M, V) \
  __RV_F M P##_srai_epi64(M a, int n) { return (M)((V)a >> ((unsigned)n > 63 ? 63 : n)); }
__RV_SRAI(_mm512, __m512i, __v8di)
__RV_SRAI(_mm256, __m256i, __v4di)
__RV_SRAI(_mm, __m128i, __v2di)
__RV_DQ(A1I, _n, _rol, 0x572 | __RV_G(1))
__RV_DQ(A1I, _n, _ror, 0x572 | __RV_G(0))
__RV_DQ(A2, _n, _rolv, 0x915)
__RV_DQ(A2, _n, _rorv, 0x914)
__RV_3S(A2, _n, _sllv_epi16, __RV_H, 0x912 | __RV_W)
__RV_3S(A2, _n, _srlv_epi16, __RV_H, 0x910 | __RV_W)
__RV_3S(A2, _n, _srav_epi16, __RV_H, 0x911 | __RV_W)
__RV_3S(A2, _o, _sllv_epi32, __RV_D, 0x947)
__RV_3S(A2, _o, _sllv_epi64, __RV_Q, 0x947 | __RV_W)
__RV_3S(A2, _o, _srlv_epi32, __RV_D, 0x945)
__RV_3S(A2, _o, _srlv_epi64, __RV_Q, 0x945 | __RV_W)
__RV_DQ(A2, _o, _srav, 0x946)
__RV_F __m512i _mm512_bslli_epi128(__m512i a, int i) { return __RV_X(__m512i, 0x573 | __RV_G(7) | __RV_Z | __RV_C1, a, i); }
__RV_F __m512i _mm512_bsrli_epi128(__m512i a, int i) { return __RV_X(__m512i, 0x573 | __RV_G(3) | __RV_Z | __RV_C1, a, i); }
__RV_3S(A2I, _n, _shldi_epi16, __RV_H, 0xd70 | __RV_W)
__RV_DQ(A2I, _n, _shldi, 0xd71)
__RV_3S(A2I, _n, _shrdi_epi16, __RV_H, 0xd72 | __RV_W)
__RV_DQ(A2I, _n, _shrdi, 0xd73)
__RV_3S(A3, _n, _shldv_epi16, __RV_H, 0x970 | __RV_W)
__RV_DQ(A3, _n, _shldv, 0x971)
__RV_3S(A3, _n, _shrdv_epi16, __RV_H, 0x972 | __RV_W)
__RV_DQ(A3, _n, _shrdv, 0x973)
__RV_DQ(A3I, _n, _ternarylogic, 0xd25)

/* lanes moved */
__RV_3S(A2, _o, _unpacklo_epi8, __RV_B, 0x560)
__RV_3S(A2, _o, _unpacklo_epi16, __RV_H, 0x561)
__RV_3S(A2, _o, _unpacklo_epi32, __RV_D, 0x562)
__RV_3S(A2, _o, _unpacklo_epi64, __RV_Q, 0x56c | __RV_W)
__RV_3S(A2, _o, _unpackhi_epi8, __RV_B, 0x568)
__RV_3S(A2, _o, _unpackhi_epi16, __RV_H, 0x569)
__RV_3S(A2, _o, _unpackhi_epi32, __RV_D, 0x56a)
__RV_3S(A2, _o, _unpackhi_epi64, __RV_Q, 0x56d | __RV_W)
__RV_3S(A2, _o, _packs_epi16, __RV_B, 0x563)
__RV_3S(A2, _o, _packs_epi32, __RV_H, 0x56b)
__RV_3S(A2, _o, _packus_epi16, __RV_B, 0x567)
__RV_3S(A2, _o, _packus_epi32, __RV_H, 0x92b)
__RV_3S(A2, _o, _shuffle_epi8, __RV_B, 0x900)
__RV_3S(A1I, _o, _shuffle_epi32, __RV_D, 0x570)
__RV_3S(A1I, _o, _shufflehi_epi16, __RV_H, 0x670)
__RV_3S(A1I, _o, _shufflelo_epi16, __RV_H, 0x770)
__RV_3S(A2I, _o, _shuffle_ps, __RV_PS, 0x4c6)
__RV_3S(A2I, _o, _shuffle_pd, __RV_PD, 0x5c6 | __RV_W)
__RV_2S(A2I, _n, _shuffle_f32x4, __RV_PS, 0xd23)
__RV_2S(A2I, _n, _shuffle_f64x2, __RV_PD, 0xd23 | __RV_W)
__RV_2S(A2I, _n, _shuffle_i32x4, __RV_D, 0xd43)
__RV_2S(A2I, _n, _shuffle_i64x2, __RV_Q, 0xd43 | __RV_W)
__RV_3S(A2I, _o, _alignr_epi8, __RV_B, 0xd0f)
__RV_DQ(A2I, _n, _alignr, 0xd03)
__RV_3S(A2I, _n, _dbsad_epu8, __RV_H, 0xd42)
__RV_3S(A1I, _o, _permute_ps, __RV_PS, 0xd04)
__RV_3S(A1I, _o, _permute_pd, __RV_PD, 0xd05 | __RV_W)
__RV_3S(A2, _o, _permutevar_ps, __RV_PSI, 0x90c)
__RV_3S(A2, _o, _permutevar_pd, __RV_PDI, 0x90d | __RV_W)
__RV_2S(A1I, _n, _permutex_epi64, __RV_Q, 0xd00 | __RV_W)
__RV_2S(A1I, _n, _permutex_pd, __RV_PD, 0xd01 | __RV_W)
__RV_3S(A2, _n, _permutexvar_epi8, __RV_B, 0x98d)
__RV_3S(A2, _n, _permutexvar_epi16, __RV_H, 0x98d | __RV_W)
__RV_2S(A2, _n, _permutexvar_epi32, __RV_D, 0x936)
__RV_2S(A2, _n, _permutexvar_epi64, __RV_Q, 0x936 | __RV_W)
__RV_2S(A2, _n, _permutexvar_ps, __RV_IPS, 0x916)
__RV_2S(A2, _n, _permutexvar_pd, __RV_IPD, 0x916 | __RV_W)
__RV_3S(A2, _n, _multishift_epi64_epi8, __RV_B, 0x983 | __RV_W)
#define _mm512_permutevar_epi32 _mm512_permutexvar_epi32
#define _mm512_mask_permutevar_epi32 _mm512_mask_permutexvar_epi32
/* of two vectors: with mask2 the index is kept */
#define __RV_AP(O, P, N, R, A, B, K, X)                                                                               \
  __RV_F R P##_permutex2var##N(R a, B i, R b) { return __RV_X(R, (X) | 8 | __RV_T, a, i, b); }                        \
  __RV_F R P##_mask_permutex2var##N(R a, K k, B i, R b) { return __RV_X(R, (X) | 8 | __RV_T | __RV_KK, a, i, b, k); } \
  __RV_F R P##_mask2_permutex2var##N(R a, B i, K k, R b) { return __RV_X(R, (X) | __RV_T | __RV_KK, i, a, b, k); }    \
  __RV_F R P##_maskz_permutex2var##N(K k, R a, B i, R b) { return __RV_X(R, (X) | 8 | __RV_T | __RV_KZ, a, i, b, k); }
__RV_3S(AP, _n, _epi8, __RV_B, 0x975)
__RV_3S(AP, _n, _epi16, __RV_H, 0x975 | __RV_W)
__RV_3S(AP, _n, _epi32, __RV_D, 0x976)
__RV_3S(AP, _n, _epi64, __RV_Q, 0x976 | __RV_W)
__RV_3S(AP, _n, _ps, __RV_PSI, 0x977)
__RV_3S(AP, _n, _pd, __RV_PDI, 0x977 | __RV_W)
__RV_3S(AB, _n, _epi8, __RV_B, 0x966)
__RV_3S(AB, _n, _epi16, __RV_H, 0x966 | __RV_W)
__RV_3S(AB, _n, _epi32, __RV_D, 0x964)
__RV_3S(AB, _n, _epi64, __RV_Q, 0x964 | __RV_W)
__RV_3S(AB, _n, _ps, __RV_PS, 0x965)
__RV_3S(AB, _n, _pd, __RV_PD, 0x965 | __RV_W)
__RV_0S(A1, _mov_epi8, __RV_B, 0x76f)
__RV_0S(A1, _mov_epi16, __RV_H, 0x76f | __RV_W)
__RV_0S(A1, _mov_epi32, __RV_D, 0x56f)
__RV_0S(A1, _mov_epi64, __RV_Q, 0x56f | __RV_W)
__RV_0S(A1, _mov_ps, __RV_PS, 0x428)
__RV_0S(A1, _mov_pd, __RV_PD, 0x528 | __RV_W)
__RV_3S(A1, _o, _moveldup_ps, __RV_PS, 0x612)
__RV_3S(A1, _o, _movehdup_ps, __RV_PS, 0x616)
__RV_3S(A1, _o, _movedup_pd, __RV_PD, 0x712 | __RV_W)
__RV_3S(A1, _n, _compress_epi8, __RV_B, 0x963 | __RV_R)
__RV_3S(A1, _n, _compress_epi16, __RV_H, 0x963 | __RV_R | __RV_W)
__RV_3S(A1, _n, _compress_epi32, __RV_D, 0x98b | __RV_R)
__RV_3S(A1, _n, _compress_epi64, __RV_Q, 0x98b | __RV_R | __RV_W)
__RV_3S(A1, _n, _compress_ps, __RV_PS, 0x98a | __RV_R)
__RV_3S(A1, _n, _compress_pd, __RV_PD, 0x98a | __RV_R | __RV_W)
__RV_3S(A1, _n, _expand_epi8, __RV_B, 0x962)
__RV_3S(A1, _n, _expand_epi16, __RV_H, 0x962 | __RV_W)
__RV_3S(A1, _n, _expand_epi32, __RV_D, 0x989)
__RV_3S(A1, _n, _expand_epi64, __RV_Q, 0x989 | __RV_W)
__RV_3S(A1, _n, _expand_ps, __RV_PS, 0x988)
__RV_3S(A1, _n, _expand_pd, __RV_PD, 0x988 | __RV_W)
/* one lane in all, from a vector and from a register, and groups of them */
__RV_3S(A1, _o, _broadcastb_epi8, __RV_ALL(i, i, i, __mmask64, __mmask32, __mmask16), 0x978)
__RV_3S(A1, _o, _broadcastw_epi16, __RV_ALL(i, i, i, __mmask32, __mmask16, __mmask8), 0x979)
__RV_3S(A1, _o, _broadcastd_epi32, __RV_ALL(i, i, i, __mmask16, __mmask8, __mmask8), 0x958)
__RV_3S(A1, _o, _broadcastq_epi64, __RV_ALL(i, i, i, __mmask8, __mmask8, __mmask8), 0x959 | __RV_W)
__RV_3S(A1, _n, _broadcast_i32x2, __RV_ALL(i, i, i, __mmask16, __mmask8, __mmask8), 0x959)
__RV_3S(A1, _o, _broadcastss_ps, __RV_ALL(, , , __mmask16, __mmask8, __mmask8), 0x918)
__RV_2S(A1, _o, _broadcastsd_pd, __RV_ALL(d, d, d, __mmask8, __mmask8, __mmask8), 0x919 | __RV_W)
__RV_2S(A1, _n, _broadcast_f32x2, __RV_ALL(, , , __mmask16, __mmask8, __mmask8), 0x919)
#define __RV_SET1(N, T, K5, K2, K1, X)                             \
  __RV_A1(_o, _mm512, N, __m512i, T, T, K5, (X) | __RV_Z)          \
  __RV_A1(_o, _mm256, N, __m256i, T, T, K2, (X) | __RV_E | __RV_L) \
  __RV_A1(_o, _mm, N, __m128i, T, T, K1, (X) | __RV_E)
__RV_SET1(_set1_epi8, char, __mmask64, __mmask32, __mmask16, 0x97a)
__RV_SET1(_set1_epi16, short, __mmask32, __mmask16, __mmask8, 0x97b)
__RV_SET1(_set1_epi32, int, __mmask16, __mmask8, __mmask8, 0x97c)
__RV_SET1(_set1_epi64, long long, __mmask8, __mmask8, __mmask8, 0x97c | __RV_W)
#define __RV_GRP(P, N, R, A, K, X)               \
  __RV_F R P##N(A a) {                           \
    R b = __RV_X(R, 0, a);                       \
    return __RV_X(R, X, b, b);                   \
  }                                              \
  __RV_F R P##_mask##N(R s, K k, A a) {          \
    R b = __RV_X(R, 0, a);                       \
    return __RV_X(R, (X) | __RV_KM, b, b, s, k); \
  }                                              \
  __RV_F R P##_maskz##N(K k, A a) {              \
    R b = __RV_X(R, 0, a);                       \
    return __RV_X(R, (X) | __RV_KZ, b, b, k);    \
  }
__RV_GRP(_mm512, _broadcast_f32x4, __m512, __m128, __mmask16, 0xd23 | __RV_I(0) | __RV_Z)
__RV_GRP(_mm256, _broadcast_f32x4, __m256, __m128, __mmask8, 0xd23 | __RV_I(0) | __RV_E | __RV_L)
__RV_GRP(_mm512, _broadcast_f64x2, __m512d, __m128d, __mmask8, 0xd23 | __RV_I(0) | __RV_Z | __RV_W)
__RV_GRP(_mm256, _broadcast_f64x2, __m256d, __m128d, __mmask8, 0xd23 | __RV_I(0) | __RV_E | __RV_L | __RV_W)
__RV_GRP(_mm512, _broadcast_i32x4, __m512i, __m128i, __mmask16, 0xd43 | __RV_I(0) | __RV_Z)
__RV_GRP(_mm256, _broadcast_i32x4, __m256i, __m128i, __mmask8, 0xd43 | __RV_I(0) | __RV_E | __RV_L)
__RV_GRP(_mm512, _broadcast_i64x2, __m512i, __m128i, __mmask8, 0xd43 | __RV_I(0) | __RV_Z | __RV_W)
__RV_GRP(_mm256, _broadcast_i64x2, __m256i, __m128i, __mmask8, 0xd43 | __RV_I(0) | __RV_E | __RV_L | __RV_W)
__RV_GRP(_mm512, _broadcast_f32x8, __m512, __m256, __mmask16, 0xd23 | __RV_I(0x44) | __RV_Z)
__RV_GRP(_mm512, _broadcast_f64x4, __m512d, __m256d, __mmask8, 0xd23 | __RV_I(0x44) | __RV_Z | __RV_W)
__RV_GRP(_mm512, _broadcast_i32x8, __m512i, __m256i, __mmask16, 0xd43 | __RV_I(0x44) | __RV_Z)
__RV_GRP(_mm512, _broadcast_i64x4, __m512i, __m256i, __mmask8, 0xd43 | __RV_I(0x44) | __RV_Z | __RV_W)
/* parts */
#define __RV_EXT(P, N, R, A, K, X) __RV_A1I(_n, P, _extract##N, R, A, A, K, (X) | __RV_R)
__RV_EXT(_mm512, f32x4_ps, __m128, __m512, __mmask8, 0xd19 | __RV_Z)
__RV_EXT(_mm256, f32x4_ps, __m128, __m256, __mmask8, 0xd19 | __RV_E | __RV_L)
__RV_EXT(_mm512, f64x2_pd, __m128d, __m512d, __mmask8, 0xd19 | __RV_W | __RV_Z)
__RV_EXT(_mm256, f64x2_pd, __m128d, __m256d, __mmask8, 0xd19 | __RV_W | __RV_E | __RV_L)
__RV_EXT(_mm512, f32x8_ps, __m256, __m512, __mmask8, 0xd1b | __RV_Z)
__RV_EXT(_mm512, f64x4_pd, __m256d, __m512d, __mmask8, 0xd1b | __RV_W | __RV_Z)
__RV_EXT(_mm512, i32x4_epi32, __m128i, __m512i, __mmask8, 0xd39 | __RV_Z)
__RV_EXT(_mm256, i32x4_epi32, __m128i, __m256i, __mmask8, 0xd39 | __RV_E | __RV_L)
__RV_EXT(_mm512, i64x2_epi64, __m128i, __m512i, __mmask8, 0xd39 | __RV_W | __RV_Z)
__RV_EXT(_mm256, i64x2_epi64, __m128i, __m256i, __mmask8, 0xd39 | __RV_W | __RV_E | __RV_L)
__RV_EXT(_mm512, i32x8_epi32, __m256i, __m512i, __mmask8, 0xd3b | __RV_Z)
__RV_EXT(_mm512, i64x4_epi64, __m256i, __m512i, __mmask8, 0xd3b | __RV_W | __RV_Z)
#define __RV_INS(P, N, R, B, K, X) __RV_A2I(_n, P, _insert##N, R, R, B, K, X)
__RV_INS(_mm512, f32x4, __m512, __m128, __mmask16, 0xd18 | __RV_Z)
__RV_INS(_mm256, f32x4, __m256, __m128, __mmask8, 0xd18 | __RV_E | __RV_L)
__RV_INS(_mm512, f64x2, __m512d, __m128d, __mmask8, 0xd18 | __RV_W | __RV_Z)
__RV_INS(_mm256, f64x2, __m256d, __m128d, __mmask8, 0xd18 | __RV_W | __RV_E | __RV_L)
__RV_INS(_mm512, f32x8, __m512, __m256, __mmask16, 0xd1a | __RV_Z)
__RV_INS(_mm512, f64x4, __m512d, __m256d, __mmask8, 0xd1a | __RV_W | __RV_Z)
__RV_INS(_mm512, i32x4, __m512i, __m128i, __mmask16, 0xd38 | __RV_Z)
__RV_INS(_mm256, i32x4, __m256i, __m128i, __mmask8, 0xd38 | __RV_E | __RV_L)
__RV_INS(_mm512, i64x2, __m512i, __m128i, __mmask8, 0xd38 | __RV_W | __RV_Z)
__RV_INS(_mm256, i64x2, __m256i, __m128i, __mmask8, 0xd38 | __RV_W | __RV_E | __RV_L)
__RV_INS(_mm512, i32x8, __m512i, __m256i, __mmask16, 0xd3a | __RV_Z)
__RV_INS(_mm512, i64x4, __m512i, __m256i, __mmask8, 0xd3a | __RV_W | __RV_Z)

/* compares and tests, whose results are masks */
__RV_3S(KC, _n, _epi8_mask, __RV_B, 0xd3f)
__RV_3S(KC, _n, _epu8_mask, __RV_B, 0xd3e)
__RV_3S(KC, _n, _epi16_mask, __RV_H, 0xd3f | __RV_W)
__RV_3S(KC, _n, _epu16_mask, __RV_H, 0xd3e | __RV_W)
__RV_3S(KC, _n, _epi32_mask, __RV_D, 0xd1f)
__RV_3S(KC, _n, _epu32_mask, __RV_D, 0xd1e)
__RV_3S(KC, _n, _epi64_mask, __RV_Q, 0xd1f | __RV_W)
__RV_3S(KC, _n, _epu64_mask, __RV_Q, 0xd1e | __RV_W)
__RV_3S(KI, _n, _cmp_ps_mask, __RV_PS, 0x4c2)
__RV_3S(KI, _n, _cmp_pd_mask, __RV_PD, 0x5c2 | __RV_W)
#define __RV_FC(N, I)                                                                             \
  __RV_K2(_n, _mm512, N##_ps_mask, __m512, __m512, __m512, __mmask16, 0x4c2 | __RV_Z | __RV_I(I)) \
  __RV_K2(_n, _mm512, N##_pd_mask, __m512d, __m512d, __m512d, __mmask8, 0x5c2 | __RV_W | __RV_Z | __RV_I(I))
__RV_FC(_cmpeq, 0)
__RV_FC(_cmplt, 1)
__RV_FC(_cmple, 2)
__RV_FC(_cmpunord, 3)
__RV_FC(_cmpneq, 4)
__RV_FC(_cmpnlt, 5)
__RV_FC(_cmpnle, 6)
__RV_FC(_cmpord, 7)
__RV_3S(K2, _n, _test_epi8_mask, __RV_B, 0x926)
__RV_3S(K2, _n, _test_epi16_mask, __RV_H, 0x926 | __RV_W)
__RV_3S(K2, _n, _test_epi32_mask, __RV_D, 0x927)
__RV_3S(K2, _n, _test_epi64_mask, __RV_Q, 0x927 | __RV_W)
__RV_3S(K2, _n, _testn_epi8_mask, __RV_B, 0xa26)
__RV_3S(K2, _n, _testn_epi16_mask, __RV_H, 0xa26 | __RV_W)
__RV_3S(K2, _n, _testn_epi32_mask, __RV_D, 0xa27)
__RV_3S(K2, _n, _testn_epi64_mask, __RV_Q, 0xa27 | __RV_W)
__RV_3S(K2, _n, _bitshuffle_epi64_mask, __RV_B, 0x98f)
__RV_3S(K1, _n, _movepi8_mask, __RV_B, 0xa29)
__RV_3S(K1, _n, _movepi16_mask, __RV_H, 0xa29 | __RV_W)
__RV_3S(K1, _n, _movepi32_mask, __RV_D, 0xa39)
__RV_3S(K1, _n, _movepi64_mask, __RV_Q, 0xa39 | __RV_W)
__RV_3S(K1I, _n, _fpclass_ps_mask, __RV_PS, 0xd66)
__RV_3S(K1I, _n, _fpclass_pd_mask, __RV_PD, 0xd66 | __RV_W)
#define __RV_AU(O, P, N, R, A, B, K, X) \
  __RV_F R P##N(K k) { return __RV_X(R, (X) | __RV_1 | __RV_KU, k); }
__RV_3S(AU, _n, _movm_epi8, __RV_B, 0xa28)
__RV_3S(AU, _n, _movm_epi16, __RV_H, 0xa28 | __RV_W)
__RV_3S(AU, _n, _movm_epi32, __RV_D, 0xa38)
__RV_3S(AU, _n, _movm_epi64, __RV_Q, 0xa38 | __RV_W)
__RV_3S(AU, _n, _broadcastmb_epi64, __RV_Q, 0xa2a | __RV_W)
__RV_AU(_n, _mm512, _broadcastmw_epi32, __m512i, , , __mmask16, 0xa3a | __RV_Z)
__RV_AU(_n, _mm256, _broadcastmw_epi32, __m256i, , , __mmask16, 0xa3a | __RV_E | __RV_L)
__RV_AU(_n, _mm, _broadcastmw_epi32, __m128i, , , __mmask16, 0xa3a | __RV_E)

/* conversions */
__RV_3S(A1, _o, _cvtepi8_epi16, __RV_UP(i, i, __mmask32, __mmask16, __mmask8), 0x920)
__RV_3S(A1, _o, _cvtepi8_epi32, __RV_ALL(i, i, i, __mmask16, __mmask8, __mmask8), 0x921)
__RV_3S(A1, _o, _cvtepi8_epi64, __RV_ALL(i, i, i, __mmask8, __mmask8, __mmask8), 0x922)
__RV_3S(A1, _o, _cvtepi16_epi32, __RV_UP(i, i, __mmask16, __mmask8, __mmask8), 0x923)
__RV_3S(A1, _o, _cvtepi16_epi64, __RV_ALL(i, i, i, __mmask8, __mmask8, __mmask8), 0x924)
__RV_3S(A1, _o, _cvtepi32_epi64, __RV_UP(i, i, __mmask8, __mmask8, __mmask8), 0x925)
__RV_3S(A1, _o, _cvtepu8_epi16, __RV_UP(i, i, __mmask32, __mmask16, __mmask8), 0x930)
__RV_3S(A1, _o, _cvtepu8_epi32, __RV_ALL(i, i, i, __mmask16, __mmask8, __mmask8), 0x931)
__RV_3S(A1, _o, _cvtepu8_epi64, __RV_ALL(i, i, i, __mmask8, __mmask8, __mmask8), 0x932)
__RV_3S(A1, _o, _cvtepu16_epi32, __RV_UP(i, i, __mmask16, __mmask8, __mmask8), 0x933)
__RV_3S(A1, _o, _cvtepu16_epi64, __RV_ALL(i, i, i, __mmask8, __mmask8, __mmask8), 0x934)
__RV_3S(A1, _o, _cvtepu32_epi64, __RV_UP(i, i, __mmask8, __mmask8, __mmask8), 0x935)
/* to fewer bits: the low ones, and saturated from signed and from unsigned lanes */
#define __RV_NRW(F, T, S, X)                                      \
  __RV_3S(A1, _n, _cvtepi##F##_epi##T, S, 0xa30 | (X) | __RV_R)   \
  __RV_3S(A1, _n, _cvtsepi##F##_epi##T, S, 0xa20 | (X) | __RV_R)  \
  __RV_3S(A1, _n, _cvtusepi##F##_epi##T, S, 0xa10 | (X) | __RV_R) \
  __RV_3S(AS, _n, _cvtepi##F##_storeu_epi##T, S, 0xa30 | (X))     \
  __RV_3S(AS, _n, _cvtsepi##F##_storeu_epi##T, S, 0xa20 | (X))    \
  __RV_3S(AS, _n, _cvtusepi##F##_storeu_epi##T, S, 0xa10 | (X))
__RV_NRW(16, 8, __RV_DN(i, i, __mmask32, __mmask16, __mmask8), 0)
__RV_NRW(32, 8, __RV_DN4(i, i, __mmask16, __mmask8, __mmask8), 1)
__RV_NRW(64, 8, __RV_DN4(i, i, __mmask8, __mmask8, __mmask8), 2)
__RV_NRW(32, 16, __RV_DN(i, i, __mmask16, __mmask8, __mmask8), 3)
__RV_NRW(64, 16, __RV_DN4(i, i, __mmask8, __mmask8, __mmask8), 4)
__RV_NRW(64, 32, __RV_DN(i, i, __mmask8, __mmask8, __mmask8), 5)
#define __RV_IS(K) __RV_S(i, , , K, __mmask8, __mmask8)
#define __RV_SI(K) __RV_S(, i, i, K, __mmask8, __mmask8)
__RV_3S(A1, _o, _cvtps_epi32, __RV_IS(__mmask16), 0x55b)
__RV_3S(A1, _o, _cvttps_epi32, __RV_IS(__mmask16), 0x65b)
__RV_3S(A1, _n, _cvtps_epu32, __RV_IS(__mmask16), 0x479)
__RV_3S(A1, _n, _cvttps_epu32, __RV_IS(__mmask16), 0x478)
__RV_3S(A1, _o, _cvtepi32_ps, __RV_SI(__mmask16), 0x45b)
__RV_3S(A1, _n, _cvtepu32_ps, __RV_SI(__mmask16), 0x77a)
#define __RV_ID __RV_S(i, d, d, __mmask8, __mmask8, __mmask8)
#define __RV_DI __RV_S(d, i, i, __mmask8, __mmask8, __mmask8)
__RV_3S(A1, _n, _cvtpd_epi64, __RV_ID, 0x57b | __RV_W)
__RV_3S(A1, _n, _cvttpd_epi64, __RV_ID, 0x57a | __RV_W)
__RV_3S(A1, _n, _cvtpd_epu64, __RV_ID, 0x579 | __RV_W)
__RV_3S(A1, _n, _cvttpd_epu64, __RV_ID, 0x578 | __RV_W)
__RV_3S(A1, _n, _cvtepi64_pd, __RV_DI, 0x6e6 | __RV_W)
__RV_3S(A1, _n, _cvtepu64_pd, __RV_DI, 0x67a | __RV_W)
#define __RV_UP8(R, A) __RV_UP(R, A, __mmask8, __mmask8, __mmask8)
#define __RV_DN8(R, A) __RV_DN(R, A, __mmask8, __mmask8, __mmask8)
__RV_3S(A1, _n, _cvtps_epi64, __RV_UP8(i, ), 0x57b)
__RV_3S(A1, _n, _cvttps_epi64, __RV_UP8(i, ), 0x57a)
__RV_3S(A1, _n, _cvtps_epu64, __RV_UP8(i, ), 0x579)
__RV_3S(A1, _n, _cvttps_epu64, __RV_UP8(i, ), 0x578)
__RV_3S(A1, _o, _cvtps_pd, __RV_UP8(d, ), 0x45a)
__RV_3S(A1, _o, _cvtepi32_pd, __RV_UP8(d, i), 0x6e6)
__RV_3S(A1, _n, _cvtepu32_pd, __RV_UP8(d, i), 0x67a)
__RV_3S(A1, _n, _cvtepi64_ps, __RV_DN8(, i), 0x45b | __RV_W)
__RV_3S(A1, _n, _cvtepu64_ps, __RV_DN8(, i), 0x77a | __RV_W)
__RV_3S(A1, _o, _cvtpd_ps, __RV_DN8(, d), 0x55a | __RV_W)
__RV_3S(A1, _o, _cvtpd_epi32, __RV_DN8(i, d), 0x7e6 | __RV_W)
__RV_3S(A1, _o, _cvttpd_epi32, __RV_DN8(i, d), 0x5e6 | __RV_W)
__RV_3S(A1, _n, _cvtpd_epu32, __RV_DN8(i, d), 0x479 | __RV_W)
__RV_3S(A1, _n, _cvttpd_epu32, __RV_DN8(i, d), 0x478 | __RV_W)
__RV_3S(A1, _o, _cvtph_ps, __RV_UP(, i, __mmask16, __mmask8, __mmask8), 0x913)
__RV_3S(A1I, _o, _cvtps_ph, __RV_DN(i, , __mmask16, __mmask8, __mmask8), 0xd1d | __RV_R)

/* floating point: exponents, mantissas, approximations, rounding */
__RV_SD(A1, _n, _getexp, 0x942)
__RV_SD(A1, _n, _rcp14, 0x94c)
__RV_SD(A1, _n, _rsqrt14, 0x94e)
__RV_SD(A2, _n, _scalef, 0x92c)
__RV_3S(A1I, _n, _roundscale_ps, __RV_PS, 0xd08)
__RV_3S(A1I, _n, _roundscale_pd, __RV_PD, 0xd09 | __RV_W)
__RV_SD(A1I, _n, _reduce, 0xd56)
__RV_SD(A2I, _n, _range, 0xd50)
#define __RV_GM(O, P, N, R, A, B, K, X)                                                                                                                                          \
  __RV_F R P##N(A a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_1 | __RV_C1, a, (int)g << 2 | (int)n); }                                  \
  __RV_F R P##_mask##N(R s, K k, A a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_1 | __RV_KM | __RV_C1, a, s, k, (int)g << 2 | (int)n); } \
  __RV_F R P##_maskz##N(K k, A a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_1 | __RV_KZ | __RV_C1, a, k, (int)g << 2 | (int)n); }
__RV_SD(GM, _n, _getmant, 0xd26)
__RV_3S(A3I, _n, _fixupimm_ps, __RV_PSI, 0xd54)
__RV_3S(A3I, _n, _fixupimm_pd, __RV_PDI, 0xd54 | __RV_W)
#define _mm512_floor_ps(a) _mm512_roundscale_ps(a, 1)
#define _mm512_floor_pd(a) _mm512_roundscale_pd(a, 1)
#define _mm512_ceil_ps(a) _mm512_roundscale_ps(a, 2)
#define _mm512_ceil_pd(a) _mm512_roundscale_pd(a, 2)
#define _mm512_mask_floor_ps(s, k, a) _mm512_mask_roundscale_ps(s, k, a, 1)
#define _mm512_mask_floor_pd(s, k, a) _mm512_mask_roundscale_pd(s, k, a, 1)
#define _mm512_mask_ceil_ps(s, k, a) _mm512_mask_roundscale_ps(s, k, a, 2)
#define _mm512_mask_ceil_pd(s, k, a) _mm512_mask_roundscale_pd(s, k, a, 2)
__RV_F __m512 _mm512_abs_ps(__m512 a) { return (__m512)((__v16su)a & 0x7fffffffu); }
__RV_F __m512d _mm512_abs_pd(__m512d a) { return (__m512d)((__v8du)a & 0x7fffffffffffffffull); }
__RV_F __m512 _mm512_mask_abs_ps(__m512 s, __mmask16 k, __m512 a) { return _mm512_mask_mov_ps(s, k, _mm512_abs_ps(a)); }
__RV_F __m512d _mm512_mask_abs_pd(__m512d s, __mmask8 k, __m512d a) { return _mm512_mask_mov_pd(s, k, _mm512_abs_pd(a)); }

/* of the lowest lane, the others from a */
#define __RV_SS(M, N, X)                                                    \
  __RV_##M(_n, _mm, N##_ss, __m128, __m128, __m128, __mmask8, (X) | __RV_E) \
      __RV_##M(_n, _mm, N##_sd, __m128d, __m128d, __m128d, __mmask8, (X) | __RV_E | __RV_W)
#define __RV_SS1(N, X)                                                             \
  __RV_A2(_o, _mm, N##_ss, __m128, __m128, __m128, __mmask8, 0x600 | (X) | __RV_E) \
  __RV_A2(_o, _mm, N##_sd, __m128d, __m128d, __m128d, __mmask8, 0x700 | (X) | __RV_E | __RV_W)
__RV_SS1(_add, 0x58)
__RV_SS1(_sub, 0x5c)
__RV_SS1(_mul, 0x59)
__RV_SS1(_div, 0x5e)
__RV_SS1(_min, 0x5d)
__RV_SS1(_max, 0x5f)
__RV_SS1(_sqrt, 0x51)
__RV_SS1(_move, 0x10)
__RV_SS(A2, _scalef, 0x92d)
__RV_SS(A2, _getexp, 0x943)
__RV_SS(A2, _rcp14, 0x94d)
__RV_SS(A2, _rsqrt14, 0x94f)
__RV_SS(A2I, _range, 0xd51)
__RV_SS(A2I, _reduce, 0xd57)
__RV_A2I(_n, _mm, _roundscale_ss, __m128, __m128, __m128, __mmask8, 0xd0a | __RV_E)
__RV_A2I(_n, _mm, _roundscale_sd, __m128d, __m128d, __m128d, __mmask8, 0xd0b | __RV_E | __RV_W)
__RV_A3I(_n, _mm, _fixupimm_ss, __m128, __m128, __m128i, __mmask8, 0xd55 | __RV_E)
__RV_A3I(_n, _mm, _fixupimm_sd, __m128d, __m128d, __m128i, __mmask8, 0xd55 | __RV_E | __RV_W)
__RV_K1I(_n, _mm, _fpclass_ss_mask, , __m128, , __mmask8, 0xd67 | __RV_E)
__RV_K1I(_n, _mm, _fpclass_sd_mask, , __m128d, , __mmask8, 0xd67 | __RV_E | __RV_W)
__RV_KI(_n, _mm, _cmp_ss_mask, , __m128, __m128, __mmask8, 0x6c2 | __RV_E)
__RV_KI(_n, _mm, _cmp_sd_mask, , __m128d, __m128d, __mmask8, 0x7c2 | __RV_E | __RV_W)
__RV_A2(_o, _mm, _cvtsd_ss, __m128, __m128, __m128d, __mmask8, 0x75a | __RV_E | __RV_W)
__RV_A2(_o, _mm, _cvtss_sd, __m128d, __m128d, __m128, __mmask8, 0x65a | __RV_E)
#define __RV_GMS(N, R, X)                                                                                                                                                              \
  __RV_F R _mm##N(R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_C1, a, b, (int)g << 2 | (int)n); }                                       \
  __RV_F R _mm_mask##N(R s, __mmask8 k, R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_KM | __RV_C1, a, b, s, k, (int)g << 2 | (int)n); } \
  __RV_F R _mm_maskz##N(__mmask8 k, R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g) { return __RV_X(R, (X) | __RV_KZ | __RV_C1, a, b, k, (int)g << 2 | (int)n); }
__RV_GMS(_getmant_ss, __m128, 0xd27 | __RV_E)
__RV_GMS(_getmant_sd, __m128d, 0xd27 | __RV_E | __RV_W)
#define __RV_FMS(N, X)                                                                         \
  __RV_A3(_o, _mm, N##_ss, __m128, __m128, __m128, __mmask8, 0x900 | (X) | __RV_E)             \
  __RV_FM3(_mm, N##_ss, __m128, __mmask8, 0x910 + (X) | __RV_E)                                \
  __RV_A3(_o, _mm, N##_sd, __m128d, __m128d, __m128d, __mmask8, 0x900 | (X) | __RV_E | __RV_W) \
  __RV_FM3(_mm, N##_sd, __m128d, __mmask8, 0x910 + (X) | __RV_E | __RV_W)
__RV_FMS(_fmadd, 0xa9)
__RV_FMS(_fmsub, 0xab)
__RV_FMS(_fnmadd, 0xad)
__RV_FMS(_fnmsub, 0xaf)
__RV_F1(unsigned, _mm_cvtss_u32, __m128, 0x679 | __RV_E)
__RV_F1(unsigned, _mm_cvttss_u32, __m128, 0x678 | __RV_E)
__RV_F1(unsigned, _mm_cvtsd_u32, __m128d, 0x779 | __RV_E)
__RV_F1(unsigned, _mm_cvttsd_u32, __m128d, 0x778 | __RV_E)
__RV_F __m128 _mm_cvtu32_ss(__m128 a, unsigned b) { return __RV_X(__m128, 0x67b | __RV_E, a, b); }
__RV_F __m128d _mm_cvtu32_sd(__m128d a, unsigned b) { return __RV_X(__m128d, 0x77b | __RV_E, a, b); }
#define _mm_cvti32_ss _mm_cvtsi32_ss
#define _mm_cvti32_sd _mm_cvtsi32_sd
#define _mm_cvtss_i32 _mm_cvtss_si32
#define _mm_cvttss_i32 _mm_cvttss_si32
#define _mm_cvtsd_i32 _mm_cvtsd_si32
#define _mm_cvttsd_i32 _mm_cvttsd_si32
#ifdef __x86_64__
__RV_F1(unsigned long long, _mm_cvtss_u64, __m128, 0x679 | __RV_E | __RV_W)
__RV_F1(unsigned long long, _mm_cvttss_u64, __m128, 0x678 | __RV_E | __RV_W)
__RV_F1(unsigned long long, _mm_cvtsd_u64, __m128d, 0x779 | __RV_E | __RV_W)
__RV_F1(unsigned long long, _mm_cvttsd_u64, __m128d, 0x778 | __RV_E | __RV_W)
__RV_F __m128 _mm_cvtu64_ss(__m128 a, unsigned long long b) { return __RV_X(__m128, 0x67b | __RV_E | __RV_W, a, b); }
__RV_F __m128d _mm_cvtu64_sd(__m128d a, unsigned long long b) { return __RV_X(__m128d, 0x77b | __RV_E | __RV_W, a, b); }
#define _mm_cvti64_ss _mm_cvtsi64_ss
#define _mm_cvti64_sd _mm_cvtsi64_sd
#define _mm_cvtss_i64 _mm_cvtss_si64
#define _mm_cvttss_i64 _mm_cvttss_si64
#define _mm_cvtsd_i64 _mm_cvtsd_si64
#define _mm_cvttsd_i64 _mm_cvttsd_si64
#endif

/* with a rounding (_MM_FROUND_*) of their own, or without exceptions */
#define __RV_R1(P, N, R, A, K, X)                                                                                \
  __RV_F R P##N(A a, int r) { return __RV_X(R, (X) | __RV_1 | __RV_RC, a, r); }                                  \
  __RV_F R P##_mask##N(R s, K k, A a, int r) { return __RV_X(R, (X) | __RV_1 | __RV_KM | __RV_RC, a, s, k, r); } \
  __RV_F R P##_maskz##N(K k, A a, int r) { return __RV_X(R, (X) | __RV_1 | __RV_KZ | __RV_RC, a, k, r); }
#define __RV_R1I(P, N, R, A, K, X)                                                                                         \
  __RV_F R P##N(A a, int i, int r) { return __RV_X(R, (X) | __RV_1 | __RV_C2, a, i, r); }                                  \
  __RV_F R P##_mask##N(R s, K k, A a, int i, int r) { return __RV_X(R, (X) | __RV_1 | __RV_KM | __RV_C2, a, s, k, i, r); } \
  __RV_F R P##_maskz##N(K k, A a, int i, int r) { return __RV_X(R, (X) | __RV_1 | __RV_KZ | __RV_C2, a, k, i, r); }
#define __RV_R2(P, N, R, B, K, X)                                                                               \
  __RV_F R P##N(R a, B b, int r) { return __RV_X(R, (X) | __RV_RC, a, b, r); }                                  \
  __RV_F R P##_mask##N(R s, K k, R a, B b, int r) { return __RV_X(R, (X) | __RV_KM | __RV_RC, a, b, s, k, r); } \
  __RV_F R P##_maskz##N(K k, R a, B b, int r) { return __RV_X(R, (X) | __RV_KZ | __RV_RC, a, b, k, r); }
#define __RV_R2I(P, N, R, B, K, X)                                                                                        \
  __RV_F R P##N(R a, B b, int i, int r) { return __RV_X(R, (X) | __RV_C2, a, b, i, r); }                                  \
  __RV_F R P##_mask##N(R s, K k, R a, B b, int i, int r) { return __RV_X(R, (X) | __RV_KM | __RV_C2, a, b, s, k, i, r); } \
  __RV_F R P##_maskz##N(K k, R a, B b, int i, int r) { return __RV_X(R, (X) | __RV_KZ | __RV_C2, a, b, k, i, r); }
#define __RV_R3I(P, N, R, B, K, X)                                                                                                 \
  __RV_F R P##N(R a, R b, B c, int i, int r) { return __RV_X(R, (X) | __RV_T | __RV_C2, a, b, c, i, r); }                          \
  __RV_F R P##_mask##N(R a, K k, R b, B c, int i, int r) { return __RV_X(R, (X) | __RV_T | __RV_KK | __RV_C2, a, b, c, k, i, r); } \
  __RV_F R P##_maskz##N(K k, R a, R b, B c, int i, int r) { return __RV_X(R, (X) | __RV_T | __RV_KZ | __RV_C2, a, b, c, k, i, r); }
#define __RV_RF(P, N, R, K, X)                                                                                                    \
  __RV_F R P##N(R a, R b, R c, int r) { return __RV_X(R, 0x900 | (X) | __RV_T | __RV_RC, a, b, c, r); }                           \
  __RV_F R P##_mask##N(R a, K k, R b, R c, int r) { return __RV_X(R, 0x900 | (X) | __RV_T | __RV_KK | __RV_RC, a, b, c, k, r); }  \
  __RV_F R P##_maskz##N(K k, R a, R b, R c, int r) { return __RV_X(R, 0x900 | (X) | __RV_T | __RV_KZ | __RV_RC, a, b, c, k, r); } \
  __RV_F R P##_mask3##N(R a, R b, R c, K k, int r) { return __RV_X(R, 0x910 + (X) | __RV_T | __RV_KK | __RV_RC, c, a, b, k, r); }
/* packed and of the lowest lane */
#define __RV_RB(N, X, F)                                                                   \
  __RV_R2(_mm512, N##_ps, __m512, __m512, __mmask16, 0x400 | (X) | __RV_Z | (F))           \
  __RV_R2(_mm512, N##_pd, __m512d, __m512d, __mmask8, 0x500 | (X) | __RV_Z | __RV_W | (F)) \
  __RV_R2(_mm, N##_ss, __m128, __m128, __mmask8, 0x600 | (X) | __RV_E | (F))               \
  __RV_R2(_mm, N##_sd, __m128d, __m128d, __mmask8, 0x700 | (X) | __RV_E | __RV_W | (F))
__RV_RB(_add_round, 0x58, 0)
__RV_RB(_sub_round, 0x5c, 0)
__RV_RB(_mul_round, 0x59, 0)
__RV_RB(_div_round, 0x5e, 0)
__RV_RB(_min_round, 0x5d, __RV_SA)
__RV_RB(_max_round, 0x5f, __RV_SA)
__RV_R1(_mm512, _sqrt_round_ps, __m512, __m512, __mmask16, 0x451 | __RV_Z)
__RV_R1(_mm512, _sqrt_round_pd, __m512d, __m512d, __mmask8, 0x551 | __RV_Z | __RV_W)
__RV_R2(_mm, _sqrt_round_ss, __m128, __m128, __mmask8, 0x651 | __RV_E)
__RV_R2(_mm, _sqrt_round_sd, __m128d, __m128d, __mmask8, 0x751 | __RV_E | __RV_W)
__RV_R2(_mm512, _scalef_round_ps, __m512, __m512, __mmask16, 0x92c | __RV_Z)
__RV_R2(_mm512, _scalef_round_pd, __m512d, __m512d, __mmask8, 0x92c | __RV_Z | __RV_W)
__RV_R2(_mm, _scalef_round_ss, __m128, __m128, __mmask8, 0x92d | __RV_E)
__RV_R2(_mm, _scalef_round_sd, __m128d, __m128d, __mmask8, 0x92d | __RV_E | __RV_W)
__RV_R1(_mm512, _getexp_round_ps, __m512, __m512, __mmask16, 0x942 | __RV_Z | __RV_SA)
__RV_R1(_mm512, _getexp_round_pd, __m512d, __m512d, __mmask8, 0x942 | __RV_Z | __RV_W | __RV_SA)
__RV_R2(_mm, _getexp_round_ss, __m128, __m128, __mmask8, 0x943 | __RV_E | __RV_SA)
__RV_R2(_mm, _getexp_round_sd, __m128d, __m128d, __mmask8, 0x943 | __RV_E | __RV_W | __RV_SA)
__RV_R1I(_mm512, _roundscale_round_ps, __m512, __m512, __mmask16, 0xd08 | __RV_Z | __RV_SA)
__RV_R1I(_mm512, _roundscale_round_pd, __m512d, __m512d, __mmask8, 0xd09 | __RV_Z | __RV_W | __RV_SA)
__RV_R2I(_mm, _roundscale_round_ss, __m128, __m128, __mmask8, 0xd0a | __RV_E | __RV_SA)
__RV_R2I(_mm, _roundscale_round_sd, __m128d, __m128d, __mmask8, 0xd0b | __RV_E | __RV_W | __RV_SA)
__RV_R1I(_mm512, _reduce_round_ps, __m512, __m512, __mmask16, 0xd56 | __RV_Z | __RV_SA)
__RV_R1I(_mm512, _reduce_round_pd, __m512d, __m512d, __mmask8, 0xd56 | __RV_Z | __RV_W | __RV_SA)
__RV_R2I(_mm, _reduce_round_ss, __m128, __m128, __mmask8, 0xd57 | __RV_E | __RV_SA)
__RV_R2I(_mm, _reduce_round_sd, __m128d, __m128d, __mmask8, 0xd57 | __RV_E | __RV_W | __RV_SA)
__RV_R2I(_mm512, _range_round_ps, __m512, __m512, __mmask16, 0xd50 | __RV_Z | __RV_SA)
__RV_R2I(_mm512, _range_round_pd, __m512d, __m512d, __mmask8, 0xd50 | __RV_Z | __RV_W | __RV_SA)
__RV_R2I(_mm, _range_round_ss, __m128, __m128, __mmask8, 0xd51 | __RV_E | __RV_SA)
__RV_R2I(_mm, _range_round_sd, __m128d, __m128d, __mmask8, 0xd51 | __RV_E | __RV_W | __RV_SA)
__RV_R3I(_mm512, _fixupimm_round_ps, __m512, __m512i, __mmask16, 0xd54 | __RV_Z | __RV_SA)
__RV_R3I(_mm512, _fixupimm_round_pd, __m512d, __m512i, __mmask8, 0xd54 | __RV_Z | __RV_W | __RV_SA)
__RV_R3I(_mm, _fixupimm_round_ss, __m128, __m128i, __mmask8, 0xd55 | __RV_E | __RV_SA)
__RV_R3I(_mm, _fixupimm_round_sd, __m128d, __m128i, __mmask8, 0xd55 | __RV_E | __RV_W | __RV_SA)
#define __RV_RFM(N, X)                                     \
  __RV_RF(_mm512, N##_ps, __m512, __mmask16, (X) | __RV_Z) \
  __RV_RF(_mm512, N##_pd, __m512d, __mmask8, (X) | __RV_Z | __RV_W)
#define __RV_RFS(N, X)                                 \
  __RV_RF(_mm, N##_ss, __m128, __mmask8, (X) | __RV_E) \
  __RV_RF(_mm, N##_sd, __m128d, __mmask8, (X) | __RV_E | __RV_W)
__RV_RFM(_fmadd_round, 0xa8)
__RV_RFM(_fmsub_round, 0xaa)
__RV_RFM(_fnmadd_round, 0xac)
__RV_RFM(_fnmsub_round, 0xae)
__RV_RFM(_fmaddsub_round, 0xa6)
__RV_RFM(_fmsubadd_round, 0xa7)
__RV_RFS(_fmadd_round, 0xa9)
__RV_RFS(_fmsub_round, 0xab)
__RV_RFS(_fnmadd_round, 0xad)
__RV_RFS(_fnmsub_round, 0xaf)
#define __RV_RG(P, N, R, K, X)                                                                                                                            \
  __RV_F R P##N(R a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) { return __RV_X(R, (X) | __RV_1 | __RV_C2, a, (int)g << 2 | (int)n, r); } \
  __RV_F R P##_mask##N(R s, K k, R a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) {                                                        \
    return __RV_X(R, (X) | __RV_1 | __RV_KM | __RV_C2, a, s, k, (int)g << 2 | (int)n, r);                                                                 \
  }                                                                                                                                                       \
  __RV_F R P##_maskz##N(K k, R a, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) {                                                            \
    return __RV_X(R, (X) | __RV_1 | __RV_KZ | __RV_C2, a, k, (int)g << 2 | (int)n, r);                                                                    \
  }
__RV_RG(_mm512, _getmant_round_ps, __m512, __mmask16, 0xd26 | __RV_Z | __RV_SA)
__RV_RG(_mm512, _getmant_round_pd, __m512d, __mmask8, 0xd26 | __RV_Z | __RV_W | __RV_SA)
#define __RV_RGS(N, R, X)                                                                                                                                  \
  __RV_F R _mm##N(R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) { return __RV_X(R, (X) | __RV_C2, a, b, (int)g << 2 | (int)n, r); } \
  __RV_F R _mm_mask##N(R s, __mmask8 k, R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) {                                             \
    return __RV_X(R, (X) | __RV_KM | __RV_C2, a, b, s, k, (int)g << 2 | (int)n, r);                                                                        \
  }                                                                                                                                                        \
  __RV_F R _mm_maskz##N(__mmask8 k, R a, R b, _MM_MANTISSA_NORM_ENUM n, _MM_MANTISSA_SIGN_ENUM g, int r) {                                                 \
    return __RV_X(R, (X) | __RV_KZ | __RV_C2, a, b, k, (int)g << 2 | (int)n, r);                                                                           \
  }
__RV_RGS(_getmant_round_ss, __m128, 0xd27 | __RV_E | __RV_SA)
__RV_RGS(_getmant_round_sd, __m128d, 0xd27 | __RV_E | __RV_W | __RV_SA)
#define __RV_RK(P, N, A, K, X)                                                                               \
  __RV_F K P##N(A a, A b, int i, int r) { return __RV_X(K, (X) | __RV_KD | __RV_SA | __RV_C2, a, b, i, r); } \
  __RV_F K P##_mask##N(K k, A a, A b, int i, int r) { return __RV_X(K, (X) | __RV_KD | __RV_KK | __RV_SA | __RV_C2, a, b, k, i, r); }
__RV_RK(_mm512, _cmp_round_ps_mask, __m512, __mmask16, 0x4c2 | __RV_Z)
__RV_RK(_mm512, _cmp_round_pd_mask, __m512d, __mmask8, 0x5c2 | __RV_Z | __RV_W)
__RV_RK(_mm, _cmp_round_ss_mask, __m128, __mmask8, 0x6c2 | __RV_E)
__RV_RK(_mm, _cmp_round_sd_mask, __m128d, __mmask8, 0x7c2 | __RV_E | __RV_W)
__RV_R1(_mm512, _cvt_roundps_epi32, __m512i, __m512, __mmask16, 0x55b | __RV_Z)
__RV_R1(_mm512, _cvtt_roundps_epi32, __m512i, __m512, __mmask16, 0x65b | __RV_Z | __RV_SA)
__RV_R1(_mm512, _cvt_roundps_epu32, __m512i, __m512, __mmask16, 0x479 | __RV_Z)
__RV_R1(_mm512, _cvtt_roundps_epu32, __m512i, __m512, __mmask16, 0x478 | __RV_Z | __RV_SA)
__RV_R1(_mm512, _cvt_roundepi32_ps, __m512, __m512i, __mmask16, 0x45b | __RV_Z)
__RV_R1(_mm512, _cvt_roundepu32_ps, __m512, __m512i, __mmask16, 0x77a | __RV_Z)
__RV_R1(_mm512, _cvt_roundpd_epi64, __m512i, __m512d, __mmask8, 0x57b | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvtt_roundpd_epi64, __m512i, __m512d, __mmask8, 0x57a | __RV_Z | __RV_W | __RV_SA)
__RV_R1(_mm512, _cvt_roundpd_epu64, __m512i, __m512d, __mmask8, 0x579 | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvtt_roundpd_epu64, __m512i, __m512d, __mmask8, 0x578 | __RV_Z | __RV_W | __RV_SA)
__RV_R1(_mm512, _cvt_roundepi64_pd, __m512d, __m512i, __mmask8, 0x6e6 | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvt_roundepu64_pd, __m512d, __m512i, __mmask8, 0x67a | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvt_roundps_epi64, __m512i, __m256, __mmask8, 0x57b | __RV_Z)
__RV_R1(_mm512, _cvtt_roundps_epi64, __m512i, __m256, __mmask8, 0x57a | __RV_Z | __RV_SA)
__RV_R1(_mm512, _cvt_roundps_epu64, __m512i, __m256, __mmask8, 0x579 | __RV_Z)
__RV_R1(_mm512, _cvtt_roundps_epu64, __m512i, __m256, __mmask8, 0x578 | __RV_Z | __RV_SA)
__RV_R1(_mm512, _cvt_roundps_pd, __m512d, __m256, __mmask8, 0x45a | __RV_Z | __RV_SA)
__RV_R1(_mm512, _cvt_roundepi64_ps, __m256, __m512i, __mmask8, 0x45b | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvt_roundepu64_ps, __m256, __m512i, __mmask8, 0x77a | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvt_roundpd_ps, __m256, __m512d, __mmask8, 0x55a | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvt_roundpd_epi32, __m256i, __m512d, __mmask8, 0x7e6 | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvtt_roundpd_epi32, __m256i, __m512d, __mmask8, 0x5e6 | __RV_Z | __RV_W | __RV_SA)
__RV_R1(_mm512, _cvt_roundpd_epu32, __m256i, __m512d, __mmask8, 0x479 | __RV_Z | __RV_W)
__RV_R1(_mm512, _cvtt_roundpd_epu32, __m256i, __m512d, __mmask8, 0x478 | __RV_Z | __RV_W | __RV_SA)
__RV_R1(_mm512, _cvt_roundph_ps, __m512, __m256i, __mmask16, 0x913 | __RV_Z | __RV_SA)
/* (the immediate has the rounding of the lanes) */
__RV_A1I(_n, _mm512, _cvt_roundps_ph, __m256i, __m512, , __mmask16, 0xd1d | __RV_R | __RV_Z)
__RV_A1I(_o, _mm256, _cvt_roundps_ph, __m128i, __m256, , __mmask8, 0xd1d | __RV_R | __RV_E | __RV_L)
__RV_A1I(_o, _mm, _cvt_roundps_ph, __m128i, __m128, , __mmask8, 0xd1d | __RV_R | __RV_E)
__RV_R2(_mm, _cvt_roundsd_ss, __m128, __m128d, __mmask8, 0x75a | __RV_E | __RV_W)
__RV_R2(_mm, _cvt_roundss_sd, __m128d, __m128, __mmask8, 0x65a | __RV_E | __RV_SA)
/* between the lowest lane and registers */
#define __RV_RI(N, R, A, X) \
  __RV_F R _mm##N(A a, int r) { return __RV_X(R, (X) | __RV_1 | __RV_E | __RV_RC, a, r); }
#define __RV_RS(N, R, B, X) \
  __RV_F R _mm##N(R a, B b, int r) { return __RV_X(R, (X) | __RV_E | __RV_RC, a, b, r); }
__RV_RI(_cvt_roundss_i32, int, __m128, 0x62d)
__RV_RI(_cvt_roundss_u32, unsigned, __m128, 0x679)
__RV_RI(_cvtt_roundss_i32, int, __m128, 0x62c | __RV_SA)
__RV_RI(_cvtt_roundss_u32, unsigned, __m128, 0x678 | __RV_SA)
__RV_RI(_cvt_roundsd_i32, int, __m128d, 0x72d)
__RV_RI(_cvt_roundsd_u32, unsigned, __m128d, 0x779)
__RV_RI(_cvtt_roundsd_i32, int, __m128d, 0x72c | __RV_SA)
__RV_RI(_cvtt_roundsd_u32, unsigned, __m128d, 0x778 | __RV_SA)
__RV_RS(_cvt_roundi32_ss, __m128, int, 0x62a)
__RV_RS(_cvt_roundu32_ss, __m128, unsigned, 0x67b)
#define _mm_cvt_roundss_si32 _mm_cvt_roundss_i32
#define _mm_cvtt_roundss_si32 _mm_cvtt_roundss_i32
#define _mm_cvt_roundsd_si32 _mm_cvt_roundsd_i32
#define _mm_cvtt_roundsd_si32 _mm_cvtt_roundsd_i32
#define _mm_cvt_roundsi32_ss _mm_cvt_roundi32_ss
#ifdef __x86_64__
__RV_RI(_cvt_roundss_i64, long long, __m128, 0x62d | __RV_W)
__RV_RI(_cvt_roundss_u64, unsigned long long, __m128, 0x679 | __RV_W)
__RV_RI(_cvtt_roundss_i64, long long, __m128, 0x62c | __RV_W | __RV_SA)
__RV_RI(_cvtt_roundss_u64, unsigned long long, __m128, 0x678 | __RV_W | __RV_SA)
__RV_RI(_cvt_roundsd_i64, long long, __m128d, 0x72d | __RV_W)
__RV_RI(_cvt_roundsd_u64, unsigned long long, __m128d, 0x779 | __RV_W)
__RV_RI(_cvtt_roundsd_i64, long long, __m128d, 0x72c | __RV_W | __RV_SA)
__RV_RI(_cvtt_roundsd_u64, unsigned long long, __m128d, 0x778 | __RV_W | __RV_SA)
__RV_RS(_cvt_roundi64_ss, __m128, long long, 0x62a | __RV_W)
__RV_RS(_cvt_roundu64_ss, __m128, unsigned long long, 0x67b | __RV_W)
__RV_RS(_cvt_roundi64_sd, __m128d, long long, 0x72a | __RV_W)
__RV_RS(_cvt_roundu64_sd, __m128d, unsigned long long, 0x77b | __RV_W)
#define _mm_cvt_roundss_si64 _mm_cvt_roundss_i64
#define _mm_cvtt_roundss_si64 _mm_cvtt_roundss_i64
#define _mm_cvt_roundsd_si64 _mm_cvt_roundsd_i64
#define _mm_cvtt_roundsd_si64 _mm_cvtt_roundsd_i64
#define _mm_cvt_roundsi64_ss _mm_cvt_roundi64_ss
#define _mm_cvt_roundsi64_sd _mm_cvt_roundi64_sd
#endif
#define __RV_COM(N, A, X)                                                            \
  __RV_F int _mm_comi_round_##N(A a, A b, int i, int r) {                            \
    return __RV_X(__mmask8, (X) | __RV_KD | __RV_SA | __RV_C2 | __RV_E, a, b, i, r); \
  }
__RV_COM(ss, __m128, 0x6c2)
__RV_COM(sd, __m128d, 0x7c2 | __RV_W)

/* values */
__RV_F __m512 _mm512_setzero_ps(void) { return (__m512){0}; }
__RV_F __m512d _mm512_setzero_pd(void) { return (__m512d){0}; }
__RV_F __m512i _mm512_setzero_si512(void) { return (__m512i){0}; }
#define _mm512_setzero _mm512_setzero_ps
#define _mm512_setzero_epi32 _mm512_setzero_si512
#define _mm512_undefined _mm512_setzero_ps
#define _mm512_undefined_ps _mm512_setzero_ps
#define _mm512_undefined_pd _mm512_setzero_pd
#define _mm512_undefined_epi32 _mm512_setzero_si512
__RV_F __m512 _mm512_set1_ps(float a) { return __RV_X(__m512, 0, a); }
__RV_F __m512d _mm512_set1_pd(double a) { return __RV_X(__m512d, 0, a); }
__RV_F __m512i _mm512_set1_epi8(char a) { return (__m512i)__RV_X(__v64qi, 0, a); }
__RV_F __m512i _mm512_set1_epi16(short a) { return (__m512i)__RV_X(__v32hi, 0, a); }
__RV_F __m512i _mm512_set1_epi32(int a) { return (__m512i)__RV_X(__v16si, 0, a); }
__RV_F __m512i _mm512_set1_epi64(long long a) { return __RV_X(__m512i, 0, a); }
#define _mm512_setr_epi64(a, b, c, d, e, f, g, h) ((__m512i){a, b, c, d, e, f, g, h})
#define _mm512_set_epi64(h, g, f, e, d, c, b, a) ((__m512i){a, b, c, d, e, f, g, h})
#define _mm512_setr_pd(a, b, c, d, e, f, g, h) ((__m512d){a, b, c, d, e, f, g, h})
#define _mm512_set_pd(h, g, f, e, d, c, b, a) ((__m512d){a, b, c, d, e, f, g, h})
#define _mm512_setr_epi32(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) ((__m512i)(__v16si){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p})
#define _mm512_set_epi32(p, o, n, m, l, k, j, i, h, g, f, e, d, c, b, a) ((__m512i)(__v16si){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p})
#define _mm512_setr_ps(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) ((__m512){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p})
#define _mm512_set_ps(p, o, n, m, l, k, j, i, h, g, f, e, d, c, b, a) ((__m512){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p})
#define _mm512_set4_epi32(d, c, b, a) _mm512_broadcast_i32x4(_mm_set_epi32(d, c, b, a))
#define _mm512_setr4_epi32(a, b, c, d) _mm512_set4_epi32(d, c, b, a)
#define _mm512_set4_ps(d, c, b, a) _mm512_broadcast_f32x4(_mm_set_ps(d, c, b, a))
#define _mm512_setr4_ps(a, b, c, d) _mm512_set4_ps(d, c, b, a)
#define _mm512_set4_epi64(d, c, b, a) _mm512_broadcast_i64x4(_mm256_set_epi64x(d, c, b, a))
#define _mm512_setr4_epi64(a, b, c, d) _mm512_set4_epi64(d, c, b, a)
#define _mm512_set4_pd(d, c, b, a) _mm512_broadcast_f64x4(_mm256_set_pd(d, c, b, a))
#define _mm512_setr4_pd(a, b, c, d) _mm512_set4_pd(d, c, b, a)
#define _mm512_set_epi16(F, E, D, C, B, A, z, y, x, w, v, u, t, s, r, q, p, o, n, m, l, k, j, i, h, g, f, e, d, c, b, a)                                  \
  ((__m512i)(__v32hi){(short)(a), (short)(b), (short)(c), (short)(d), (short)(e), (short)(f), (short)(g), (short)(h), (short)(i), (short)(j), (short)(k), \
                      (short)(l), (short)(m), (short)(n), (short)(o), (short)(p), (short)(q), (short)(r), (short)(s), (short)(t), (short)(u), (short)(v), \
                      (short)(w), (short)(x), (short)(y), (short)(z), (short)(A), (short)(B), (short)(C), (short)(D), (short)(E), (short)(F)})
__RV_F __m512i _mm512_set_epi8(char p3, char o3, char n3, char m3, char l3, char k3, char j3, char i3, char h3, char g3, char f3, char e3, char d3, char c3, char b3, char a3,
                               char p2, char o2, char n2, char m2, char l2, char k2, char j2, char i2, char h2, char g2, char f2, char e2, char d2, char c2, char b2, char a2,
                               char p1, char o1, char n1, char m1, char l1, char k1, char j1, char i1, char h1, char g1, char f1, char e1, char d1, char c1, char b1, char a1,
                               char p, char o, char n, char m, char l, char k, char j, char i, char h, char g, char f, char e, char d, char c, char b, char a) {
  return (__m512i)(__v64qi){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, a1, b1, c1, d1, e1, f1, g1, h1, i1, j1, k1, l1, m1, n1, o1, p1,
                            a2, b2, c2, d2, e2, f2, g2, h2, i2, j2, k2, l2, m2, n2, o2, p2, a3, b3, c3, d3, e3, f3, g3, h3, i3, j3, k3, l3, m3, n3, o3, p3};
}

/* casts */
#define __RV_CAST(N, R, A) \
  __RV_F R _mm512##N(A a) { return __RV_X(R, 0, a); }
__RV_CAST(_castps_pd, __m512d, __m512)
__RV_CAST(_castps_si512, __m512i, __m512)
__RV_CAST(_castpd_ps, __m512, __m512d)
__RV_CAST(_castpd_si512, __m512i, __m512d)
__RV_CAST(_castsi512_ps, __m512, __m512i)
__RV_CAST(_castsi512_pd, __m512d, __m512i)
__RV_CAST(_castps512_ps128, __m128, __m512)
__RV_CAST(_castpd512_pd128, __m128d, __m512d)
__RV_CAST(_castsi512_si128, __m128i, __m512i)
__RV_CAST(_castps512_ps256, __m256, __m512)
__RV_CAST(_castpd512_pd256, __m256d, __m512d)
__RV_CAST(_castsi512_si256, __m256i, __m512i)
__RV_CAST(_castps128_ps512, __m512, __m128)
__RV_CAST(_castpd128_pd512, __m512d, __m128d)
__RV_CAST(_castsi128_si512, __m512i, __m128i)
__RV_CAST(_castps256_ps512, __m512, __m256)
__RV_CAST(_castpd256_pd512, __m512d, __m256d)
__RV_CAST(_castsi256_si512, __m512i, __m256i)
/* (moves of the narrower vector clear the rest) */
__RV_F __m512i _mm512_zextsi128_si512(__m128i a) { return _mm512_inserti32x4(_mm512_setzero_si512(), a, 0); }
__RV_F __m512i _mm512_zextsi256_si512(__m256i a) { return _mm512_inserti64x4(_mm512_setzero_si512(), a, 0); }
__RV_F __m512 _mm512_zextps128_ps512(__m128 a) { return (__m512)_mm512_zextsi128_si512((__m128i)a); }
__RV_F __m512 _mm512_zextps256_ps512(__m256 a) { return (__m512)_mm512_zextsi256_si512((__m256i)a); }
__RV_F __m512d _mm512_zextpd128_pd512(__m128d a) { return (__m512d)_mm512_zextsi128_si512((__m128i)a); }
__RV_F __m512d _mm512_zextpd256_pd512(__m256d a) { return (__m512d)_mm512_zextsi256_si512((__m256i)a); }
__RV_F float _mm512_cvtss_f32(__m512 a) { return a[0]; }
__RV_F double _mm512_cvtsd_f64(__m512d a) { return a[0]; }
__RV_F int _mm512_cvtsi512_si32(__m512i a) { return _mm_cvtsi128_si32(_mm512_castsi512_si128(a)); }
__RV_F __m512d _mm512_cvtpslo_pd(__m512 a) { return _mm512_cvtps_pd(_mm512_castps512_ps256(a)); }
__RV_F __m512d _mm512_mask_cvtpslo_pd(__m512d s, __mmask8 k, __m512 a) { return _mm512_mask_cvtps_pd(s, k, _mm512_castps512_ps256(a)); }
__RV_F __m512d _mm512_cvtepi32lo_pd(__m512i a) { return _mm512_cvtepi32_pd(_mm512_castsi512_si256(a)); }
__RV_F __m512d _mm512_mask_cvtepi32lo_pd(__m512d s, __mmask8 k, __m512i a) { return _mm512_mask_cvtepi32_pd(s, k, _mm512_castsi512_si256(a)); }
__RV_F __m512d _mm512_cvtepu32lo_pd(__m512i a) { return _mm512_cvtepu32_pd(_mm512_castsi512_si256(a)); }
__RV_F __m512d _mm512_mask_cvtepu32lo_pd(__m512d s, __mmask8 k, __m512i a) { return _mm512_mask_cvtepu32_pd(s, k, _mm512_castsi512_si256(a)); }
__RV_F __m512 _mm512_cvtpd_pslo(__m512d a) { return _mm512_zextps256_ps512(_mm512_cvtpd_ps(a)); }
__RV_F __m512 _mm512_mask_cvtpd_pslo(__m512 s, __mmask8 k, __m512d a) {
  return _mm512_zextps256_ps512(_mm512_mask_cvtpd_ps(_mm512_castps512_ps256(s), k, a));
}

/* loads and stores */
#define __RV_LS(N, R, A, T, U)                                          \
  __RV_F R _mm512_load##N(const void* p) { return (R) * (const T*)p; }  \
  __RV_F R _mm512_loadu##N(const void* p) { return (R) * (const U*)p; } \
  __RV_F void _mm512_store##N(void* p, R a) { *(T*)p = (T)a; }          \
  __RV_F void _mm512_storeu##N(void* p, R a) { *(U*)p = (U)a; }
__RV_LS(_ps, __m512, __m512, __m512, __m512_u)
__RV_LS(_pd, __m512d, __m512d, __m512d, __m512d_u)
__RV_LS(_si512, __m512i, __m512i, __m512i, __m512i_u)
__RV_LS(_epi32, __m512i, __m512i, __m512i, __m512i_u)
__RV_LS(_epi64, __m512i, __m512i, __m512i, __m512i_u)
#define __RV_LU(P, N, R, U)                                     \
  __RV_F R P##_loadu##N(const void* p) { return *(const U*)p; } \
  __RV_F void P##_storeu##N(void* p, R a) { *(U*)p = a; }
#define __RV_LA(P, N, R)                                       \
  __RV_F R P##_load##N(const void* p) { return *(const R*)p; } \
  __RV_F void P##_store##N(void* p, R a) { *(R*)p = a; }
__RV_LU(_mm512, _epi8, __m512i, __m512i_u)
__RV_LU(_mm512, _epi16, __m512i, __m512i_u)
__RV_LU(_mm256, _epi8, __m256i, __m256i_u)
__RV_LU(_mm256, _epi16, __m256i, __m256i_u)
__RV_LU(_mm256, _epi32, __m256i, __m256i_u)
__RV_LU(_mm256, _epi64, __m256i, __m256i_u)
__RV_LU(_mm, _epi8, __m128i, __m128i_u)
__RV_LU(_mm, _epi16, __m128i, __m128i_u)
__RV_LU(_mm, _epi32, __m128i, __m128i_u)
__RV_LU(_mm, _epi64, __m128i, __m128i_u)
__RV_LA(_mm256, _epi32, __m256i)
__RV_LA(_mm256, _epi64, __m256i)
__RV_LA(_mm, _epi32, __m128i)
__RV_LA(_mm, _epi64, __m128i)
__RV_F void _mm512_stream_ps(void* p, __m512 a) { *(__m512*)p = a; }
__RV_F void _mm512_stream_pd(void* p, __m512d a) { *(__m512d*)p = a; }
__RV_F void _mm512_stream_si512(void* p, __m512i a) { *(__m512i*)p = a; }
__RV_F __m512i _mm512_stream_load_si512(const void* p) { return *(const __m512i*)p; }
#define __RV_KLS(N, S, X, A)       \
  __RV_3S(AL, _n, _loadu##N, S, X) \
  __RV_3S(AS, _n, _storeu##N, S, (X) + (A))
#define __RV_KLA(N, S, X, A)      \
  __RV_3S(AL, _n, _load##N, S, X) \
  __RV_3S(AS, _n, _store##N, S, (X) + (A))
__RV_KLS(_epi8, __RV_B, 0x76f, 16)
__RV_KLS(_epi16, __RV_H, 0x76f | __RV_W, 16)
__RV_KLS(_epi32, __RV_D, 0x66f, 16)
__RV_KLS(_epi64, __RV_Q, 0x66f | __RV_W, 16)
__RV_KLS(_ps, __RV_PS, 0x410, 1)
__RV_KLS(_pd, __RV_PD, 0x510 | __RV_W, 1)
__RV_KLA(_epi32, __RV_D, 0x56f, 16)
__RV_KLA(_epi64, __RV_Q, 0x56f | __RV_W, 16)
__RV_KLA(_ps, __RV_PS, 0x428, 1)
__RV_KLA(_pd, __RV_PD, 0x528 | __RV_W, 1)
__RV_AL(_n, _mm, _load_ss, __m128, , , __mmask8, 0x610 | __RV_E)
__RV_AL(_n, _mm, _load_sd, __m128d, , , __mmask8, 0x710 | __RV_E | __RV_W)
__RV_AS(_n, _mm, _store_ss, , __m128, , __mmask8, 0x611 | __RV_E)
__RV_AS(_n, _mm, _store_sd, , __m128d, , __mmask8, 0x711 | __RV_E | __RV_W)
/* the lanes under the mask in a row */
#define __RV_CE(N, S, C, X)                 \
  __RV_3S(AS, _n, _compressstoreu##N, S, C) \
  __RV_3S(AL, _n, _expandloadu##N, S, X)
__RV_CE(_epi8, __RV_B, 0x963, 0x962)
__RV_CE(_epi16, __RV_H, 0x963 | __RV_W, 0x962 | __RV_W)
__RV_CE(_epi32, __RV_D, 0x98b, 0x989)
__RV_CE(_epi64, __RV_Q, 0x98b | __RV_W, 0x989 | __RV_W)
__RV_CE(_ps, __RV_PS, 0x98a, 0x988)
__RV_CE(_pd, __RV_PD, 0x98a | __RV_W, 0x988 | __RV_W)
/* lanes at p + i's lanes * s, of 512 bits and of fewer (G: the masked gather's name there) */
#define __RV_GS(P, G, J, N, R, I, K, X)                                                                   \
  __RV_F R P##G##J##gather##N(R a, K k, I i, const void* p, int s) {                                      \
    return __RV_X(R, (X) | __RV_LD | __RV_IX | __RV_KM | __RV_C1, (__SIZE_TYPE__)p, i, a, k, s);          \
  }                                                                                                       \
  __RV_F void P##_mask##J##scatter##N(void* p, K k, I i, R a, int s) {                                    \
    __RV_X(void, ((X) + 16) | __RV_ST | __RV_IX | __RV_KK | __RV_C1, (__SIZE_TYPE__)p, i, a, k, s);       \
  }                                                                                                       \
  __RV_F void P##J##scatter##N(void* p, I i, R a, int s) {                                                \
    __RV_X(void, ((X) + 16) | __RV_ST | __RV_IX | __RV_KK | __RV_C1, (__SIZE_TYPE__)p, i, a, (K) - 1, s); \
  }
#define __RV_GS5(J, N, R, I, K, X)                           \
  __RV_GS(_mm512, _mask, J, N, R, I, K, (X) | __RV_Z)        \
  __RV_F R _mm512##J##gather##N(I i, const void* p, int s) { \
    R a = {0};                                               \
    return _mm512_mask##J##gather##N(a, (K) - 1, i, p, s);   \
  }
__RV_GS5(_i32, _epi32, __m512i, __m512i, __mmask16, 0x990)
__RV_GS5(_i32, _epi64, __m512i, __m256i, __mmask8, 0x990 | __RV_W)
__RV_GS5(_i64, _epi32, __m256i, __m512i, __mmask8, 0x991)
__RV_GS5(_i64, _epi64, __m512i, __m512i, __mmask8, 0x991 | __RV_W)
__RV_GS5(_i32, _ps, __m512, __m512i, __mmask16, 0x992)
__RV_GS5(_i32, _pd, __m512d, __m256i, __mmask8, 0x992 | __RV_W)
__RV_GS5(_i64, _ps, __m256, __m512i, __mmask8, 0x993)
__RV_GS5(_i64, _pd, __m512d, __m512i, __mmask8, 0x993 | __RV_W)
#define __RV_GSL(J, N, R2, I2, R1, X)                                    \
  __RV_GS(_mm256, _mmask, J, N, R2, I2, __mmask8, (X) | __RV_E | __RV_L) \
  __RV_GS(_mm, _mmask, J, N, R1, __m128i, __mmask8, (X) | __RV_E)
__RV_GSL(_i32, _epi32, __m256i, __m256i, __m128i, 0x990)
__RV_GSL(_i32, _epi64, __m256i, __m128i, __m128i, 0x990 | __RV_W)
__RV_GSL(_i64, _epi32, __m128i, __m256i, __m128i, 0x991)
__RV_GSL(_i64, _epi64, __m256i, __m256i, __m128i, 0x991 | __RV_W)
__RV_GSL(_i32, _ps, __m256, __m256i, __m128, 0x992)
__RV_GSL(_i32, _pd, __m256d, __m128i, __m128d, 0x992 | __RV_W)
__RV_GSL(_i64, _ps, __m128, __m256i, __m128, 0x993)
__RV_GSL(_i64, _pd, __m256d, __m256i, __m128d, 0x993 | __RV_W)
#define _mm512_i32logather_epi64(i, p, s) _mm512_i32gather_epi64(_mm512_castsi512_si256(i), p, s)
#define _mm512_i32logather_pd(i, p, s) _mm512_i32gather_pd(_mm512_castsi512_si256(i), p, s)
#define _mm512_mask_i32logather_epi64(a, k, i, p, s) _mm512_mask_i32gather_epi64(a, k, _mm512_castsi512_si256(i), p, s)
#define _mm512_mask_i32logather_pd(a, k, i, p, s) _mm512_mask_i32gather_pd(a, k, _mm512_castsi512_si256(i), p, s)
#define _mm512_i32loscatter_epi64(p, i, a, s) _mm512_i32scatter_epi64(p, _mm512_castsi512_si256(i), a, s)
#define _mm512_i32loscatter_pd(p, i, a, s) _mm512_i32scatter_pd(p, _mm512_castsi512_si256(i), a, s)
#define _mm512_mask_i32loscatter_epi64(p, k, i, a, s) _mm512_mask_i32scatter_epi64(p, k, _mm512_castsi512_si256(i), a, s)
#define _mm512_mask_i32loscatter_pd(p, k, i, a, s) _mm512_mask_i32scatter_pd(p, k, _mm512_castsi512_si256(i), a, s)

/* all lanes by the operation O, by halves: of 512 (V), 256 (W) and 128 bits (X), then S within these. M: the
   masked move, I the operation's neutral value */
#define __RV_S64(O, X, c) c = _mm##O(c, (X)_mm_shuffle_epi32((__m128i)c, 0x4e))
#define __RV_S32(O, X, c) __RV_S64(O, X, c), c = _mm##O(c, (X)_mm_shuffle_epi32((__m128i)c, 0xb1))
#define __RV_S16(O, X, c) __RV_S32(O, X, c), c = _mm##O(c, _mm_srli_epi32(c, 16))
#define __RV_S8(O, X, c) __RV_S16(O, X, c), c = _mm##O(c, _mm_srli_epi16(c, 8))
#define __RV_RED1(N, T, X, L, O, S, I, K, M) \
  __RV_F T _mm_reduce##N(X c) {              \
    S(O, X, c);                              \
    return ((L)c)[0];                        \
  }                                          \
  __RV_F T _mm_mask_reduce##N(K k, X a) { return _mm_reduce##N(_mm_mask_mov##M(I, k, a)); }
#define __RV_RED2(N, T, W, X, L, O, S, I, K, M)                                                      \
  __RV_F T _mm256_reduce##N(W a) {                                                                   \
    X c = _mm##O((X)_mm256_castsi256_si128((__m256i)a), (X)_mm256_extracti128_si256((__m256i)a, 1)); \
    S(O, X, c);                                                                                      \
    return ((L)c)[0];                                                                                \
  }                                                                                                  \
  __RV_F T _mm256_mask_reduce##N(K k, W a) { return _mm256_reduce##N(_mm256_mask_mov##M(I, k, a)); }
#define __RV_RED5(N, T, V, W, X, L, O, S, I, K, M)                                                       \
  __RV_F T _mm512_reduce##N(V a) {                                                                       \
    W b = _mm256##O((W)_mm512_castsi512_si256((__m512i)a), (W)_mm512_extracti64x4_epi64((__m512i)a, 1)); \
    X c = _mm##O((X)_mm256_castsi256_si128((__m256i)b), (X)_mm256_extracti128_si256((__m256i)b, 1));     \
    S(O, X, c);                                                                                          \
    return ((L)c)[0];                                                                                    \
  }                                                                                                      \
  __RV_F T _mm512_mask_reduce##N(K k, V a) { return _mm512_reduce##N(_mm512_mask_mov##M(I, k, a)); }
#define __RV_R5D(N, T, L, O, I) __RV_RED5(N, T, __m512i, __m256i, __m128i, L, O, __RV_S32, _mm512_set1_epi32(I), __mmask16, _epi32)
__RV_R5D(_add_epi32, int, __v4si, _add_epi32, 0)
__RV_R5D(_mul_epi32, int, __v4si, _mullo_epi32, 1)
__RV_R5D(_and_epi32, int, __v4si, _and_epi32, -1)
__RV_R5D(_or_epi32, int, __v4si, _or_epi32, 0)
__RV_R5D(_max_epi32, int, __v4si, _max_epi32, -0x7fffffff - 1)
__RV_R5D(_min_epi32, int, __v4si, _min_epi32, 0x7fffffff)
__RV_R5D(_max_epu32, unsigned, __v4su, _max_epu32, 0)
__RV_R5D(_min_epu32, unsigned, __v4su, _min_epu32, -1)
#define __RV_R5Q(N, T, L, O, I) __RV_RED5(N, T, __m512i, __m256i, __m128i, L, O, __RV_S64, _mm512_set1_epi64(I), __mmask8, _epi64)
__RV_R5Q(_add_epi64, long long, __v2di, _add_epi64, 0)
__RV_R5Q(_mul_epi64, long long, __v2di, _mullo_epi64, 1)
__RV_R5Q(_and_epi64, long long, __v2di, _and_epi64, -1)
__RV_R5Q(_or_epi64, long long, __v2di, _or_epi64, 0)
__RV_R5Q(_max_epi64, long long, __v2di, _max_epi64, -0x7fffffffffffffffll - 1)
__RV_R5Q(_min_epi64, long long, __v2di, _min_epi64, 0x7fffffffffffffffll)
__RV_R5Q(_max_epu64, unsigned long long, __v2du, _max_epu64, 0)
__RV_R5Q(_min_epu64, unsigned long long, __v2du, _min_epu64, -1)
#define __RV_R5S(O, I) __RV_RED5(O, float, __m512, __m256, __m128, __v4sf, O, __RV_S32, _mm512_set1_ps(I), __mmask16, _ps)
__RV_R5S(_add_ps, -0.0f)
__RV_R5S(_mul_ps, 1)
__RV_R5S(_max_ps, -__builtin_inff())
__RV_R5S(_min_ps, __builtin_inff())
#define __RV_R5P(O, I) __RV_RED5(O, double, __m512d, __m256d, __m128d, __v2df, O, __RV_S64, _mm512_set1_pd(I), __mmask8, _pd)
__RV_R5P(_add_pd, -0.0)
__RV_R5P(_mul_pd, 1)
__RV_R5P(_max_pd, -__builtin_inf())
__RV_R5P(_min_pd, __builtin_inf())
#define __RV_R21(E, N, T, L, O, S, I, K2, K1)                          \
  __RV_RED2(N, T, __m256i, __m128i, L, O, S, _mm256_set1##E(I), K2, E) \
  __RV_RED1(N, T, __m128i, L, O, S, _mm_set1##E(I), K1, E)
#define __RV_R2H(N, T, L, O, I) __RV_R21(_epi16, N, T, L, O, __RV_S16, I, __mmask16, __mmask8)
__RV_R2H(_add_epi16, short, __v8hi, _add_epi16, 0)
__RV_R2H(_mul_epi16, short, __v8hi, _mullo_epi16, 1)
__RV_R2H(_and_epi16, short, __v8hi, _and_epi32, -1)
__RV_R2H(_or_epi16, short, __v8hi, _or_epi32, 0)
__RV_R2H(_max_epi16, short, __v8hi, _max_epi16, -32768)
__RV_R2H(_min_epi16, short, __v8hi, _min_epi16, 32767)
__RV_R2H(_max_epu16, unsigned short, __v8hu, _max_epu16, 0)
__RV_R2H(_min_epu16, unsigned short, __v8hu, _min_epu16, -1)
__RV_FO(__m128i, _mm__rv_mul, __v16qu, *)
#define __RV_R2B(N, T, L, O, I) __RV_R21(_epi8, N, T, L, O, __RV_S8, I, __mmask32, __mmask16)
__RV_R2B(_add_epi8, signed char, __v16qs, _add_epi8, 0)
__RV_R2B(_mul_epi8, signed char, __v16qs, __rv_mul, 1)
__RV_R2B(_and_epi8, signed char, __v16qs, _and_epi32, -1)
__RV_R2B(_or_epi8, signed char, __v16qs, _or_epi32, 0)
__RV_R2B(_max_epi8, signed char, __v16qs, _max_epi8, -128)
__RV_R2B(_min_epi8, signed char, __v16qs, _min_epi8, 127)
__RV_R2B(_max_epu8, unsigned char, __v16qu, _max_epu8, 0)
__RV_R2B(_min_epu8, unsigned char, __v16qu, _min_epu8, -1)
__RV_F2(__m512i, _mm512_sad_epu8, __m512i, 0x5f6 | __RV_Z)

/* masks are integers */
#define __RV_KF(S, K)                                                                                                 \
  __RV_F K _kand_mask##S(K a, K b) { return (K)(a & b); }                                                             \
  __RV_F K _kandn_mask##S(K a, K b) { return (K)(~a & b); }                                                           \
  __RV_F K _kor_mask##S(K a, K b) { return (K)(a | b); }                                                              \
  __RV_F K _kxor_mask##S(K a, K b) { return (K)(a ^ b); }                                                             \
  __RV_F K _kxnor_mask##S(K a, K b) { return (K) ~(a ^ b); }                                                          \
  __RV_F K _knot_mask##S(K a) { return (K)~a; }                                                                       \
  __RV_F K _kadd_mask##S(K a, K b) { return (K)(a + b); }                                                             \
  __RV_F K _kshiftli_mask##S(K a, unsigned n) { return (K)((n & 255) < S ? (unsigned long long)a << (n & 255) : 0); } \
  __RV_F K _kshiftri_mask##S(K a, unsigned n) { return (K)((n & 255) < S ? (unsigned long long)a >> (n & 255) : 0); } \
  __RV_F K _load_mask##S(K* p) { return *p; }                                                                         \
  __RV_F void _store_mask##S(K* p, K a) { *p = a; }                                                                   \
  __RV_F unsigned char _kortestz_mask##S##_u8(K a, K b) { return !(K)(a | b); }                                       \
  __RV_F unsigned char _kortestc_mask##S##_u8(K a, K b) { return (K)(a | b) == (K) - 1; }                             \
  __RV_F unsigned char _kortest_mask##S##_u8(K a, K b, unsigned char* c) {                                            \
    *c = _kortestc_mask##S##_u8(a, b);                                                                                \
    return _kortestz_mask##S##_u8(a, b);                                                                              \
  }                                                                                                                   \
  __RV_F unsigned char _ktestz_mask##S##_u8(K a, K b) { return !(a & b); }                                            \
  __RV_F unsigned char _ktestc_mask##S##_u8(K a, K b) { return !((K)~a & b); }                                        \
  __RV_F unsigned char _ktest_mask##S##_u8(K a, K b, unsigned char* c) {                                              \
    *c = _ktestc_mask##S##_u8(a, b);                                                                                  \
    return _ktestz_mask##S##_u8(a, b);                                                                                \
  }
__RV_KF(8, __mmask8)
__RV_KF(16, __mmask16)
__RV_KF(32, __mmask32)
__RV_KF(64, __mmask64)
#define _cvtmask8_u32(a) ((unsigned)(__mmask8)(a))
#define _cvtmask16_u32(a) ((unsigned)(__mmask16)(a))
#define _cvtmask32_u32(a) ((unsigned)(a))
#define _cvtmask64_u64(a) ((unsigned long long)(a))
#define _cvtu32_mask8(a) ((__mmask8)(a))
#define _cvtu32_mask16(a) ((__mmask16)(a))
#define _cvtu32_mask32(a) ((__mmask32)(a))
#define _cvtu64_mask64(a) ((__mmask64)(a))
#define _mm512_kand _kand_mask16
#define _mm512_kandn _kandn_mask16
#define _mm512_kor _kor_mask16
#define _mm512_kxor _kxor_mask16
#define _mm512_kxnor _kxnor_mask16
#define _mm512_knot _knot_mask16
#define _mm512_kmov(a) ((__mmask16)(a))
#define _mm512_mask2int(a) ((int)(__mmask16)(a))
#define _mm512_int2mask(a) ((__mmask16)(a))
#define _mm512_kortestz(a, b) ((int)_kortestz_mask16_u8(a, b))
#define _mm512_kortestc(a, b) ((int)_kortestc_mask16_u8(a, b))
__RV_F __mmask16 _mm512_kunpackb(__mmask16 a, __mmask16 b) { return (__mmask16)(a << 8 | (b & 255)); }
__RV_F __mmask32 _mm512_kunpackw(__mmask32 a, __mmask32 b) { return a << 16 | (b & 65535); }
__RV_F __mmask64 _mm512_kunpackd(__mmask64 a, __mmask64 b) { return a << 32 | (b & 0xffffffffu); }
#define _kunpackb_mask16(a, b) _mm512_kunpackb((__mmask8)(a), (__mmask8)(b))
#define _kunpackw_mask32(a, b) _mm512_kunpackw((__mmask16)(a), (__mmask16)(b))
#define _kunpackd_mask64(a, b) _mm512_kunpackd((__mmask32)(a), (__mmask32)(b))

/* AES, carry-less products and GF(2^8) in every 128 bits */
#define __RV_AES(N, X)                               \
  __RV_F2(__m512i, _mm512##N, __m512i, (X) | __RV_Z) \
  __RV_F2(__m256i, _mm256##N, __m256i, (X) | __RV_E | __RV_L)
__RV_AES(_aesenc_epi128, 0x9dc)
__RV_AES(_aesenclast_epi128, 0x9dd)
__RV_AES(_aesdec_epi128, 0x9de)
__RV_AES(_aesdeclast_epi128, 0x9df)
__RV_F __m512i _mm512_clmulepi64_epi128(__m512i a, __m512i b, int i) { return __RV_X(__m512i, 0xd44 | __RV_Z | __RV_C1, a, b, i); }
__RV_F __m256i _mm256_clmulepi64_epi128(__m256i a, __m256i b, int i) { return __RV_X(__m256i, 0xd44 | __RV_E | __RV_L | __RV_C1, a, b, i); }
__RV_3S(A2, _n, _gf2p8mul_epi8, __RV_B, 0x9cf)
__RV_3S(A2I, _n, _gf2p8affine_epi64_epi8, __RV_B, 0xdce | __RV_W)
__RV_3S(A2I, _n, _gf2p8affineinv_epi64_epi8, __RV_B, 0xdcf | __RV_W)
#endif
