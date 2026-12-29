/* rivr - Intel's intrinsic functions: SSE2
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_EMMINTRIN_H
#define _RIVR_EMMINTRIN_H
#include <xmmintrin.h>
#if !defined(__SSE2__)
#error "emmintrin.h needs SSE2 (i386: --cpu +sse2)"
#endif

typedef double __m128d __attribute__((__vector_size__(16), __may_alias__));
typedef double __m128d_u __attribute__((__vector_size__(16), __may_alias__, __aligned__(1)));
typedef long long __m128i __attribute__((__vector_size__(16), __may_alias__));
typedef long long __m128i_u __attribute__((__vector_size__(16), __may_alias__, __aligned__(1)));
#define _MM_SHUFFLE2(b, a) ((b) << 1 | (a))

/* doubles */
__RV_FO(__m128d, _mm_add_pd, __v2df, +)
__RV_FO(__m128d, _mm_sub_pd, __v2df, -)
__RV_FO(__m128d, _mm_mul_pd, __v2df, *)
__RV_FO(__m128d, _mm_div_pd, __v2df, /)
__RV_F2(__m128d, _mm_add_sd, __m128d, 0x758)
__RV_F2(__m128d, _mm_sub_sd, __m128d, 0x75c)
__RV_F2(__m128d, _mm_mul_sd, __m128d, 0x759)
__RV_F2(__m128d, _mm_div_sd, __m128d, 0x75e)
__RV_F2(__m128d, _mm_min_sd, __m128d, 0x75d)
__RV_F2(__m128d, _mm_max_sd, __m128d, 0x75f)
__RV_F2(__m128d, _mm_min_pd, __m128d, 0x55d)
__RV_F2(__m128d, _mm_max_pd, __m128d, 0x55f)
__RV_F1(__m128d, _mm_sqrt_pd, __m128d, 0x551)
__RV_F2(__m128d, _mm_sqrt_sd, __m128d, 0x751)
__RV_F2(__m128d, _mm_and_pd, __m128d, 0x554)
__RV_F2(__m128d, _mm_andnot_pd, __m128d, 0x555)
__RV_F2(__m128d, _mm_or_pd, __m128d, 0x556)
__RV_F2(__m128d, _mm_xor_pd, __m128d, 0x557)
__RV_F2(__m128d, _mm_unpacklo_pd, __m128d, 0x514)
__RV_F2(__m128d, _mm_unpackhi_pd, __m128d, 0x515)
__RV_F2(__m128d, _mm_move_sd, __m128d, 0x710)
__RV_F2(__m128d, _mm_cmpeq_pd, __m128d, 0x5c2 | __RV_I(0))
__RV_F2(__m128d, _mm_cmplt_pd, __m128d, 0x5c2 | __RV_I(1))
__RV_F2(__m128d, _mm_cmple_pd, __m128d, 0x5c2 | __RV_I(2))
__RV_F2(__m128d, _mm_cmpunord_pd, __m128d, 0x5c2 | __RV_I(3))
__RV_F2(__m128d, _mm_cmpneq_pd, __m128d, 0x5c2 | __RV_I(4))
__RV_F2(__m128d, _mm_cmpnlt_pd, __m128d, 0x5c2 | __RV_I(5))
__RV_F2(__m128d, _mm_cmpnle_pd, __m128d, 0x5c2 | __RV_I(6))
__RV_F2(__m128d, _mm_cmpord_pd, __m128d, 0x5c2 | __RV_I(7))
__RV_FR(__m128d, _mm_cmpgt_pd, __m128d, 0x5c2 | __RV_I(1))
__RV_FR(__m128d, _mm_cmpge_pd, __m128d, 0x5c2 | __RV_I(2))
__RV_FR(__m128d, _mm_cmpngt_pd, __m128d, 0x5c2 | __RV_I(5))
__RV_FR(__m128d, _mm_cmpnge_pd, __m128d, 0x5c2 | __RV_I(6))
__RV_F2(__m128d, _mm_cmpeq_sd, __m128d, 0x7c2 | __RV_I(0))
__RV_F2(__m128d, _mm_cmplt_sd, __m128d, 0x7c2 | __RV_I(1))
__RV_F2(__m128d, _mm_cmple_sd, __m128d, 0x7c2 | __RV_I(2))
__RV_F2(__m128d, _mm_cmpunord_sd, __m128d, 0x7c2 | __RV_I(3))
__RV_F2(__m128d, _mm_cmpneq_sd, __m128d, 0x7c2 | __RV_I(4))
__RV_F2(__m128d, _mm_cmpnlt_sd, __m128d, 0x7c2 | __RV_I(5))
__RV_F2(__m128d, _mm_cmpnle_sd, __m128d, 0x7c2 | __RV_I(6))
__RV_F2(__m128d, _mm_cmpord_sd, __m128d, 0x7c2 | __RV_I(7))
__RV_F __m128d _mm_cmpgt_sd(__m128d a, __m128d b) { return _mm_move_sd(a, _mm_cmplt_sd(b, a)); }
__RV_F __m128d _mm_cmpge_sd(__m128d a, __m128d b) { return _mm_move_sd(a, _mm_cmple_sd(b, a)); }
__RV_F __m128d _mm_cmpngt_sd(__m128d a, __m128d b) { return _mm_move_sd(a, _mm_cmpnlt_sd(b, a)); }
__RV_F __m128d _mm_cmpnge_sd(__m128d a, __m128d b) { return _mm_move_sd(a, _mm_cmpnle_sd(b, a)); }
__RV_COMI(sd, __m128d)
#define _mm_shuffle_pd(a, b, i) __RV_X(__m128d, 0x5c6 | __RV_I(i), (__m128d)(a), (__m128d)(b))
__RV_F1(int, _mm_movemask_pd, __m128d, 0x550)
__RV_F double _mm_cvtsd_f64(__m128d a) { return a[0]; }
__RV_F __m128d _mm_setzero_pd(void) { return (__m128d){0}; }
__RV_F __m128d _mm_undefined_pd(void) { return _mm_setzero_pd(); }
__RV_F __m128d _mm_set1_pd(double a) { return __RV_X(__m128d, 0, a); }
__RV_F __m128d _mm_set_pd1(double a) { return _mm_set1_pd(a); }
__RV_F __m128d _mm_set_sd(double a) { return _mm_move_sd(_mm_setzero_pd(), _mm_set1_pd(a)); }
__RV_F __m128d _mm_setr_pd(double a, double b) { return (__m128d){a, b}; }
__RV_F __m128d _mm_set_pd(double b, double a) { return (__m128d){a, b}; }
__RV_F __m128d _mm_load_pd(const double* p) { return *(const __m128d*)p; }
__RV_F __m128d _mm_loadu_pd(const double* p) { return *(const __m128d_u*)p; }
__RV_F __m128d _mm_load1_pd(const double* p) { return __RV_X(__m128d, 0x56c, *(const __rv_m64u*)p, *(const __rv_m64u*)p); }
__RV_F __m128d _mm_load_pd1(const double* p) { return _mm_load1_pd(p); }
__RV_F __m128d _mm_load_sd(const double* p) { return __RV_LOAD(__m128d, p); }
__RV_F __m128d _mm_loadr_pd(const double* p) { return _mm_shuffle_pd(*(const __m128d*)p, *(const __m128d*)p, 1); }
__RV_F __m128d _mm_loadh_pd(__m128d a, const double* p) { return __RV_X(__m128d, 0x56c, a, *(const __rv_m64u*)p); }
__RV_F __m128d _mm_loadl_pd(__m128d a, const double* p) { return __RV_X(__m128d, 0x710, a, *(const __rv_m64u*)p); }
__RV_F void _mm_store_pd(double* p, __m128d a) { *(__m128d*)p = a; }
__RV_F void _mm_storeu_pd(double* p, __m128d a) { *(__m128d_u*)p = a; }
__RV_F void _mm_stream_pd(double* p, __m128d a) { *(__m128d*)p = a; }
__RV_F void _mm_store_sd(double* p, __m128d a) { __RV_LOW(p, a); }
__RV_F void _mm_storel_pd(double* p, __m128d a) { __RV_LOW(p, a); }
__RV_F void _mm_storeh_pd(double* p, __m128d a) { __RV_HIGH(p, a); }
__RV_F void _mm_store1_pd(double* p, __m128d a) { *(__m128d*)p = _mm_unpacklo_pd(a, a); }
__RV_F void _mm_store_pd1(double* p, __m128d a) { _mm_store1_pd(p, a); }
__RV_F void _mm_storer_pd(double* p, __m128d a) { *(__m128d*)p = _mm_shuffle_pd(a, a, 1); }

/* conversions */
__RV_F1(__m128d, _mm_cvtps_pd, __m128, 0x45a)
__RV_F1(__m128, _mm_cvtpd_ps, __m128d, 0x55a)
__RV_F1(__m128, _mm_cvtepi32_ps, __m128i, 0x45b)
__RV_F1(__m128i, _mm_cvtps_epi32, __m128, 0x55b)
__RV_F1(__m128i, _mm_cvttps_epi32, __m128, 0x65b)
__RV_F1(__m128d, _mm_cvtepi32_pd, __m128i, 0x6e6)
__RV_F1(__m128i, _mm_cvtpd_epi32, __m128d, 0x7e6)
__RV_F1(__m128i, _mm_cvttpd_epi32, __m128d, 0x5e6)
__RV_F1(int, _mm_cvtsd_si32, __m128d, 0x72d)
__RV_F1(int, _mm_cvttsd_si32, __m128d, 0x72c)
__RV_F __m128 _mm_cvtsd_ss(__m128 a, __m128d b) { return __RV_X(__m128, 0x75a, a, b); }
__RV_F __m128d _mm_cvtss_sd(__m128d a, __m128 b) { return __RV_X(__m128d, 0x65a, a, b); }
__RV_F __m128d _mm_cvtsi32_sd(__m128d a, int b) { return __RV_X(__m128d, 0x72a, a, b); }
__RV_F __m128i _mm_cvtsi32_si128(int a) { return __RV_X(__m128i, 0x56e | __RV_1, a); }
__RV_F1(int, _mm_cvtsi128_si32, __m128i, 0x57e | __RV_R)
#ifdef __x86_64__
__RV_F1(long long, _mm_cvtsd_si64, __m128d, 0x72d | __RV_W)
__RV_F1(long long, _mm_cvttsd_si64, __m128d, 0x72c | __RV_W)
__RV_F __m128d _mm_cvtsi64_sd(__m128d a, long long b) { return __RV_X(__m128d, 0x72a | __RV_W, a, b); }
__RV_F __m128i _mm_cvtsi64_si128(long long a) { return __RV_X(__m128i, 0x56e | __RV_W | __RV_1, a); }
__RV_F1(long long, _mm_cvtsi128_si64, __m128i, 0x57e | __RV_W | __RV_R)
#define _mm_cvtsd_si64x _mm_cvtsd_si64
#define _mm_cvttsd_si64x _mm_cvttsd_si64
#define _mm_cvtsi64x_sd _mm_cvtsi64_sd
#define _mm_cvtsi64x_si128 _mm_cvtsi64_si128
#define _mm_cvtsi128_si64x _mm_cvtsi128_si64
#endif
__RV_F __m128 _mm_castpd_ps(__m128d a) { return (__m128)a; }
__RV_F __m128i _mm_castpd_si128(__m128d a) { return (__m128i)a; }
__RV_F __m128d _mm_castps_pd(__m128 a) { return (__m128d)a; }
__RV_F __m128i _mm_castps_si128(__m128 a) { return (__m128i)a; }
__RV_F __m128 _mm_castsi128_ps(__m128i a) { return (__m128)a; }
__RV_F __m128d _mm_castsi128_pd(__m128i a) { return (__m128d)a; }

/* integers */
__RV_FO(__m128i, _mm_add_epi8, __v16qu, +)
__RV_FO(__m128i, _mm_add_epi16, __v8hu, +)
__RV_FO(__m128i, _mm_add_epi32, __v4su, +)
__RV_FO(__m128i, _mm_add_epi64, __v2du, +)
__RV_FO(__m128i, _mm_sub_epi8, __v16qu, -)
__RV_FO(__m128i, _mm_sub_epi16, __v8hu, -)
__RV_FO(__m128i, _mm_sub_epi32, __v4su, -)
__RV_FO(__m128i, _mm_sub_epi64, __v2du, -)
__RV_FO(__m128i, _mm_mullo_epi16, __v8hu, *)
__RV_F2(__m128i, _mm_adds_epi8, __m128i, 0x5ec)
__RV_F2(__m128i, _mm_adds_epi16, __m128i, 0x5ed)
__RV_F2(__m128i, _mm_adds_epu8, __m128i, 0x5dc)
__RV_F2(__m128i, _mm_adds_epu16, __m128i, 0x5dd)
__RV_F2(__m128i, _mm_subs_epi8, __m128i, 0x5e8)
__RV_F2(__m128i, _mm_subs_epi16, __m128i, 0x5e9)
__RV_F2(__m128i, _mm_subs_epu8, __m128i, 0x5d8)
__RV_F2(__m128i, _mm_subs_epu16, __m128i, 0x5d9)
__RV_F2(__m128i, _mm_mulhi_epi16, __m128i, 0x5e5)
__RV_F2(__m128i, _mm_mulhi_epu16, __m128i, 0x5e4)
__RV_F2(__m128i, _mm_mul_epu32, __m128i, 0x5f4)
__RV_F2(__m128i, _mm_madd_epi16, __m128i, 0x5f5)
__RV_F2(__m128i, _mm_sad_epu8, __m128i, 0x5f6)
__RV_F2(__m128i, _mm_avg_epu8, __m128i, 0x5e0)
__RV_F2(__m128i, _mm_avg_epu16, __m128i, 0x5e3)
__RV_F2(__m128i, _mm_max_epi16, __m128i, 0x5ee)
__RV_F2(__m128i, _mm_max_epu8, __m128i, 0x5de)
__RV_F2(__m128i, _mm_min_epi16, __m128i, 0x5ea)
__RV_F2(__m128i, _mm_min_epu8, __m128i, 0x5da)
__RV_FO(__m128i, _mm_and_si128, __v16qu, &)
__RV_FO(__m128i, _mm_or_si128, __v16qu, |)
__RV_FO(__m128i, _mm_xor_si128, __v16qu, ^)
__RV_F __m128i _mm_andnot_si128(__m128i a, __m128i b) { return (__m128i)(~(__v16qu)a & (__v16qu)b); }
__RV_FO(__m128i, _mm_cmpeq_epi8, __v16qs, ==)
__RV_FO(__m128i, _mm_cmpeq_epi16, __v8hi, ==)
__RV_FO(__m128i, _mm_cmpeq_epi32, __v4si, ==)
__RV_FO(__m128i, _mm_cmpgt_epi8, __v16qs, >)
__RV_FO(__m128i, _mm_cmpgt_epi16, __v8hi, >)
__RV_FO(__m128i, _mm_cmpgt_epi32, __v4si, >)
__RV_FO(__m128i, _mm_cmplt_epi8, __v16qs, <)
__RV_FO(__m128i, _mm_cmplt_epi16, __v8hi, <)
__RV_FO(__m128i, _mm_cmplt_epi32, __v4si, <)
__RV_F2(__m128i, _mm_packs_epi16, __m128i, 0x563)
__RV_F2(__m128i, _mm_packs_epi32, __m128i, 0x56b)
__RV_F2(__m128i, _mm_packus_epi16, __m128i, 0x567)
__RV_F2(__m128i, _mm_unpacklo_epi8, __m128i, 0x560)
__RV_F2(__m128i, _mm_unpacklo_epi16, __m128i, 0x561)
__RV_F2(__m128i, _mm_unpacklo_epi32, __m128i, 0x562)
__RV_F2(__m128i, _mm_unpacklo_epi64, __m128i, 0x56c)
__RV_F2(__m128i, _mm_unpackhi_epi8, __m128i, 0x568)
__RV_F2(__m128i, _mm_unpackhi_epi16, __m128i, 0x569)
__RV_F2(__m128i, _mm_unpackhi_epi32, __m128i, 0x56a)
__RV_F2(__m128i, _mm_unpackhi_epi64, __m128i, 0x56d)
#define _mm_shuffle_epi32(a, i) __RV_X(__m128i, 0x570 | __RV_1 | __RV_I(i), (__m128i)(a))
#define _mm_shufflehi_epi16(a, i) __RV_X(__m128i, 0x670 | __RV_1 | __RV_I(i), (__m128i)(a))
#define _mm_shufflelo_epi16(a, i) __RV_X(__m128i, 0x770 | __RV_1 | __RV_I(i), (__m128i)(a))
#define _mm_insert_epi16(a, b, i) __RV_X(__m128i, 0x5c4 | __RV_I((i) & 7), (__m128i)(a), (int)(b))
#define _mm_extract_epi16(a, i) __RV_X(int, 0x5c5 | __RV_1 | __RV_I((i) & 7), (__m128i)(a))
#define _mm_bslli_si128(a, i) __RV_X(__m128i, 0x573 | __RV_G(7) | __RV_I((i) & 255), (__m128i)(a))
#define _mm_bsrli_si128(a, i) __RV_X(__m128i, 0x573 | __RV_G(3) | __RV_I((i) & 255), (__m128i)(a))
#define _mm_slli_si128 _mm_bslli_si128
#define _mm_srli_si128 _mm_bsrli_si128
/* counts of at least the lanes' width shift all bits out */
#define __RV_SHIFTS(P, M, V8, S8, V4, S4, V2)                                                                    \
  __RV_F M P##_slli_epi16(M a, int n) { return (unsigned)n > 15 ? (M){0} : (M)((V8)a << n); }                    \
  __RV_F M P##_slli_epi32(M a, int n) { return (unsigned)n > 31 ? (M){0} : (M)((V4)a << n); }                    \
  __RV_F M P##_slli_epi64(M a, int n) { return (unsigned)n > 63 ? (M){0} : (M)((V2)a << n); }                    \
  __RV_F M P##_srli_epi16(M a, int n) { return (unsigned)n > 15 ? (M){0} : (M)((V8)a >> n); }                    \
  __RV_F M P##_srli_epi32(M a, int n) { return (unsigned)n > 31 ? (M){0} : (M)((V4)a >> n); }                    \
  __RV_F M P##_srli_epi64(M a, int n) { return (unsigned)n > 63 ? (M){0} : (M)((V2)a >> n); }                    \
  __RV_F M P##_srai_epi16(M a, int n) { return (M)((S8)a >> ((unsigned)n > 15 ? 15 : n)); }                      \
  __RV_F M P##_srai_epi32(M a, int n) { return (M)((S4)a >> ((unsigned)n > 31 ? 31 : n)); }
__RV_SHIFTS(_mm, __m128i, __v8hu, __v8hi, __v4su, __v4si, __v2du)
__RV_F2(__m128i, _mm_sll_epi16, __m128i, 0x5f1)
__RV_F2(__m128i, _mm_sll_epi32, __m128i, 0x5f2)
__RV_F2(__m128i, _mm_sll_epi64, __m128i, 0x5f3)
__RV_F2(__m128i, _mm_srl_epi16, __m128i, 0x5d1)
__RV_F2(__m128i, _mm_srl_epi32, __m128i, 0x5d2)
__RV_F2(__m128i, _mm_srl_epi64, __m128i, 0x5d3)
__RV_F2(__m128i, _mm_sra_epi16, __m128i, 0x5e1)
__RV_F2(__m128i, _mm_sra_epi32, __m128i, 0x5e2)
__RV_F1(int, _mm_movemask_epi8, __m128i, 0x5d7)
__RV_F1(__m128i, _mm_move_epi64, __m128i, 0x67e)

__RV_F __m128i _mm_setzero_si128(void) { return (__m128i){0}; }
__RV_F __m128i _mm_undefined_si128(void) { return _mm_setzero_si128(); }
__RV_F __m128i _mm_set1_epi8(char a) { return (__m128i)__RV_X(__v16qi, 0, a); }
__RV_F __m128i _mm_set1_epi16(short a) { return (__m128i)__RV_X(__v8hi, 0, a); }
__RV_F __m128i _mm_set1_epi32(int a) { return (__m128i)__RV_X(__v4si, 0, a); }
__RV_F __m128i _mm_set1_epi64x(long long a) { return (__m128i){a, a}; }
__RV_F __m128i _mm_set_epi64x(long long b, long long a) { return (__m128i){a, b}; }
__RV_F __m128i _mm_setr_epi32(int a, int b, int c, int d) { return (__m128i)(__v4si){a, b, c, d}; }
__RV_F __m128i _mm_set_epi32(int d, int c, int b, int a) { return (__m128i)(__v4si){a, b, c, d}; }
__RV_F __m128i _mm_setr_epi16(short a, short b, short c, short d, short e, short f, short g, short h) { return (__m128i)(__v8hi){a, b, c, d, e, f, g, h}; }
__RV_F __m128i _mm_set_epi16(short h, short g, short f, short e, short d, short c, short b, short a) { return (__m128i)(__v8hi){a, b, c, d, e, f, g, h}; }
__RV_F __m128i _mm_setr_epi8(char a, char b, char c, char d, char e, char f, char g, char h, char i, char j, char k, char l, char m, char n, char o, char p) {
  return (__m128i)(__v16qi){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p};
}
__RV_F __m128i _mm_set_epi8(char p, char o, char n, char m, char l, char k, char j, char i, char h, char g, char f, char e, char d, char c, char b, char a) {
  return (__m128i)(__v16qi){a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p};
}
__RV_F __m128i _mm_load_si128(const __m128i* p) { return *p; }
__RV_F __m128i _mm_loadu_si128(const __m128i_u* p) { return *p; }
__RV_F void _mm_store_si128(__m128i* p, __m128i a) { *p = a; }
__RV_F void _mm_storeu_si128(__m128i_u* p, __m128i a) { *p = a; }
__RV_F void _mm_stream_si128(__m128i* p, __m128i a) { *p = a; }
typedef long long __rv_i64u __attribute__((__aligned__(1), __may_alias__));
typedef short __rv_i16u __attribute__((__aligned__(1), __may_alias__));
__RV_F __m128i _mm_loadl_epi64(const __m128i_u* p) { return __RV_LOAD(__m128i, p); }
__RV_F void _mm_storel_epi64(__m128i_u* p, __m128i a) { __RV_LOW(p, a); }
__RV_F __m128i _mm_loadu_si64(const void* p) { return __RV_LOAD(__m128i, p); }
__RV_F __m128i _mm_loadu_si32(const void* p) { return _mm_cvtsi32_si128(*(const __rv_i32u*)p); }
__RV_F __m128i _mm_loadu_si16(const void* p) { return _mm_cvtsi32_si128((unsigned short)*(const __rv_i16u*)p); }
__RV_F void _mm_storeu_si64(void* p, __m128i a) { __RV_LOW(p, a); }
__RV_F void _mm_storeu_si32(void* p, __m128i a) { *(__rv_i32u*)p = _mm_cvtsi128_si32(a); }
__RV_F void _mm_storeu_si16(void* p, __m128i a) { *(__rv_i16u*)p = (short)_mm_cvtsi128_si32(a); }
__RV_F2(__m64, _mm_add_si64, __m64, 0x5d4)
__RV_F2(__m64, _mm_sub_si64, __m64, 0x5fb)
__RV_F2(__m64, _mm_mul_su32, __m64, 0x5f4)
__RV_F1(__m64, _mm_cvtpd_pi32, __m128d, 0x7e6)
__RV_F1(__m64, _mm_cvttpd_pi32, __m128d, 0x5e6)
__RV_F1(__m128d, _mm_cvtpi32_pd, __m64, 0x6e6)
__RV_F __m64 _mm_movepi64_pi64(__m128i a) { return __RV_X(__m64, 0, a); }
__RV_F1(__m128i, _mm_movpi64_epi64, __m64, 0x67e)
__RV_F2(__m128i, _mm_setr_epi64, __m64, 0x56c)
__RV_F __m128i _mm_set_epi64(__m64 b, __m64 a) { return _mm_setr_epi64(a, b); }
__RV_F __m128i _mm_set1_epi64(__m64 a) { return _mm_setr_epi64(a, a); }
__RV_F void _mm_maskmoveu_si128(__m128i a, __m128i m, char* p) {
  int k, s = _mm_movemask_epi8(m);
  for (k = 0; k < 16; k++)
    if (s >> k & 1)
      p[k] = ((__v16qi)a)[k];
}
__RV_F void _mm_stream_si32(int* p, int a) { *(__rv_i32u*)p = a; }
__RV_F void _mm_stream_si64(long long* p, long long a) { *(__rv_i64u*)p = a; }
__RV_F void _mm_clflush(const void* p) { __asm__ __volatile__("clflush %0" : : "m"(*(const char*)p)); }
__RV_F void _mm_lfence(void) { __asm__ __volatile__("lfence" : : : "memory"); }
__RV_F void _mm_mfence(void) { __asm__ __volatile__("mfence" : : : "memory"); }
#endif
