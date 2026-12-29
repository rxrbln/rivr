/* rivr - Intel's intrinsic functions (Software Developer's Manual, volume 2): SSE
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_XMMINTRIN_H
#define _RIVR_XMMINTRIN_H
#if !defined(__SSE__)
#error "xmmintrin.h needs SSE (i386: --cpu +sse2)"
#endif
#include <mm_malloc.h>
#include <mmintrin.h>

typedef float __m128 __attribute__((__vector_size__(16), __may_alias__));
typedef float __m128_u __attribute__((__vector_size__(16), __may_alias__, __aligned__(1)));
typedef float __v4sf __attribute__((__vector_size__(16)));
typedef double __v2df __attribute__((__vector_size__(16)));
typedef long long __v2di __attribute__((__vector_size__(16)));
typedef unsigned long long __v2du __attribute__((__vector_size__(16)));
typedef unsigned __v4su __attribute__((__vector_size__(16)));
typedef short __v8hi __attribute__((__vector_size__(16)));
typedef unsigned short __v8hu __attribute__((__vector_size__(16)));
typedef char __v16qi __attribute__((__vector_size__(16)));
typedef signed char __v16qs __attribute__((__vector_size__(16)));
typedef unsigned char __v16qu __attribute__((__vector_size__(16)));

#define _MM_SHUFFLE(d, c, b, a) ((d) << 6 | (c) << 4 | (b) << 2 | (a))
#define _MM_EXCEPT_MASK 0x3f
#define _MM_EXCEPT_INVALID 0x01
#define _MM_EXCEPT_DENORM 0x02
#define _MM_EXCEPT_DIV_ZERO 0x04
#define _MM_EXCEPT_OVERFLOW 0x08
#define _MM_EXCEPT_UNDERFLOW 0x10
#define _MM_EXCEPT_INEXACT 0x20
#define _MM_MASK_MASK 0x1f80
#define _MM_MASK_INVALID 0x0080
#define _MM_MASK_DENORM 0x0100
#define _MM_MASK_DIV_ZERO 0x0200
#define _MM_MASK_OVERFLOW 0x0400
#define _MM_MASK_UNDERFLOW 0x0800
#define _MM_MASK_INEXACT 0x1000
#define _MM_ROUND_MASK 0x6000
#define _MM_ROUND_NEAREST 0x0000
#define _MM_ROUND_DOWN 0x2000
#define _MM_ROUND_UP 0x4000
#define _MM_ROUND_TOWARD_ZERO 0x6000
#define _MM_FLUSH_ZERO_MASK 0x8000
#define _MM_FLUSH_ZERO_ON 0x8000
#define _MM_FLUSH_ZERO_OFF 0x0000
enum _mm_hint { _MM_HINT_NTA = 0,
                _MM_HINT_T2 = 1,
                _MM_HINT_T1 = 2,
                _MM_HINT_T0 = 3 };
#define _mm_prefetch(p, h) __builtin_prefetch((const void*)(p), 0, (int)(h) & 3)

__RV_FO(__m128, _mm_add_ps, __v4sf, +)
__RV_FO(__m128, _mm_sub_ps, __v4sf, -)
__RV_FO(__m128, _mm_mul_ps, __v4sf, *)
__RV_FO(__m128, _mm_div_ps, __v4sf, /)
__RV_F2(__m128, _mm_add_ss, __m128, 0x658)
__RV_F2(__m128, _mm_sub_ss, __m128, 0x65c)
__RV_F2(__m128, _mm_mul_ss, __m128, 0x659)
__RV_F2(__m128, _mm_div_ss, __m128, 0x65e)
__RV_F2(__m128, _mm_min_ss, __m128, 0x65d)
__RV_F2(__m128, _mm_max_ss, __m128, 0x65f)
__RV_F2(__m128, _mm_min_ps, __m128, 0x45d)
__RV_F2(__m128, _mm_max_ps, __m128, 0x45f)
__RV_F1(__m128, _mm_sqrt_ps, __m128, 0x451)
__RV_F1(__m128, _mm_rsqrt_ps, __m128, 0x452)
__RV_F1(__m128, _mm_rcp_ps, __m128, 0x453)
__RV_F __m128 _mm_sqrt_ss(__m128 a) { return __RV_X(__m128, 0x651, a, a); }
__RV_F __m128 _mm_rsqrt_ss(__m128 a) { return __RV_X(__m128, 0x652, a, a); }
__RV_F __m128 _mm_rcp_ss(__m128 a) { return __RV_X(__m128, 0x653, a, a); }
__RV_F2(__m128, _mm_and_ps, __m128, 0x454)
__RV_F2(__m128, _mm_andnot_ps, __m128, 0x455)
__RV_F2(__m128, _mm_or_ps, __m128, 0x456)
__RV_F2(__m128, _mm_xor_ps, __m128, 0x457)
__RV_F2(__m128, _mm_unpacklo_ps, __m128, 0x414)
__RV_F2(__m128, _mm_unpackhi_ps, __m128, 0x415)
__RV_F2(__m128, _mm_movehl_ps, __m128, 0x412)
__RV_F2(__m128, _mm_movelh_ps, __m128, 0x416)
__RV_F2(__m128, _mm_move_ss, __m128, 0x610)
__RV_F2(__m128, _mm_cmpeq_ps, __m128, 0x4c2 | __RV_I(0))
__RV_F2(__m128, _mm_cmplt_ps, __m128, 0x4c2 | __RV_I(1))
__RV_F2(__m128, _mm_cmple_ps, __m128, 0x4c2 | __RV_I(2))
__RV_F2(__m128, _mm_cmpunord_ps, __m128, 0x4c2 | __RV_I(3))
__RV_F2(__m128, _mm_cmpneq_ps, __m128, 0x4c2 | __RV_I(4))
__RV_F2(__m128, _mm_cmpnlt_ps, __m128, 0x4c2 | __RV_I(5))
__RV_F2(__m128, _mm_cmpnle_ps, __m128, 0x4c2 | __RV_I(6))
__RV_F2(__m128, _mm_cmpord_ps, __m128, 0x4c2 | __RV_I(7))
__RV_FR(__m128, _mm_cmpgt_ps, __m128, 0x4c2 | __RV_I(1))
__RV_FR(__m128, _mm_cmpge_ps, __m128, 0x4c2 | __RV_I(2))
__RV_FR(__m128, _mm_cmpngt_ps, __m128, 0x4c2 | __RV_I(5))
__RV_FR(__m128, _mm_cmpnge_ps, __m128, 0x4c2 | __RV_I(6))
__RV_F2(__m128, _mm_cmpeq_ss, __m128, 0x6c2 | __RV_I(0))
__RV_F2(__m128, _mm_cmplt_ss, __m128, 0x6c2 | __RV_I(1))
__RV_F2(__m128, _mm_cmple_ss, __m128, 0x6c2 | __RV_I(2))
__RV_F2(__m128, _mm_cmpunord_ss, __m128, 0x6c2 | __RV_I(3))
__RV_F2(__m128, _mm_cmpneq_ss, __m128, 0x6c2 | __RV_I(4))
__RV_F2(__m128, _mm_cmpnlt_ss, __m128, 0x6c2 | __RV_I(5))
__RV_F2(__m128, _mm_cmpnle_ss, __m128, 0x6c2 | __RV_I(6))
__RV_F2(__m128, _mm_cmpord_ss, __m128, 0x6c2 | __RV_I(7))
__RV_F __m128 _mm_cmpgt_ss(__m128 a, __m128 b) { return _mm_move_ss(a, _mm_cmplt_ss(b, a)); }
__RV_F __m128 _mm_cmpge_ss(__m128 a, __m128 b) { return _mm_move_ss(a, _mm_cmple_ss(b, a)); }
__RV_F __m128 _mm_cmpngt_ss(__m128 a, __m128 b) { return _mm_move_ss(a, _mm_cmpnlt_ss(b, a)); }
__RV_F __m128 _mm_cmpnge_ss(__m128 a, __m128 b) { return _mm_move_ss(a, _mm_cmpnle_ss(b, a)); }
#define __RV_COMI(S, T)                                                        \
  __RV_F int _mm_comieq_##S(T a, T b) { return a[0] == b[0]; }                 \
  __RV_F int _mm_comilt_##S(T a, T b) { return a[0] < b[0]; }                  \
  __RV_F int _mm_comile_##S(T a, T b) { return a[0] <= b[0]; }                 \
  __RV_F int _mm_comigt_##S(T a, T b) { return a[0] > b[0]; }                  \
  __RV_F int _mm_comige_##S(T a, T b) { return a[0] >= b[0]; }                 \
  __RV_F int _mm_comineq_##S(T a, T b) { return a[0] != b[0]; }                \
  __RV_F int _mm_ucomieq_##S(T a, T b) { return a[0] == b[0]; }                \
  __RV_F int _mm_ucomilt_##S(T a, T b) { return a[0] < b[0]; }                 \
  __RV_F int _mm_ucomile_##S(T a, T b) { return a[0] <= b[0]; }                \
  __RV_F int _mm_ucomigt_##S(T a, T b) { return a[0] > b[0]; }                 \
  __RV_F int _mm_ucomige_##S(T a, T b) { return a[0] >= b[0]; }                \
  __RV_F int _mm_ucomineq_##S(T a, T b) { return a[0] != b[0]; }
__RV_COMI(ss, __m128)
#define _mm_shuffle_ps(a, b, i) __RV_X(__m128, 0x4c6 | __RV_I(i), (__m128)(a), (__m128)(b))
__RV_F1(int, _mm_movemask_ps, __m128, 0x450)
__RV_F1(int, _mm_cvtss_si32, __m128, 0x62d)
__RV_F1(int, _mm_cvttss_si32, __m128, 0x62c)
__RV_F int _mm_cvt_ss2si(__m128 a) { return _mm_cvtss_si32(a); }
__RV_F int _mm_cvtt_ss2si(__m128 a) { return _mm_cvttss_si32(a); }
__RV_F __m128 _mm_cvtsi32_ss(__m128 a, int b) { return __RV_X(__m128, 0x62a, a, b); }
__RV_F __m128 _mm_cvt_si2ss(__m128 a, int b) { return _mm_cvtsi32_ss(a, b); }
#ifdef __x86_64__
__RV_F1(long long, _mm_cvtss_si64, __m128, 0x62d | __RV_W)
__RV_F1(long long, _mm_cvttss_si64, __m128, 0x62c | __RV_W)
__RV_F __m128 _mm_cvtsi64_ss(__m128 a, long long b) { return __RV_X(__m128, 0x62a | __RV_W, a, b); }
#define _mm_cvtss_si64x _mm_cvtss_si64
#define _mm_cvttss_si64x _mm_cvttss_si64
#define _mm_cvtsi64x_ss _mm_cvtsi64_ss
#endif
__RV_F float _mm_cvtss_f32(__m128 a) { return a[0]; }

__RV_F __m128 _mm_setzero_ps(void) { return (__m128){0}; }
__RV_F __m128 _mm_undefined_ps(void) { return _mm_setzero_ps(); }
__RV_F __m128 _mm_set1_ps(float a) { return __RV_X(__m128, 0, a); }
__RV_F __m128 _mm_set_ps1(float a) { return _mm_set1_ps(a); }
__RV_F __m128 _mm_set_ss(float a) { return _mm_move_ss(_mm_setzero_ps(), _mm_set1_ps(a)); }
__RV_F __m128 _mm_setr_ps(float a, float b, float c, float d) { return (__m128){a, b, c, d}; }
__RV_F __m128 _mm_set_ps(float d, float c, float b, float a) { return (__m128){a, b, c, d}; }
__RV_F __m128 _mm_load_ps(const float* p) { return *(const __m128*)p; }
__RV_F __m128 _mm_loadu_ps(const float* p) { return *(const __m128_u*)p; }
/* the bits of parts of a vector from and to any address (as floats on the x87 NaNs change) */
typedef double __rv_f64u __attribute__((__aligned__(1), __may_alias__));
typedef float __rv_f32u __attribute__((__aligned__(1), __may_alias__));
typedef int __rv_i32u __attribute__((__aligned__(1), __may_alias__));
typedef long long __rv_m64u __attribute__((__vector_size__(8), __aligned__(1), __may_alias__));
#define __RV_LOW(p, a) (*(__rv_m64u*)(p) = __RV_X(__m64, 0, a))
#define __RV_HIGH(p, a) (*(__rv_m64u*)(p) = __RV_X(__m64, 0x570 | __RV_1 | __RV_I(0xee), a))
#define __RV_LOAD(T, p) __RV_X(T, 0x67e | __RV_1, *(const __rv_m64u*)(p))
__RV_F __m128 _mm_load_ss(const float* p) { return __RV_X(__m128, 0x56e | __RV_1, *(const __rv_i32u*)p); }
#ifdef __AVX__
__RV_F __m128 _mm_load1_ps(const float* p) { return _mm_set1_ps(*p); }
#else
__RV_F __m128 _mm_load1_ps(const float* p) { return __RV_X(__m128, 0x570 | __RV_1 | __RV_I(0), _mm_load_ss(p)); }
#endif
__RV_F __m128 _mm_load_ps1(const float* p) { return _mm_load1_ps(p); }
__RV_F __m128 _mm_loadr_ps(const float* p) {
  __m128 a = _mm_load_ps(p);
  return _mm_shuffle_ps(a, a, 0x1b);
}
__RV_F void _mm_store_ps(float* p, __m128 a) { *(__m128*)p = a; }
__RV_F void _mm_storeu_ps(float* p, __m128 a) { *(__m128_u*)p = a; }
__RV_F void _mm_stream_ps(float* p, __m128 a) { *(__m128*)p = a; }
#ifdef __x86_64__
__RV_F void _mm_store_ss(float* p, __m128 a) { *p = a[0]; }
#else
__RV_F void _mm_store_ss(float* p, __m128 a) { *(__rv_i32u*)p = __RV_X(int, 0x57e | __RV_R, a); }
#endif
__RV_F void _mm_store1_ps(float* p, __m128 a) { *(__m128*)p = _mm_shuffle_ps(a, a, 0); }
__RV_F void _mm_store_ps1(float* p, __m128 a) { _mm_store1_ps(p, a); }
__RV_F void _mm_storer_ps(float* p, __m128 a) { *(__m128*)p = _mm_shuffle_ps(a, a, 0x1b); }
__RV_F __m128 _mm_loadl_pi(__m128 a, const __m64* p) { return __RV_X(__m128, 0x710, a, *(const __rv_m64u*)p); }
__RV_F __m128 _mm_loadh_pi(__m128 a, const __m64* p) { return __RV_X(__m128, 0x56c, a, *(const __rv_m64u*)p); }
__RV_F void _mm_storel_pi(__m64* p, __m128 a) { __RV_LOW(p, a); }
__RV_F void _mm_storeh_pi(__m64* p, __m128 a) { __RV_HIGH(p, a); }
/* of __m64: 128 bits at first, whose low half or both are the result */
__RV_F __m128 _mm_cvtpi32_ps(__m128 a, __m64 b) { return __RV_X(__m128, 0x710, a, __RV_X(__m128, 0x45b | __RV_1, b)); }
__RV_F1(__m64, _mm_cvtps_pi32, __m128, 0x55b)
__RV_F1(__m64, _mm_cvttps_pi32, __m128, 0x65b)
__RV_F1(__m128, __rv_cvtdq_ps, __v4si, 0x45b)
__RV_F __m128 _mm_cvtpi16_ps(__m64 a) { return __rv_cvtdq_ps(__RV_X(__v4si, 0x572 | __RV_G(4) | __RV_I(16), __RV_X(__v4si, 0x561, a, a))); }
__RV_F __m128 _mm_cvtpu16_ps(__m64 a) { return __rv_cvtdq_ps(__RV_X(__v4si, 0x561, a, _mm_setzero_si64())); }
__RV_F __m128 _mm_cvtpi8_ps(__m64 a) { return _mm_cvtpi16_ps(__RV_X(__m64, 0x571 | __RV_G(4) | __RV_I(8), __RV_X(__m64, 0x560, a, a))); }
__RV_F __m128 _mm_cvtpu8_ps(__m64 a) { return _mm_cvtpu16_ps(_mm_unpacklo_pi8(a, _mm_setzero_si64())); }
__RV_F __m128 _mm_cvtpi32x2_ps(__m64 a, __m64 b) { return __rv_cvtdq_ps(__rv_pair(a, b)); }
__RV_F __m64 _mm_cvtps_pi16(__m128 a) {
  __v4si r = __RV_X(__v4si, 0x55b | __RV_1, a);
  return __RV_X(__m64, 0x56b, r, r);
}
__RV_F __m64 _mm_cvtps_pi8(__m128 a) { return _mm_packs_pi16(_mm_cvtps_pi16(a), _mm_setzero_si64()); }
#define _mm_cvt_ps2pi _mm_cvtps_pi32
#define _mm_cvtt_ps2pi _mm_cvttps_pi32
#define _mm_cvt_pi2ps _mm_cvtpi32_ps
#define _mm_extract_pi16(a, i) __RV_X(int, 0x5c5 | __RV_1 | __RV_I((i) & 3), (__m64)(a))
#define _mm_insert_pi16(a, b, i) __RV_X(__m64, 0x5c4 | __RV_I((i) & 3), (__m64)(a), (int)(b))
#define _mm_shuffle_pi16(a, i) __RV_X(__m64, 0x770 | __RV_1 | __RV_I(i), (__m64)(a))
__RV_F2(__m64, _mm_max_pi16, __m64, 0x5ee)
__RV_F2(__m64, _mm_max_pu8, __m64, 0x5de)
__RV_F2(__m64, _mm_min_pi16, __m64, 0x5ea)
__RV_F2(__m64, _mm_min_pu8, __m64, 0x5da)
__RV_F2(__m64, _mm_mulhi_pu16, __m64, 0x5e4)
__RV_F2(__m64, _mm_avg_pu8, __m64, 0x5e0)
__RV_F2(__m64, _mm_avg_pu16, __m64, 0x5e3)
__RV_F2(__m64, _mm_sad_pu8, __m64, 0x5f6)
__RV_F int _mm_movemask_pi8(__m64 a) { return __RV_X(int, 0x5d7 | __RV_1, a) & 255; }
__RV_F void _mm_stream_pi(__m64* p, __m64 a) { *p = a; }
__RV_F void _mm_maskmove_si64(__m64 a, __m64 m, char* p) {
  int k, s = _mm_movemask_pi8(m);
  for (k = 0; k < 8; k++)
    if (s >> k & 1)
      p[k] = ((__v8qi)a)[k];
}
#define _m_pextrw _mm_extract_pi16
#define _m_pinsrw _mm_insert_pi16
#define _m_pshufw _mm_shuffle_pi16
#define _m_pmaxsw _mm_max_pi16
#define _m_pmaxub _mm_max_pu8
#define _m_pminsw _mm_min_pi16
#define _m_pminub _mm_min_pu8
#define _m_pmulhuw _mm_mulhi_pu16
#define _m_pavgb _mm_avg_pu8
#define _m_pavgw _mm_avg_pu16
#define _m_psadbw _mm_sad_pu8
#define _m_pmovmskb _mm_movemask_pi8
#define _m_maskmovq _mm_maskmove_si64
#define _MM_TRANSPOSE4_PS(a, b, c, d)                                            \
  do {                                                                           \
    __m128 __rv_p = _mm_unpacklo_ps(a, b), __rv_q = _mm_unpacklo_ps(c, d);       \
    __m128 __rv_r = _mm_unpackhi_ps(a, b), __rv_s = _mm_unpackhi_ps(c, d);       \
    (a) = _mm_movelh_ps(__rv_p, __rv_q);                                         \
    (b) = _mm_movehl_ps(__rv_q, __rv_p);                                         \
    (c) = _mm_movelh_ps(__rv_r, __rv_s);                                         \
    (d) = _mm_movehl_ps(__rv_s, __rv_r);                                         \
  } while (0)

__RV_F void _mm_pause(void) { __asm__ __volatile__("pause"); }
__RV_F void _mm_sfence(void) { __asm__ __volatile__("sfence" : : : "memory"); }
__RV_F unsigned _mm_getcsr(void) {
  unsigned r;
  __asm__ __volatile__("stmxcsr %0" : "=m"(r));
  return r;
}
__RV_F void _mm_setcsr(unsigned a) { __asm__ __volatile__("ldmxcsr %0" : : "m"(a)); }
#define _MM_GET_EXCEPTION_MASK() (_mm_getcsr() & _MM_MASK_MASK)
#define _MM_GET_EXCEPTION_STATE() (_mm_getcsr() & _MM_EXCEPT_MASK)
#define _MM_GET_ROUNDING_MODE() (_mm_getcsr() & _MM_ROUND_MASK)
#define _MM_GET_FLUSH_ZERO_MODE() (_mm_getcsr() & _MM_FLUSH_ZERO_MASK)
#define _MM_SET_EXCEPTION_MASK(m) _mm_setcsr((_mm_getcsr() & ~_MM_MASK_MASK) | (m))
#define _MM_SET_EXCEPTION_STATE(m) _mm_setcsr((_mm_getcsr() & ~_MM_EXCEPT_MASK) | (m))
#define _MM_SET_ROUNDING_MODE(m) _mm_setcsr((_mm_getcsr() & ~_MM_ROUND_MASK) | (m))
#define _MM_SET_FLUSH_ZERO_MODE(m) _mm_setcsr((_mm_getcsr() & ~_MM_FLUSH_ZERO_MASK) | (m))
#endif
