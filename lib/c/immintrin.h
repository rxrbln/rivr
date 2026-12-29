/* rivr - Intel's intrinsic functions: AVX, AVX2, FMA, F16C, BMI
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_IMMINTRIN_H
#define _RIVR_IMMINTRIN_H
#include <nmmintrin.h>
#include <shaintrin.h>
#include <wmmintrin.h>

__RV_F unsigned long long __rdtsc(void) {
  unsigned a, d;
  __asm__ __volatile__("rdtsc" : "=a"(a), "=d"(d));
  return (unsigned long long)d << 32 | a;
}
__RV_F unsigned long long __rdtscp(unsigned* p) {
  unsigned a, d;
  __asm__ __volatile__("rdtscp" : "=a"(a), "=d"(d), "=c"(*p));
  return (unsigned long long)d << 32 | a;
}
#define _rdtsc __rdtsc
__RV_F unsigned short _tzcnt_u16(unsigned short a) { return a ? (unsigned short)__builtin_ctz(a) : 16; }
__RV_F unsigned _tzcnt_u32(unsigned a) { return a ? (unsigned)__builtin_ctz(a) : 32; }
__RV_F unsigned _lzcnt_u32(unsigned a) { return a ? (unsigned)__builtin_clz(a) : 32; }
__RV_F unsigned _blsi_u32(unsigned a) { return a & -a; }
__RV_F unsigned _blsr_u32(unsigned a) { return a & (a - 1); }
__RV_F unsigned _blsmsk_u32(unsigned a) { return a ^ (a - 1); }
__RV_F unsigned _andn_u32(unsigned a, unsigned b) { return ~a & b; }
__RV_F unsigned _bextr_u32(unsigned a, unsigned s, unsigned n) {
  s &= 255, n &= 255;
  a = s > 31 ? 0 : a >> s;
  return n > 31 ? a : a & ((1u << n) - 1);
}
__RV_F unsigned _bzhi_u32(unsigned a, unsigned n) { return (n & 255) > 31 ? a : a & ((1u << (n & 255)) - 1); }
__RV_F unsigned long long _tzcnt_u64(unsigned long long a) { return a ? (unsigned)__builtin_ctzll(a) : 64; }
__RV_F unsigned long long _lzcnt_u64(unsigned long long a) { return a ? (unsigned)__builtin_clzll(a) : 64; }
__RV_F unsigned long long _blsi_u64(unsigned long long a) { return a & -a; }
__RV_F unsigned long long _blsr_u64(unsigned long long a) { return a & (a - 1); }
__RV_F unsigned long long _blsmsk_u64(unsigned long long a) { return a ^ (a - 1); }
__RV_F unsigned long long _andn_u64(unsigned long long a, unsigned long long b) { return ~a & b; }
__RV_F unsigned long long _bextr_u64(unsigned long long a, unsigned s, unsigned n) {
  s &= 255, n &= 255;
  a = s > 63 ? 0 : a >> s;
  return n > 63 ? a : a & ((1ull << n) - 1);
}
__RV_F unsigned long long _bzhi_u64(unsigned long long a, unsigned n) { return (n & 255) > 63 ? a : a & ((1ull << (n & 255)) - 1); }
#define __tzcnt_u16 _tzcnt_u16
#define _addcarryx_u32 _addcarry_u32
#define _addcarryx_u64 _addcarry_u64
#define __tzcnt_u32 _tzcnt_u32
#define __tzcnt_u64 _tzcnt_u64
#define __lzcnt32 _lzcnt_u32
#define __lzcnt64 _lzcnt_u64
#define _popcnt32 _mm_popcnt_u32
#define _popcnt64 _mm_popcnt_u64
#define _bswap __builtin_bswap32
#define _bswap64 __builtin_bswap64
__RV_F unsigned _rotl(unsigned a, int n) { return a << (n & 31) | a >> (-n & 31); }
__RV_F unsigned _rotr(unsigned a, int n) { return a >> (n & 31) | a << (-n & 31); }
__RV_F unsigned short _rotwl(unsigned short a, int n) { return (unsigned short)(a << (n & 15) | a >> (-n & 15)); }
__RV_F unsigned short _rotwr(unsigned short a, int n) { return (unsigned short)(a >> (n & 15) | a << (-n & 15)); }
__RV_F unsigned _mulx_u32(unsigned a, unsigned b, unsigned* h) {
  unsigned long long r = (unsigned long long)a * b;
  *h = (unsigned)(r >> 32);
  return (unsigned)r;
}
#ifdef __BMI2__
__RV_F unsigned _pdep_u32(unsigned a, unsigned m) { return __RV_X(unsigned, 0xbf5 | __RV_V, a, m); }
__RV_F unsigned _pext_u32(unsigned a, unsigned m) { return __RV_X(unsigned, 0xaf5 | __RV_V, a, m); }
#endif
#ifdef __x86_64__
#ifdef __BMI2__
__RV_F unsigned long long _pdep_u64(unsigned long long a, unsigned long long m) { return __RV_X(unsigned long long, 0xbf5 | __RV_V | __RV_W, a, m); }
__RV_F unsigned long long _pext_u64(unsigned long long a, unsigned long long m) { return __RV_X(unsigned long long, 0xaf5 | __RV_V | __RV_W, a, m); }
#endif
__RV_F unsigned long long _mulx_u64(unsigned long long a, unsigned long long b, unsigned long long* h) {
  unsigned __int128 r = (unsigned __int128)a * b;
  *h = (unsigned long long)(r >> 64);
  return (unsigned long long)r;
}
__RV_F unsigned char _addcarry_u64(unsigned char c, unsigned long long a, unsigned long long b, unsigned long long* r) {
  unsigned __int128 s = (unsigned __int128)a + b + (c != 0);
  *r = (unsigned long long)s;
  return (unsigned char)(s >> 64);
}
__RV_F unsigned char _subborrow_u64(unsigned char c, unsigned long long a, unsigned long long b, unsigned long long* r) {
  unsigned __int128 s = (unsigned __int128)a - b - (c != 0);
  *r = (unsigned long long)s;
  return (unsigned char)(s >> 64) & 1;
}
#endif
__RV_F unsigned char _addcarry_u32(unsigned char c, unsigned a, unsigned b, unsigned* r) {
  unsigned long long s = (unsigned long long)a + b + (c != 0);
  *r = (unsigned)s;
  return (unsigned char)(s >> 32);
}
__RV_F unsigned char _subborrow_u32(unsigned char c, unsigned a, unsigned b, unsigned* r) {
  unsigned long long s = (unsigned long long)a - b - (c != 0);
  *r = (unsigned)s;
  return (unsigned char)(s >> 32) & 1;
}

#ifdef __AVX__
typedef float __m256 __attribute__((__vector_size__(32), __may_alias__));
typedef float __m256_u __attribute__((__vector_size__(32), __may_alias__, __aligned__(1)));
typedef double __m256d __attribute__((__vector_size__(32), __may_alias__));
typedef double __m256d_u __attribute__((__vector_size__(32), __may_alias__, __aligned__(1)));
typedef long long __m256i __attribute__((__vector_size__(32), __may_alias__));
typedef long long __m256i_u __attribute__((__vector_size__(32), __may_alias__, __aligned__(1)));
typedef float __v8sf __attribute__((__vector_size__(32)));
typedef double __v4df __attribute__((__vector_size__(32)));
typedef long long __v4di __attribute__((__vector_size__(32)));
typedef unsigned long long __v4du __attribute__((__vector_size__(32)));
typedef int __v8si __attribute__((__vector_size__(32)));
typedef unsigned __v8su __attribute__((__vector_size__(32)));
typedef short __v16hi __attribute__((__vector_size__(32)));
typedef unsigned short __v16hu __attribute__((__vector_size__(32)));
typedef char __v32qi __attribute__((__vector_size__(32)));
typedef signed char __v32qs __attribute__((__vector_size__(32)));
typedef unsigned char __v32qu __attribute__((__vector_size__(32)));

#define _CMP_EQ_OQ 0
#define _CMP_LT_OS 1
#define _CMP_LE_OS 2
#define _CMP_UNORD_Q 3
#define _CMP_NEQ_UQ 4
#define _CMP_NLT_US 5
#define _CMP_NLE_US 6
#define _CMP_ORD_Q 7
#define _CMP_EQ_UQ 8
#define _CMP_NGE_US 9
#define _CMP_NGT_US 10
#define _CMP_FALSE_OQ 11
#define _CMP_NEQ_OQ 12
#define _CMP_GE_OS 13
#define _CMP_GT_OS 14
#define _CMP_TRUE_UQ 15
#define _CMP_EQ_OS 16
#define _CMP_LT_OQ 17
#define _CMP_LE_OQ 18
#define _CMP_UNORD_S 19
#define _CMP_NEQ_US 20
#define _CMP_NLT_UQ 21
#define _CMP_NLE_UQ 22
#define _CMP_ORD_S 23
#define _CMP_EQ_US 24
#define _CMP_NGE_UQ 25
#define _CMP_NGT_UQ 26
#define _CMP_FALSE_OS 27
#define _CMP_NEQ_OS 28
#define _CMP_GE_OQ 29
#define _CMP_GT_OQ 30
#define _CMP_TRUE_US 31

/* functions N of both widths and float types: opcode X with prefix 0 and 66 */
#define __RV_PS(N, X)                                  \
  __RV_F2(__m256, _mm256_##N##_ps, __m256, (X) | __RV_L) \
  __RV_F2(__m256d, _mm256_##N##_pd, __m256d, (X) + 0x100 | __RV_L)
__RV_FO(__m256, _mm256_add_ps, __v8sf, +)
__RV_FO(__m256, _mm256_sub_ps, __v8sf, -)
__RV_FO(__m256, _mm256_mul_ps, __v8sf, *)
__RV_FO(__m256, _mm256_div_ps, __v8sf, /)
__RV_FO(__m256d, _mm256_add_pd, __v4df, +)
__RV_FO(__m256d, _mm256_sub_pd, __v4df, -)
__RV_FO(__m256d, _mm256_mul_pd, __v4df, *)
__RV_FO(__m256d, _mm256_div_pd, __v4df, /)
__RV_PS(and, 0x454)
__RV_PS(andnot, 0x455)
__RV_PS(or, 0x456)
__RV_PS(xor, 0x457)
__RV_PS(min, 0x45d)
__RV_PS(max, 0x45f)
__RV_PS(unpacklo, 0x414)
__RV_PS(unpackhi, 0x415)
__RV_F2(__m256, _mm256_addsub_ps, __m256, 0x7d0 | __RV_L)
__RV_F2(__m256d, _mm256_addsub_pd, __m256d, 0x5d0 | __RV_L)
__RV_F2(__m256, _mm256_hadd_ps, __m256, 0x77c | __RV_L)
__RV_F2(__m256d, _mm256_hadd_pd, __m256d, 0x57c | __RV_L)
__RV_F2(__m256, _mm256_hsub_ps, __m256, 0x77d | __RV_L)
__RV_F2(__m256d, _mm256_hsub_pd, __m256d, 0x57d | __RV_L)
__RV_F1(__m256, _mm256_sqrt_ps, __m256, 0x451 | __RV_L)
__RV_F1(__m256d, _mm256_sqrt_pd, __m256d, 0x551 | __RV_L)
__RV_F1(__m256, _mm256_rsqrt_ps, __m256, 0x452 | __RV_L)
__RV_F1(__m256, _mm256_rcp_ps, __m256, 0x453 | __RV_L)
__RV_F1(__m256, _mm256_movehdup_ps, __m256, 0x616 | __RV_L)
__RV_F1(__m256, _mm256_moveldup_ps, __m256, 0x612 | __RV_L)
__RV_F1(__m256d, _mm256_movedup_pd, __m256d, 0x712 | __RV_L)
__RV_F1(int, _mm256_movemask_ps, __m256, 0x450 | __RV_L)
__RV_F1(int, _mm256_movemask_pd, __m256d, 0x550 | __RV_L)
#define _mm256_cmp_ps(a, b, i) __RV_X(__m256, 0x4c2 | __RV_L | __RV_I(i), (__m256)(a), (__m256)(b))
#define _mm256_cmp_pd(a, b, i) __RV_X(__m256d, 0x5c2 | __RV_L | __RV_I(i), (__m256d)(a), (__m256d)(b))
#define _mm_cmp_ps(a, b, i) __RV_X(__m128, 0x4c2 | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_cmp_pd(a, b, i) __RV_X(__m128d, 0x5c2 | __RV_I(i), (__m128d)(a), (__m128d)(b))
#define _mm_cmp_ss(a, b, i) __RV_X(__m128, 0x6c2 | __RV_I(i), (__m128)(a), (__m128)(b))
#define _mm_cmp_sd(a, b, i) __RV_X(__m128d, 0x7c2 | __RV_I(i), (__m128d)(a), (__m128d)(b))
#define _mm256_shuffle_ps(a, b, i) __RV_X(__m256, 0x4c6 | __RV_L | __RV_I(i), (__m256)(a), (__m256)(b))
#define _mm256_shuffle_pd(a, b, i) __RV_X(__m256d, 0x5c6 | __RV_L | __RV_I(i), (__m256d)(a), (__m256d)(b))
#define _mm256_blend_ps(a, b, i) __RV_X(__m256, 0xd0c | __RV_L | __RV_I(i), (__m256)(a), (__m256)(b))
#define _mm256_blend_pd(a, b, i) __RV_X(__m256d, 0xd0d | __RV_L | __RV_I(i), (__m256d)(a), (__m256d)(b))
#define _mm256_dp_ps(a, b, i) __RV_X(__m256, 0xd40 | __RV_L | __RV_I(i), (__m256)(a), (__m256)(b))
#define _mm256_round_ps(a, i) __RV_X(__m256, 0xd08 | __RV_1 | __RV_L | __RV_I(i), (__m256)(a))
#define _mm256_round_pd(a, i) __RV_X(__m256d, 0xd09 | __RV_1 | __RV_L | __RV_I(i), (__m256d)(a))
#define _mm256_floor_ps(a) _mm256_round_ps(a, 1)
#define _mm256_floor_pd(a) _mm256_round_pd(a, 1)
#define _mm256_ceil_ps(a) _mm256_round_ps(a, 2)
#define _mm256_ceil_pd(a) _mm256_round_pd(a, 2)
#define _mm256_permute_ps(a, i) __RV_X(__m256, 0xd04 | __RV_1 | __RV_L | __RV_I(i), (__m256)(a))
#define _mm256_permute_pd(a, i) __RV_X(__m256d, 0xd05 | __RV_1 | __RV_L | __RV_I(i), (__m256d)(a))
#define _mm_permute_ps(a, i) __RV_X(__m128, 0xd04 | __RV_1 | __RV_I(i), (__m128)(a))
#define _mm_permute_pd(a, i) __RV_X(__m128d, 0xd05 | __RV_1 | __RV_I(i), (__m128d)(a))
#define _mm256_permute2f128_ps(a, b, i) __RV_X(__m256, 0xd06 | __RV_L | __RV_I(i), (__m256)(a), (__m256)(b))
#define _mm256_permute2f128_pd(a, b, i) __RV_X(__m256d, 0xd06 | __RV_L | __RV_I(i), (__m256d)(a), (__m256d)(b))
#define _mm256_permute2f128_si256(a, b, i) __RV_X(__m256i, 0xd06 | __RV_L | __RV_I(i), (__m256i)(a), (__m256i)(b))
#define _mm256_extractf128_ps(a, i) __RV_X(__m128, 0xd19 | __RV_R | __RV_L | __RV_I((i) & 1), (__m256)(a))
#define _mm256_extractf128_pd(a, i) __RV_X(__m128d, 0xd19 | __RV_R | __RV_L | __RV_I((i) & 1), (__m256d)(a))
#define _mm256_extractf128_si256(a, i) __RV_X(__m128i, 0xd19 | __RV_R | __RV_L | __RV_I((i) & 1), (__m256i)(a))
#define _mm256_insertf128_ps(a, b, i) __RV_X(__m256, 0xd18 | __RV_L | __RV_I((i) & 1), (__m256)(a), (__m128)(b))
#define _mm256_insertf128_pd(a, b, i) __RV_X(__m256d, 0xd18 | __RV_L | __RV_I((i) & 1), (__m256d)(a), (__m128d)(b))
#define _mm256_insertf128_si256(a, b, i) __RV_X(__m256i, 0xd18 | __RV_L | __RV_I((i) & 1), (__m256i)(a), (__m128i)(b))
__RV_F __m256 _mm256_permutevar_ps(__m256 a, __m256i c) { return __RV_X(__m256, 0x90c | __RV_L, a, c); }
__RV_F __m256d _mm256_permutevar_pd(__m256d a, __m256i c) { return __RV_X(__m256d, 0x90d | __RV_L, a, c); }
__RV_F __m128 _mm_permutevar_ps(__m128 a, __m128i c) { return __RV_X(__m128, 0x90c, a, c); }
__RV_F __m128d _mm_permutevar_pd(__m128d a, __m128i c) { return __RV_X(__m128d, 0x90d, a, c); }
/* (AVX has no 256-bit integers: by halves) */
__RV_F __m256 _mm256_blendv_ps(__m256 a, __m256 b, __m256 m) {
  __m128 l = _mm_blendv_ps(__RV_X(__m128, 0, a), __RV_X(__m128, 0, b), __RV_X(__m128, 0, m));
  __m128 h = _mm_blendv_ps(_mm256_extractf128_ps(a, 1), _mm256_extractf128_ps(b, 1), _mm256_extractf128_ps(m, 1));
  return _mm256_insertf128_ps(__RV_X(__m256, 0, l), h, 1);
}
__RV_F __m256d _mm256_blendv_pd(__m256d a, __m256d b, __m256d m) {
  return (__m256d)_mm256_blendv_ps((__m256)a, (__m256)b, _mm256_movehdup_ps((__m256)m));
}

/* casts and conversions */
__RV_F __m256d _mm256_castps_pd(__m256 a) { return (__m256d)a; }
__RV_F __m256i _mm256_castps_si256(__m256 a) { return (__m256i)a; }
__RV_F __m256 _mm256_castpd_ps(__m256d a) { return (__m256)a; }
__RV_F __m256i _mm256_castpd_si256(__m256d a) { return (__m256i)a; }
__RV_F __m256 _mm256_castsi256_ps(__m256i a) { return (__m256)a; }
__RV_F __m256d _mm256_castsi256_pd(__m256i a) { return (__m256d)a; }
__RV_F __m128 _mm256_castps256_ps128(__m256 a) { return __RV_X(__m128, 0, a); }
__RV_F __m128d _mm256_castpd256_pd128(__m256d a) { return __RV_X(__m128d, 0, a); }
__RV_F __m128i _mm256_castsi256_si128(__m256i a) { return __RV_X(__m128i, 0, a); }
__RV_F __m256 _mm256_castps128_ps256(__m128 a) { return __RV_X(__m256, 0, a); }
__RV_F __m256d _mm256_castpd128_pd256(__m128d a) { return __RV_X(__m256d, 0, a); }
__RV_F __m256i _mm256_castsi128_si256(__m128i a) { return __RV_X(__m256i, 0, a); }
__RV_F1(__m256d, _mm256_cvtps_pd, __m128, 0x45a | __RV_L)
__RV_F1(__m128, _mm256_cvtpd_ps, __m256d, 0x55a | __RV_L)
__RV_F1(__m256, _mm256_cvtepi32_ps, __m256i, 0x45b | __RV_L)
__RV_F1(__m256i, _mm256_cvtps_epi32, __m256, 0x55b | __RV_L)
__RV_F1(__m256i, _mm256_cvttps_epi32, __m256, 0x65b | __RV_L)
__RV_F1(__m256d, _mm256_cvtepi32_pd, __m128i, 0x6e6 | __RV_L)
__RV_F1(__m128i, _mm256_cvtpd_epi32, __m256d, 0x7e6 | __RV_L)
__RV_F1(__m128i, _mm256_cvttpd_epi32, __m256d, 0x5e6 | __RV_L)
__RV_F float _mm256_cvtss_f32(__m256 a) { return a[0]; }
__RV_F double _mm256_cvtsd_f64(__m256d a) { return a[0]; }
__RV_F int _mm256_cvtsi256_si32(__m256i a) { return _mm_cvtsi128_si32(_mm256_castsi256_si128(a)); }

/* values, loads and stores */
__RV_F __m256 _mm256_setzero_ps(void) { return (__m256){0}; }
__RV_F __m256d _mm256_setzero_pd(void) { return (__m256d){0}; }
__RV_F __m256i _mm256_setzero_si256(void) { return (__m256i){0}; }
__RV_F __m256 _mm256_undefined_ps(void) { return _mm256_setzero_ps(); }
__RV_F __m256d _mm256_undefined_pd(void) { return _mm256_setzero_pd(); }
__RV_F __m256i _mm256_undefined_si256(void) { return _mm256_setzero_si256(); }
__RV_F __m256 _mm256_set1_ps(float a) { return __RV_X(__m256, 0, a); }
__RV_F __m256d _mm256_set1_pd(double a) { return __RV_X(__m256d, 0, a); }
__RV_F __m256i _mm256_set1_epi8(char a) { return (__m256i)__RV_X(__v32qi, 0, a); }
__RV_F __m256i _mm256_set1_epi16(short a) { return (__m256i)__RV_X(__v16hi, 0, a); }
__RV_F __m256i _mm256_set1_epi32(int a) { return (__m256i)__RV_X(__v8si, 0, a); }
__RV_F __m256i _mm256_set1_epi64x(long long a) { return __RV_X(__m256i, 0, a); }
__RV_F __m256 _mm256_setr_ps(float a, float b, float c, float d, float e, float f, float g, float h) { return (__m256){a, b, c, d, e, f, g, h}; }
__RV_F __m256 _mm256_set_ps(float h, float g, float f, float e, float d, float c, float b, float a) { return (__m256){a, b, c, d, e, f, g, h}; }
__RV_F __m256d _mm256_setr_pd(double a, double b, double c, double d) { return (__m256d){a, b, c, d}; }
__RV_F __m256d _mm256_set_pd(double d, double c, double b, double a) { return (__m256d){a, b, c, d}; }
__RV_F __m256i _mm256_setr_epi64x(long long a, long long b, long long c, long long d) { return (__m256i){a, b, c, d}; }
__RV_F __m256i _mm256_set_epi64x(long long d, long long c, long long b, long long a) { return (__m256i){a, b, c, d}; }
__RV_F __m256i _mm256_setr_epi32(int a, int b, int c, int d, int e, int f, int g, int h) { return (__m256i)(__v8si){a, b, c, d, e, f, g, h}; }
__RV_F __m256i _mm256_set_epi32(int h, int g, int f, int e, int d, int c, int b, int a) { return (__m256i)(__v8si){a, b, c, d, e, f, g, h}; }
__RV_F __m256 _mm256_set_m128(__m128 h, __m128 l) { return _mm256_insertf128_ps(_mm256_castps128_ps256(l), h, 1); }
__RV_F __m256d _mm256_set_m128d(__m128d h, __m128d l) { return _mm256_insertf128_pd(_mm256_castpd128_pd256(l), h, 1); }
__RV_F __m256i _mm256_set_m128i(__m128i h, __m128i l) { return _mm256_insertf128_si256(_mm256_castsi128_si256(l), h, 1); }
__RV_F __m256 _mm256_setr_m128(__m128 l, __m128 h) { return _mm256_set_m128(h, l); }
__RV_F __m256d _mm256_setr_m128d(__m128d l, __m128d h) { return _mm256_set_m128d(h, l); }
__RV_F __m256i _mm256_setr_m128i(__m128i l, __m128i h) { return _mm256_set_m128i(h, l); }
__RV_F __m256 _mm256_zextps128_ps256(__m128 a) { return _mm256_set_m128(_mm_setzero_ps(), a); }
__RV_F __m256d _mm256_zextpd128_pd256(__m128d a) { return _mm256_set_m128d(_mm_setzero_pd(), a); }
__RV_F __m256i _mm256_zextsi128_si256(__m128i a) { return _mm256_set_m128i(_mm_setzero_si128(), a); }
__RV_F __m256i _mm256_setr_epi16(short a, short b, short c, short d, short e, short f, short g, short h, short i, short j, short k, short l, short m, short n, short o, short p) {
  return _mm256_setr_m128i(_mm_setr_epi16(a, b, c, d, e, f, g, h), _mm_setr_epi16(i, j, k, l, m, n, o, p));
}
__RV_F __m256i _mm256_set_epi16(short p, short o, short n, short m, short l, short k, short j, short i, short h, short g, short f, short e, short d, short c, short b, short a) {
  return _mm256_setr_epi16(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p);
}
#define _mm256_setr_epi8(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P) \
  ((__m256i)(__v32qi){(char)(a), (char)(b), (char)(c), (char)(d), (char)(e), (char)(f), (char)(g), (char)(h),            \
                      (char)(i), (char)(j), (char)(k), (char)(l), (char)(m), (char)(n), (char)(o), (char)(p),            \
                      (char)(A), (char)(B), (char)(C), (char)(D), (char)(E), (char)(F), (char)(G), (char)(H),            \
                      (char)(I), (char)(J), (char)(K), (char)(L), (char)(M), (char)(N), (char)(O), (char)(P)})
#define _mm256_set_epi8(P, O, N, M, L, K, J, I, H, G, F, E, D, C, B, A, p, o, n, m, l, k, j, i, h, g, f, e, d, c, b, a) \
  _mm256_setr_epi8(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P)
__RV_F __m256 _mm256_load_ps(const float* p) { return *(const __m256*)p; }
__RV_F __m256d _mm256_load_pd(const double* p) { return *(const __m256d*)p; }
__RV_F __m256i _mm256_load_si256(const __m256i* p) { return *p; }
__RV_F __m256 _mm256_loadu_ps(const float* p) { return *(const __m256_u*)p; }
__RV_F __m256d _mm256_loadu_pd(const double* p) { return *(const __m256d_u*)p; }
__RV_F __m256i _mm256_loadu_si256(const __m256i_u* p) { return *p; }
__RV_F __m256i _mm256_lddqu_si256(const __m256i_u* p) { return *p; }
__RV_F void _mm256_store_ps(float* p, __m256 a) { *(__m256*)p = a; }
__RV_F void _mm256_store_pd(double* p, __m256d a) { *(__m256d*)p = a; }
__RV_F void _mm256_store_si256(__m256i* p, __m256i a) { *p = a; }
__RV_F void _mm256_storeu_ps(float* p, __m256 a) { *(__m256_u*)p = a; }
__RV_F void _mm256_storeu_pd(double* p, __m256d a) { *(__m256d_u*)p = a; }
__RV_F void _mm256_storeu_si256(__m256i_u* p, __m256i a) { *p = a; }
__RV_F void _mm256_stream_ps(float* p, __m256 a) { *(__m256*)p = a; }
__RV_F void _mm256_stream_pd(double* p, __m256d a) { *(__m256d*)p = a; }
__RV_F void _mm256_stream_si256(__m256i* p, __m256i a) { *p = a; }
__RV_F __m256 _mm256_loadu2_m128(const float* h, const float* l) { return _mm256_set_m128(_mm_loadu_ps(h), _mm_loadu_ps(l)); }
__RV_F __m256d _mm256_loadu2_m128d(const double* h, const double* l) { return _mm256_set_m128d(_mm_loadu_pd(h), _mm_loadu_pd(l)); }
__RV_F __m256i _mm256_loadu2_m128i(const __m128i_u* h, const __m128i_u* l) { return _mm256_set_m128i(*h, *l); }
__RV_F void _mm256_storeu2_m128(float* h, float* l, __m256 a) { _mm_storeu_ps(l, _mm256_castps256_ps128(a)), _mm_storeu_ps(h, _mm256_extractf128_ps(a, 1)); }
__RV_F void _mm256_storeu2_m128d(double* h, double* l, __m256d a) { _mm_storeu_pd(l, _mm256_castpd256_pd128(a)), _mm_storeu_pd(h, _mm256_extractf128_pd(a, 1)); }
__RV_F void _mm256_storeu2_m128i(__m128i_u* h, __m128i_u* l, __m256i a) { *l = _mm256_castsi256_si128(a), *h = _mm256_extractf128_si256(a, 1); }
__RV_F __m128 _mm_broadcast_ss(const float* p) { return _mm_set1_ps(*p); }
__RV_F __m256 _mm256_broadcast_ss(const float* p) { return _mm256_set1_ps(*p); }
__RV_F __m256d _mm256_broadcast_sd(const double* p) { return _mm256_set1_pd(*p); }
__RV_F __m256 _mm256_broadcast_ps(const __m128* p) { return _mm256_set_m128(*(const __m128_u*)p, *(const __m128_u*)p); }
__RV_F __m256d _mm256_broadcast_pd(const __m128d* p) { return _mm256_set_m128d(*(const __m128d_u*)p, *(const __m128d_u*)p); }
/* only the lanes of memory whose mask is negative are accessed */
#define __RV_MASKED(P, S, T, U, V, R, M, I, N)                                  \
  __RV_F V P##_maskload_##S(T const* p, M m) {                                 \
    R r = {0};                                                                 \
    int k;                                                                     \
    for (k = 0; k < N; k++)                                                    \
      if (((I)m)[k] < 0)                                                       \
        r[k] = ((const U*)p)[k];                                               \
    return (V)r;                                                               \
  }                                                                            \
  __RV_F void P##_maskstore_##S(T* p, M m, V a) {                              \
    int k;                                                                     \
    for (k = 0; k < N; k++)                                                    \
      if (((I)m)[k] < 0)                                                       \
        ((U*)p)[k] = ((R)a)[k];                                                \
  }
__RV_MASKED(_mm, ps, float, __rv_f32u, __m128, __v4sf, __m128i, __v4si, 4)
__RV_MASKED(_mm, pd, double, __rv_f64u, __m128d, __v2df, __m128i, __v2di, 2)
__RV_MASKED(_mm256, ps, float, __rv_f32u, __m256, __v8sf, __m256i, __v8si, 8)
__RV_MASKED(_mm256, pd, double, __rv_f64u, __m256d, __v4df, __m256i, __v4di, 4)
__RV_F int _mm_testz_ps(__m128 a, __m128 b) { return !_mm_movemask_ps(_mm_and_ps(a, b)); }
__RV_F int _mm_testc_ps(__m128 a, __m128 b) { return !_mm_movemask_ps(_mm_andnot_ps(a, b)); }
__RV_F int _mm_testnzc_ps(__m128 a, __m128 b) { return !_mm_testz_ps(a, b) && !_mm_testc_ps(a, b); }
__RV_F int _mm_testz_pd(__m128d a, __m128d b) { return !_mm_movemask_pd(_mm_and_pd(a, b)); }
__RV_F int _mm_testc_pd(__m128d a, __m128d b) { return !_mm_movemask_pd(_mm_andnot_pd(a, b)); }
__RV_F int _mm_testnzc_pd(__m128d a, __m128d b) { return !_mm_testz_pd(a, b) && !_mm_testc_pd(a, b); }
__RV_F int _mm256_testz_ps(__m256 a, __m256 b) { return !_mm256_movemask_ps(_mm256_and_ps(a, b)); }
__RV_F int _mm256_testc_ps(__m256 a, __m256 b) { return !_mm256_movemask_ps(_mm256_andnot_ps(a, b)); }
__RV_F int _mm256_testnzc_ps(__m256 a, __m256 b) { return !_mm256_testz_ps(a, b) && !_mm256_testc_ps(a, b); }
__RV_F int _mm256_testz_pd(__m256d a, __m256d b) { return !_mm256_movemask_pd(_mm256_and_pd(a, b)); }
__RV_F int _mm256_testc_pd(__m256d a, __m256d b) { return !_mm256_movemask_pd(_mm256_andnot_pd(a, b)); }
__RV_F int _mm256_testnzc_pd(__m256d a, __m256d b) { return !_mm256_testz_pd(a, b) && !_mm256_testc_pd(a, b); }
__RV_F int __rv_zero256(__m256 a) {
  return __rv_zero(_mm_or_si128((__m128i)_mm256_castps256_ps128(a), (__m128i)_mm256_extractf128_ps(a, 1)));
}
__RV_F int _mm256_testz_si256(__m256i a, __m256i b) { return __rv_zero256(_mm256_and_ps((__m256)a, (__m256)b)); }
__RV_F int _mm256_testc_si256(__m256i a, __m256i b) { return __rv_zero256(_mm256_andnot_ps((__m256)a, (__m256)b)); }
__RV_F int _mm256_testnzc_si256(__m256i a, __m256i b) { return !_mm256_testz_si256(a, b) && !_mm256_testc_si256(a, b); }
/* (the compiler places vzeroupper itself) */
__RV_F void _mm256_zeroupper(void) {}
__RV_F void _mm256_zeroall(void) {}
#define _mm256_extract_epi32(a, i) _mm_extract_epi32(_mm256_extractf128_si256(a, (i) >> 2), i)
#define _mm256_extract_epi16(a, i) _mm_extract_epi16(_mm256_extractf128_si256(a, (i) >> 3), i)
#define _mm256_extract_epi8(a, i) _mm_extract_epi8(_mm256_extractf128_si256(a, (i) >> 4), i)
#define __RV_INSERT(a, b, i, N, S) _mm256_insertf128_si256(a, N(_mm256_extractf128_si256(a, (i) >> (S)), b, i), (i) >> (S))
#define _mm256_insert_epi32(a, b, i) __RV_INSERT(a, b, i, _mm_insert_epi32, 2)
#define _mm256_insert_epi16(a, b, i) __RV_INSERT(a, b, i, _mm_insert_epi16, 3)
#define _mm256_insert_epi8(a, b, i) __RV_INSERT(a, b, i, _mm_insert_epi8, 4)
#ifdef __x86_64__
#define _mm256_extract_epi64(a, i) _mm_extract_epi64(_mm256_extractf128_si256(a, (i) >> 1), i)
#define _mm256_insert_epi64(a, b, i) __RV_INSERT(a, b, i, _mm_insert_epi64, 1)
#endif
#endif /* __AVX__ */

#ifdef __F16C__
__RV_F1(__m128, _mm_cvtph_ps, __m128i, 0x913)
__RV_F1(__m256, _mm256_cvtph_ps, __m128i, 0x913 | __RV_L)
#define _mm_cvtps_ph(a, i) __RV_X(__m128i, 0xd1d | __RV_R | __RV_I(i), (__m128)(a))
#define _mm256_cvtps_ph(a, i) __RV_X(__m128i, 0xd1d | __RV_R | __RV_L | __RV_I(i), (__m256)(a))
__RV_F float _cvtsh_ss(unsigned short a) { return _mm_cvtph_ps(_mm_cvtsi32_si128(a))[0]; }
#define _cvtss_sh(a, i) ((unsigned short)_mm_extract_epi16(_mm_cvtps_ph(_mm_set_ss(a), i), 0))
#endif

#ifdef __FMA__
#define __RV_FMA(P, S, V, N, B, T)                                             \
  __RV_F V P##_fmadd_##S(V a, V b, V c) {                                      \
    V r;                                                                       \
    int k;                                                                     \
    for (k = 0; k < N; k++)                                                    \
      r[k] = B(a[k], b[k], c[k]);                                              \
    return r;                                                                  \
  }                                                                            \
  __RV_F V P##_fmsub_##S(V a, V b, V c) { return P##_fmadd_##S(a, b, -(T)c); } \
  __RV_F V P##_fnmadd_##S(V a, V b, V c) { return P##_fmadd_##S(-(T)a, b, c); } \
  __RV_F V P##_fnmsub_##S(V a, V b, V c) { return P##_fmadd_##S(-(T)a, b, -(T)c); }
__RV_FMA(_mm, ps, __m128, 4, __builtin_fmaf, __m128)
__RV_FMA(_mm, pd, __m128d, 2, __builtin_fma, __m128d)
__RV_FMA(_mm256, ps, __m256, 8, __builtin_fmaf, __m256)
__RV_FMA(_mm256, pd, __m256d, 4, __builtin_fma, __m256d)
#define __RV_FMAS(N, S, V, B, A, C)                                            \
  __RV_F V _mm_##N##_##S(V a, V b, V c) {                                      \
    a[0] = B(A a[0], b[0], C c[0]);                                            \
    return a;                                                                  \
  }
__RV_FMAS(fmadd, ss, __m128, __builtin_fmaf, , )
__RV_FMAS(fmsub, ss, __m128, __builtin_fmaf, , -)
__RV_FMAS(fnmadd, ss, __m128, __builtin_fmaf, -, )
__RV_FMAS(fnmsub, ss, __m128, __builtin_fmaf, -, -)
__RV_FMAS(fmadd, sd, __m128d, __builtin_fma, , )
__RV_FMAS(fmsub, sd, __m128d, __builtin_fma, , -)
__RV_FMAS(fnmadd, sd, __m128d, __builtin_fma, -, )
__RV_FMAS(fnmsub, sd, __m128d, __builtin_fma, -, -)
/* the sign of c's even (addsub) or odd (subadd) lanes turned */
__RV_F __m128 _mm_fmaddsub_ps(__m128 a, __m128 b, __m128 c) { return _mm_fmadd_ps(a, b, _mm_xor_ps(c, _mm_setr_ps(-0.0f, 0, -0.0f, 0))); }
__RV_F __m128 _mm_fmsubadd_ps(__m128 a, __m128 b, __m128 c) { return _mm_fmadd_ps(a, b, _mm_xor_ps(c, _mm_setr_ps(0, -0.0f, 0, -0.0f))); }
__RV_F __m128d _mm_fmaddsub_pd(__m128d a, __m128d b, __m128d c) { return _mm_fmadd_pd(a, b, _mm_xor_pd(c, _mm_setr_pd(-0.0, 0))); }
__RV_F __m128d _mm_fmsubadd_pd(__m128d a, __m128d b, __m128d c) { return _mm_fmadd_pd(a, b, _mm_xor_pd(c, _mm_setr_pd(0, -0.0))); }
__RV_F __m256 _mm256_fmaddsub_ps(__m256 a, __m256 b, __m256 c) { return _mm256_fmadd_ps(a, b, _mm256_xor_ps(c, _mm256_setr_ps(-0.0f, 0, -0.0f, 0, -0.0f, 0, -0.0f, 0))); }
__RV_F __m256 _mm256_fmsubadd_ps(__m256 a, __m256 b, __m256 c) { return _mm256_fmadd_ps(a, b, _mm256_xor_ps(c, _mm256_setr_ps(0, -0.0f, 0, -0.0f, 0, -0.0f, 0, -0.0f))); }
__RV_F __m256d _mm256_fmaddsub_pd(__m256d a, __m256d b, __m256d c) { return _mm256_fmadd_pd(a, b, _mm256_xor_pd(c, _mm256_setr_pd(-0.0, 0, -0.0, 0))); }
__RV_F __m256d _mm256_fmsubadd_pd(__m256d a, __m256d b, __m256d c) { return _mm256_fmadd_pd(a, b, _mm256_xor_pd(c, _mm256_setr_pd(0, -0.0, 0, -0.0))); }
#endif

#ifdef __AVX2__
#include <avx2intrin.h>
#endif
#ifdef __AVX512F__
#include <avx512intrin.h>
#endif
#endif
