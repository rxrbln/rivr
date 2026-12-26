/* rivr - Intel's intrinsic functions (Software Developer's Manual, volume 2): SSE
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_XMMINTRIN_H
#define _RIVR_XMMINTRIN_H
#if !defined(__SSE__)
#error "xmmintrin.h needs SSE (i386: --cpu +sse2)"
#endif
#include <mm_malloc.h>

/* An instruction by its encoding: the opcode byte, prefix << 8 (0 none, 1 66,
   2 F3, 3 F2), opcode map << 10 (1 0F, 2 0F38, 3 0F3A), and
   __RV_W: 64-bit words, __RV_L: 256 bits, __RV_I(i): an immediate byte,
   __RV_1: one operand and another result, __RV_G(n): the group's
   instruction n on one operand, __RV_R: the result is the r/m operand,
   __RV_V: VEX encoding */
#define __RV_W 0x1000
#define __RV_L 0x2000
#define __RV_1 0x8000
#define __RV_I(i) (0x4000 | ((i) & 255) << 16)
#define __RV_G(n) (0x1000000 | (n) << 25)
#define __RV_R 0x10008000
#define __RV_V 0x20000000
#define __RV_X __builtin_machine_vector
#define __RV_F static __inline__ __attribute__((__always_inline__, __unused__))
/* functions N of one and of two operands */
#define __RV_F1(R, N, A, X) \
  __RV_F R N(A a) { return __RV_X(R, (X) | __RV_1, a); }
#define __RV_F2(R, N, A, X) \
  __RV_F R N(A a, A b) { return __RV_X(R, X, a, b); }
#define __RV_FR(R, N, A, X) \
  __RV_F R N(A a, A b) { return __RV_X(R, X, b, a); }
/* and of C's operator O in lanes of V */
#define __RV_FO(R, N, V, O) \
  __RV_F R N(R a, R b) { return (R)((V)a O(V) b); }

typedef float __m128 __attribute__((__vector_size__(16), __may_alias__));
typedef float __m128_u __attribute__((__vector_size__(16), __may_alias__, __aligned__(1)));
typedef float __v4sf __attribute__((__vector_size__(16)));
typedef double __v2df __attribute__((__vector_size__(16)));
typedef long long __v2di __attribute__((__vector_size__(16)));
typedef unsigned long long __v2du __attribute__((__vector_size__(16)));
typedef int __v4si __attribute__((__vector_size__(16)));
typedef unsigned __v4su __attribute__((__vector_size__(16)));
typedef short __v8hi __attribute__((__vector_size__(16)));
typedef unsigned short __v8hu __attribute__((__vector_size__(16)));
typedef char __v16qi __attribute__((__vector_size__(16)));
typedef signed char __v16qs __attribute__((__vector_size__(16)));
typedef unsigned char __v16qu __attribute__((__vector_size__(16)));
/* 64 bits for the halves that _mm_loadh_pi and others read and write (no MMX) */
typedef long long __m64 __attribute__((__vector_size__(8), __may_alias__));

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
__RV_F __m128 _mm_load1_ps(const float* p) { return _mm_set1_ps(*p); }
__RV_F __m128 _mm_load_ps1(const float* p) { return _mm_set1_ps(*p); }
__RV_F __m128 _mm_load_ss(const float* p) { return _mm_set_ss(*p); }
__RV_F __m128 _mm_loadr_ps(const float* p) {
  __m128 a = _mm_load_ps(p);
  return _mm_shuffle_ps(a, a, 0x1b);
}
__RV_F void _mm_store_ps(float* p, __m128 a) { *(__m128*)p = a; }
__RV_F void _mm_storeu_ps(float* p, __m128 a) { *(__m128_u*)p = a; }
__RV_F void _mm_stream_ps(float* p, __m128 a) { *(__m128*)p = a; }
__RV_F void _mm_store_ss(float* p, __m128 a) { *p = a[0]; }
__RV_F void _mm_store1_ps(float* p, __m128 a) { *(__m128*)p = _mm_shuffle_ps(a, a, 0); }
__RV_F void _mm_store_ps1(float* p, __m128 a) { _mm_store1_ps(p, a); }
__RV_F void _mm_storer_ps(float* p, __m128 a) { *(__m128*)p = _mm_shuffle_ps(a, a, 0x1b); }
typedef double __rv_f64u __attribute__((__aligned__(1), __may_alias__));
typedef float __rv_f32u __attribute__((__aligned__(1), __may_alias__));
__RV_F __m128 _mm_loadh_pi(__m128 a, const __m64* p) {
  __v2df r = (__v2df)a;
  r[1] = *(const __rv_f64u*)p;
  return (__m128)r;
}
__RV_F __m128 _mm_loadl_pi(__m128 a, const __m64* p) {
  __v2df r = (__v2df)a;
  r[0] = *(const __rv_f64u*)p;
  return (__m128)r;
}
__RV_F void _mm_storeh_pi(__m64* p, __m128 a) { *(__rv_f64u*)p = ((__v2df)a)[1]; }
__RV_F void _mm_storel_pi(__m64* p, __m128 a) { *(__rv_f64u*)p = ((__v2df)a)[0]; }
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
