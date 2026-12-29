/* rivr - Intel's intrinsic functions (Software Developer's Manual, volume 2): MMX,
   in SSE2's registers where the target has them (no _mm_empty needed)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_MMINTRIN_H
#define _RIVR_MMINTRIN_H
#if !defined(__MMX__)
#error "mmintrin.h needs MMX or SSE2 (i386: --cpu +mmx or +sse2)"
#endif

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

typedef long long __m64 __attribute__((__vector_size__(8), __may_alias__));
typedef int __v4si __attribute__((__vector_size__(16)));
typedef int __v2si __attribute__((__vector_size__(8)));
typedef short __v4hi __attribute__((__vector_size__(8)));
typedef char __v8qi __attribute__((__vector_size__(8)));

__RV_F2(__m64, _mm_add_pi8, __m64, 0x5fc)
__RV_F2(__m64, _mm_add_pi16, __m64, 0x5fd)
__RV_F2(__m64, _mm_add_pi32, __m64, 0x5fe)
__RV_F2(__m64, _mm_adds_pi8, __m64, 0x5ec)
__RV_F2(__m64, _mm_adds_pi16, __m64, 0x5ed)
__RV_F2(__m64, _mm_adds_pu8, __m64, 0x5dc)
__RV_F2(__m64, _mm_adds_pu16, __m64, 0x5dd)
__RV_F2(__m64, _mm_sub_pi8, __m64, 0x5f8)
__RV_F2(__m64, _mm_sub_pi16, __m64, 0x5f9)
__RV_F2(__m64, _mm_sub_pi32, __m64, 0x5fa)
__RV_F2(__m64, _mm_subs_pi8, __m64, 0x5e8)
__RV_F2(__m64, _mm_subs_pi16, __m64, 0x5e9)
__RV_F2(__m64, _mm_subs_pu8, __m64, 0x5d8)
__RV_F2(__m64, _mm_subs_pu16, __m64, 0x5d9)
__RV_F2(__m64, _mm_madd_pi16, __m64, 0x5f5)
__RV_F2(__m64, _mm_mulhi_pi16, __m64, 0x5e5)
__RV_F2(__m64, _mm_mullo_pi16, __m64, 0x5d5)
__RV_F2(__m64, _mm_sll_pi16, __m64, 0x5f1)
__RV_F2(__m64, _mm_sll_pi32, __m64, 0x5f2)
__RV_F2(__m64, _mm_sll_si64, __m64, 0x5f3)
__RV_F2(__m64, _mm_sra_pi16, __m64, 0x5e1)
__RV_F2(__m64, _mm_sra_pi32, __m64, 0x5e2)
__RV_F2(__m64, _mm_srl_pi16, __m64, 0x5d1)
__RV_F2(__m64, _mm_srl_pi32, __m64, 0x5d2)
__RV_F2(__m64, _mm_srl_si64, __m64, 0x5d3)
__RV_F2(__m64, _mm_and_si64, __m64, 0x5db)
__RV_F2(__m64, _mm_andnot_si64, __m64, 0x5df)
__RV_F2(__m64, _mm_or_si64, __m64, 0x5eb)
__RV_F2(__m64, _mm_xor_si64, __m64, 0x5ef)
__RV_F2(__m64, _mm_cmpeq_pi8, __m64, 0x574)
__RV_F2(__m64, _mm_cmpeq_pi16, __m64, 0x575)
__RV_F2(__m64, _mm_cmpeq_pi32, __m64, 0x576)
__RV_F2(__m64, _mm_cmpgt_pi8, __m64, 0x564)
__RV_F2(__m64, _mm_cmpgt_pi16, __m64, 0x565)
__RV_F2(__m64, _mm_cmpgt_pi32, __m64, 0x566)
__RV_F2(__m64, _mm_unpacklo_pi8, __m64, 0x560)
__RV_F2(__m64, _mm_unpacklo_pi16, __m64, 0x561)
__RV_F2(__m64, _mm_unpacklo_pi32, __m64, 0x562)
#ifdef __SSE2__
/* both in one register, and its halves */
__RV_F2(__v4si, __rv_pair, __m64, 0x56c)
#define __RV_FP(N, X) \
  __RV_F __m64 N(__m64 a, __m64 b) { return __RV_X(__m64, X, __rv_pair(a, b), __rv_pair(a, b)); }
#define __RV_FH(N, X) \
  __RV_F __m64 N(__m64 a, __m64 b) { return __RV_X(__m64, 0x573 | __RV_G(3) | __RV_I(8), __RV_X(__v4si, X, a, b)); }
#else
#define __RV_FP(N, X) __RV_F2(__m64, N, __m64, X)
#define __RV_FH(N, X) __RV_F2(__m64, N, __m64, (X) + 8)
#endif
__RV_FP(_mm_packs_pi16, 0x563)
__RV_FP(_mm_packs_pi32, 0x56b)
__RV_FP(_mm_packs_pu16, 0x567)
__RV_FH(_mm_unpackhi_pi8, 0x560)
__RV_FH(_mm_unpackhi_pi16, 0x561)
__RV_FH(_mm_unpackhi_pi32, 0x562)

#define _mm_empty() ((void)0)
__RV_F __m64 _mm_cvtsi32_si64(int a) { return __RV_X(__m64, 0x56e | __RV_1, a); }
__RV_F1(int, _mm_cvtsi64_si32, __m64, 0x57e | __RV_R)
#ifdef __x86_64__
__RV_F __m64 _mm_cvtsi64_m64(long long a) { return (__m64){a}; }
__RV_F long long _mm_cvtm64_si64(__m64 a) { return a[0]; }
#define _mm_cvtsi64x_si64 _mm_cvtsi64_m64
#define _mm_cvtsi64_si64x _mm_cvtm64_si64
#define _mm_set_pi64x _mm_cvtsi64_m64
#define _m_from_int64 _mm_cvtsi64_m64
#define _m_to_int64 _mm_cvtm64_si64
#endif
__RV_F __m64 _mm_slli_pi16(__m64 a, int n) { return _mm_sll_pi16(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_slli_pi32(__m64 a, int n) { return _mm_sll_pi32(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_slli_si64(__m64 a, int n) { return _mm_sll_si64(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_srai_pi16(__m64 a, int n) { return _mm_sra_pi16(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_srai_pi32(__m64 a, int n) { return _mm_sra_pi32(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_srli_pi16(__m64 a, int n) { return _mm_srl_pi16(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_srli_pi32(__m64 a, int n) { return _mm_srl_pi32(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_srli_si64(__m64 a, int n) { return _mm_srl_si64(a, _mm_cvtsi32_si64(n)); }
__RV_F __m64 _mm_setzero_si64(void) { return (__m64){0}; }
#ifdef __x86_64__
__RV_F __m64 _mm_set_pi32(int b, int a) { return (__m64){(long long)((unsigned long long)(unsigned)b << 32 | (unsigned)a)}; }
#else
__RV_F __m64 _mm_set_pi32(int b, int a) { return _mm_unpacklo_pi32(_mm_cvtsi32_si64(a), _mm_cvtsi32_si64(b)); }
#endif
#define __RV_PACK2(b, a) ((int)((unsigned)(unsigned short)(b) << 16 | (unsigned short)(a)))
#define __RV_PACK4(d, c, b, a) __RV_PACK2((unsigned char)(d) << 8 | (unsigned char)(c), (unsigned char)(b) << 8 | (unsigned char)(a))
__RV_F __m64 _mm_set_pi16(short d, short c, short b, short a) { return _mm_set_pi32(__RV_PACK2(d, c), __RV_PACK2(b, a)); }
__RV_F __m64 _mm_set_pi8(char h, char g, char f, char e, char d, char c, char b, char a) { return _mm_set_pi32(__RV_PACK4(h, g, f, e), __RV_PACK4(d, c, b, a)); }
__RV_F __m64 _mm_setr_pi32(int a, int b) { return _mm_set_pi32(b, a); }
__RV_F __m64 _mm_setr_pi16(short a, short b, short c, short d) { return _mm_set_pi16(d, c, b, a); }
__RV_F __m64 _mm_setr_pi8(char a, char b, char c, char d, char e, char f, char g, char h) { return _mm_set_pi8(h, g, f, e, d, c, b, a); }
#ifdef __SSE2__
__RV_F __m64 _mm_set1_pi32(int a) { return (__m64)__RV_X(__v2si, 0, a); }
__RV_F __m64 _mm_set1_pi16(short a) { return (__m64)__RV_X(__v4hi, 0, a); }
__RV_F __m64 _mm_set1_pi8(char a) { return (__m64)__RV_X(__v8qi, 0, a); }
#else
__RV_F __m64 __rv_twice(__m64 a) { return _mm_unpacklo_pi32(a, a); }
__RV_F __m64 _mm_set1_pi32(int a) { return __rv_twice(_mm_cvtsi32_si64(a)); }
__RV_F __m64 _mm_set1_pi16(short a) { return __rv_twice(_mm_unpacklo_pi16(_mm_cvtsi32_si64(a), _mm_cvtsi32_si64(a))); }
__RV_F __m64 _mm_set1_pi8(char a) { return _mm_set1_pi16((short)((unsigned char)a << 8 | (unsigned char)a)); }
#endif

/* the names by the instructions */
#define _m_empty _mm_empty
#define _m_from_int _mm_cvtsi32_si64
#define _m_to_int _mm_cvtsi64_si32
#define _m_packsswb _mm_packs_pi16
#define _m_packssdw _mm_packs_pi32
#define _m_packuswb _mm_packs_pu16
#define _m_paddb _mm_add_pi8
#define _m_paddw _mm_add_pi16
#define _m_paddd _mm_add_pi32
#define _m_paddsb _mm_adds_pi8
#define _m_paddsw _mm_adds_pi16
#define _m_paddusb _mm_adds_pu8
#define _m_paddusw _mm_adds_pu16
#define _m_psubb _mm_sub_pi8
#define _m_psubw _mm_sub_pi16
#define _m_psubd _mm_sub_pi32
#define _m_psubsb _mm_subs_pi8
#define _m_psubsw _mm_subs_pi16
#define _m_psubusb _mm_subs_pu8
#define _m_psubusw _mm_subs_pu16
#define _m_pmaddwd _mm_madd_pi16
#define _m_pmulhw _mm_mulhi_pi16
#define _m_pmullw _mm_mullo_pi16
#define _m_psllw _mm_sll_pi16
#define _m_pslld _mm_sll_pi32
#define _m_psllq _mm_sll_si64
#define _m_psraw _mm_sra_pi16
#define _m_psrad _mm_sra_pi32
#define _m_psrlw _mm_srl_pi16
#define _m_psrld _mm_srl_pi32
#define _m_psrlq _mm_srl_si64
#define _m_pand _mm_and_si64
#define _m_pandn _mm_andnot_si64
#define _m_por _mm_or_si64
#define _m_pxor _mm_xor_si64
#define _m_pcmpeqb _mm_cmpeq_pi8
#define _m_pcmpeqw _mm_cmpeq_pi16
#define _m_pcmpeqd _mm_cmpeq_pi32
#define _m_pcmpgtb _mm_cmpgt_pi8
#define _m_pcmpgtw _mm_cmpgt_pi16
#define _m_pcmpgtd _mm_cmpgt_pi32
#define _m_punpcklbw _mm_unpacklo_pi8
#define _m_punpckhbw _mm_unpackhi_pi8
#define _m_punpcklwd _mm_unpacklo_pi16
#define _m_punpckhwd _mm_unpackhi_pi16
#define _m_punpckldq _mm_unpacklo_pi32
#define _m_punpckhdq _mm_unpackhi_pi32
#define _m_psllwi _mm_slli_pi16
#define _m_pslldi _mm_slli_pi32
#define _m_psllqi _mm_slli_si64
#define _m_psrawi _mm_srai_pi16
#define _m_psradi _mm_srai_pi32
#define _m_psrlwi _mm_srli_pi16
#define _m_psrldi _mm_srli_pi32
#define _m_psrlqi _mm_srli_si64
#endif
