// structs and variadic functions between rivr and the C compiler: compiled by both, by one as the
// functions and by the other (CALLER) as check(), which gives the number of the failing check
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>

// F(signature, body): defined by the callee, declared to the caller
#ifdef CALLER
#define F(sig, ...) sig;
#else
#define F(sig, ...) sig { __VA_ARGS__ }
#endif

// va_start after a result through memory and after structs on the stack, which end the registers
#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__)
#define VARIADIC
struct Big { long a[4]; };
struct H3 { double a, b, c; };
struct L2 { long a, b; };
F(struct Big vaRet(int x, ...),
  va_list ap; va_start(ap, x); struct Big r; r.a[0] = x; r.a[1] = va_arg(ap, int);
  r.a[2] = va_arg(ap, long); r.a[3] = (long)va_arg(ap, double); va_end(ap); return r;)
F(double vaHfa(struct H3 x, struct H3 y, struct H3 z, ...),
  va_list ap; va_start(ap, z); double r = x.a + y.b * 10 + z.c * 100 + va_arg(ap, double) * 1000;
  r += va_arg(ap, int) * 10000; va_end(ap); return r;)
F(long vaCore(long a, long b, long c, long d, long e, long f, long g, struct L2 s, ...),
  va_list ap; va_start(ap, s); long r = a + g * 10 + s.b * 100 + va_arg(ap, long) * 1000;
  r += (long)va_arg(ap, double) * 10000; va_end(ap); return r;)
#endif

// structs as arguments of '...', read by the C compiler's va_arg
#if defined(__x86_64__) && (defined(CALLER) ? defined(__rivr__) : !defined(__rivr__))
#define VASTRUCT
struct DL { double d; long l; };
F(long vaStruct(int n, ...),
  va_list ap; va_start(ap, n); struct DL x = va_arg(ap, struct DL); struct Big y = va_arg(ap, struct Big);
  long r = n + (long)x.d * 10 + x.l * 100 + y.a[3] * 1000 + va_arg(ap, int) * 10000; va_end(ap); return r;)
#endif

// x86-64: an eightbyte of padding takes no register, unaligned fields are in memory
struct __attribute__((aligned(16))) Pad { _Bool m; };
F(int padArg(int x, struct Pad s, int y, int z), return x + s.m * 10 + y * 100 + z * 1000;)
F(struct Pad padRet(int x), struct Pad r; r.m = x > 1; return r;)
#ifdef __x86_64__
struct __attribute__((packed)) PkI { char c; int i; };
struct __attribute__((packed)) PkD { char c; double d; };
F(int packArg(int x, struct PkI s, struct PkD t, int y), return x + s.i * 10 + (int)t.d * 100 + y * 1000;)
F(struct PkD packRet(int x), struct PkD r; r.c = (char)x; r.d = x + 0.5; return r;)
#endif

// AAPCS: aligned by the members, not by an attribute of the struct itself
struct __attribute__((aligned(16))) Nat16 { unsigned short x; };
struct __attribute__((aligned(8))) Nat8 { int a, b; };
F(int nat16(long a, struct Nat16 s, _Bool c), return (int)a + s.x * 10 + c * 100;)
F(int nat8(int a, struct Nat8 s, int b), return a + s.a * 10 + s.b * 100 + b * 1000;)

// RISC-V LP64D: a float and a bit-field in two registers, a float and a pointer in integer ones
struct PtrD { void* p; double d; };
struct FloatBits { float f; unsigned b : 31; };
struct FloatTwo { float f; unsigned a : 4, b : 4; };
F(int ptrD(struct PtrD s, int k), return (int)s.d + (s.p == &((char*)0)[64]) * 10 + k * 100;)
F(int floatBits(struct FloatBits s, struct FloatTwo t, int k),
  return (int)s.f + (int)s.b * 10 + (int)t.f * 100 + (t.a + t.b) * 1000 + k * 10000;)
F(struct FloatBits floatRet(int k), struct FloatBits r; r.f = (float)k; r.b = k + 1u; return r;)

// quadword aligned structs from an even slot, in registers and on the stack
struct __attribute__((aligned(16))) Quad { long long a, b; };
F(int evenReg(int x, struct Quad s, int y), return x + (int)s.a * 10 + (int)s.b * 100 + y * 1000;)
F(int evenStack(long a, long b, long c, long d, long e, long f, long g, long h, long i, struct Quad s, int y),
  return (int)(a + i * 10 + s.a * 100 + s.b * 1000) + y * 10000;)

// ELFv2 big endian: a struct below a doubleword on the stack is right-justified
struct F1 { float f; };
F(double lateFloat(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j,
                   double k, double l, double m, struct F1 s), return a + m * 10 + s.f * 100;)

// MIPS n64: doubles of the first eight doublewords in float registers, whatever the size and
// further unions
#if defined(__mips__) && defined(__LP64__)
#define N64
struct Long { double a; long b[6]; double c; };
struct WithUnion { double d; union { int i; float f; } u; };
F(double longStruct(struct Long s), return s.a + s.b[5] * 10 + s.c * 100;)
F(double withUnion(struct WithUnion s, double x), return s.d + s.u.i * 10 + x * 100;)
#endif

// i386: a _Complex float is returned in edx:eax, a _Complex double through memory (MIPS and ELFv2
// pass the two parts as two arguments, not supported yet)
#if !defined(__mips__) && !defined(__powerpc64__)
F(_Complex float complexF(float a, float b), _Complex float z; __real__ z = a; __imag__ z = b; return z;)
F(_Complex double complexD(double a, double b), _Complex double z; __real__ z = a; __imag__ z = b; return z;)
F(double complexArg(_Complex float z, _Complex double w, int k),
  return __real__ z + __imag__ z * 10 + __real__ w * 100 + __imag__ w * 1000 + k * 10000;)
#endif

#ifdef CALLER
// a value the compiler cannot see, so arguments really pass in registers
static volatile int opaque = 1;

int check(void) {
  int k = opaque;
#ifdef VARIADIC
  struct Big big = vaRet(1 * k, 2, 3l, 4.0);
  if (big.a[0] != 1 || big.a[1] != 2 || big.a[2] != 3 || big.a[3] != 4) return 1;
  struct H3 h; h.a = 1 * k; h.b = 2; h.c = 3;
  if (vaHfa(h, h, h, 4.0, 5) != 54321) return 2;
  struct L2 l; l.a = 0; l.b = 3 * k;
  if (vaCore(1, 0, 0, 0, 0, 0, 2 * k, l, 4l, 5.0) != 54321) return 3;
#endif
#ifdef VASTRUCT
  struct DL dl; dl.d = 2 * k; dl.l = 3;
  if (vaStruct(1, dl, big, 5) != 54321) return 4;
#endif
  struct Pad pad; pad.m = k;
  if (padArg(1, pad, 2 * k, 3) != 3211 || !padRet(2 * k).m || padRet(0).m) return 5;
#ifdef __x86_64__
  struct PkI pi; pi.c = 0; pi.i = 2 * k;
  struct PkD pd; pd.c = 0; pd.d = 3 * k;
  if (packArg(1, pi, pd, 4) != 4321) return 6;
  pd = packRet(7 * k);
  if (pd.c != 7 || pd.d != 7.5) return 7;
#endif
  struct Nat16 n16; n16.x = (unsigned short)(2 * k);
  struct Nat8 n8; n8.a = 2 * k; n8.b = 3;
  if (nat16(1, n16, k) != 121 || nat8(1, n8, 4) != 4321) return 8;
  struct PtrD p; p.p = &((char*)0)[64 * k]; p.d = 1;
  if (ptrD(p, 2) != 211) return 9;
  struct FloatBits fb; fb.f = (float)k; fb.b = 2;
  struct FloatTwo ft; ft.f = 3; ft.a = 1; ft.b = 3u * (unsigned)k;
  if (floatBits(fb, ft, 5) != 54321) return 10;
  fb = floatRet(7 * k);
  if (fb.f != 7 || fb.b != 8) return 11;
  struct Quad q; q.a = 2 * k; q.b = 3;
  if (evenReg(1, q, 4) != 4321) return 12;
  q.a = 3; q.b = 4 * k;
  if (evenStack(1, 0, 0, 0, 0, 0, 0, 0, 2 * k, q, 5) != 54321) return 13;
  struct F1 f1; f1.f = 3 * (float)k;
  if (lateFloat(1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 * k, f1) != 321) return 14;
#ifdef N64
  struct Long lg; lg.a = 1 * k; lg.b[5] = 2; lg.c = 3 * k;
  if (longStruct(lg) != 321) return 15;
  struct WithUnion wu; wu.d = 1 * k; wu.u.i = 2;
  if (withUnion(wu, 3) != 321) return 16;
#endif
#if !defined(__mips__) && !defined(__powerpc64__)
  _Complex float z = complexF(1 * (float)k, 2);
  _Complex double w = complexD(3 * k, 4);
  if (__real__ z != 1 || __imag__ z != 2 || __real__ w != 3 || __imag__ w != 4) return 17;
  if (complexArg(z, w, 5) != 54321) return 18;
#endif
  return 0;
}
#endif
