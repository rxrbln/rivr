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
#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__) || defined(__m68k__) || defined(__powerpc__) || defined(__riscv) || defined(__arm__) || defined(__mips__) || defined(__sparc__) || defined(__alpha__) || defined(__sh__) || defined(__hppa__) || defined(__ia64__) || defined(__i860__) || defined(__BFIN__)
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
// all registers are saved, in ELFv2's case to the caller's frame
F(long vaFew(int n, ...), va_list ap; va_start(ap, n); long r = 0; while (n--) r += va_arg(ap, int); va_end(ap); return r;)
#endif

// structs as arguments of '...'
#if defined(__x86_64__) || defined(__powerpc64__) || defined(__riscv) || defined(__arm__) || defined(__mips__) || defined(__sparc__) || defined(__alpha__) || defined(__sh__) || defined(__hppa__) || defined(__ia64__) || defined(__i860__) || defined(__BFIN__)
#define VASTRUCT
struct DL { double d; long l; };
F(long vaStruct(int n, ...),
  va_list ap; va_start(ap, n); struct DL x = va_arg(ap, struct DL); struct Big y = va_arg(ap, struct Big);
  long r = n + (long)x.d * 10 + x.l * 100 + y.a[3] * 1000 + va_arg(ap, int) * 10000; va_end(ap); return r;)
#endif

// Alpha: a structure of one float or _Complex float in '...' by reference, unions by value
// (clang's own SPARC V9 callers and callees disagree, GCC's on SH-4)
#if defined(VASTRUCT) && !defined(__sparc__) && !defined(__sh__)
#define VAFLOATS
struct Cf { _Complex float z; };
struct Fl { float f; };
union Uf { _Complex float z; };
struct Ff { float a, b; };
F(int vaFloats(int n, ...),
  va_list ap; va_start(ap, n); struct Cf a = va_arg(ap, struct Cf); union Uf b = va_arg(ap, union Uf); n += va_arg(ap, int) * 10;
  struct Fl c = va_arg(ap, struct Fl); struct Ff d = va_arg(ap, struct Ff); struct Cf e = va_arg(ap, struct Cf); va_end(ap);
  return n + (int)(__imag__ a.z * 100 + __real__ b.z * 1000 + c.f * 10000 + d.b * 100000 + __imag__ e.z * 1000000);)
#endif

// x86-64: an eightbyte of padding takes no register, unaligned fields are in memory
struct __attribute__((aligned(16))) Pad { _Bool m; };
F(int padArg(int x, struct Pad s, int y, int z), return x + s.m * 10 + y * 100 + z * 1000;)
#if defined(_WIN32) && defined(__i386__)
// by reference to a copy so aligned, though callers keep esp only at multiples of 4
F(int padAt(struct Pad s, int depth), struct Pad* volatile p = &s; return ((long)p & 15) == 0 && p->m;)
struct __attribute__((aligned(8))) Big8 { int a[40]; };
struct Dbl8 { __attribute__((aligned(8))) double d; };
struct In8 { struct Dbl8 a[2]; };
struct Dbl { double d; long long l; };
F(int bigAt(int x, struct Big8 s, struct Dbl8 d, struct Dbl e, struct In8 i, int y), return x + s.a[39] * 10 + d.d * 100 + e.l * 1000 + i.a[1].d * 10000 + y * 100000;)
#ifdef CALLER
__attribute__((noinline)) static int padDeep(int n, struct Pad s) {
  volatile int own = n;
  return padAt(s, n) && (n == 0 || padDeep(own - 1, s));
}
#endif
#endif
F(struct Pad padRet(int x), struct Pad r; r.m = x > 1; return r;)
#ifdef __x86_64__
struct __attribute__((packed)) PkI { char c; int i; };
struct __attribute__((packed)) PkD { char c; double d; };
F(int packArg(int x, struct PkI s, struct PkD t, int y), return x + s.i * 10 + (int)t.d * 100 + y * 1000;)
F(struct PkD packRet(int x), struct PkD r; r.c = (char)x; r.d = x + 0.5; return r;)
// aligned on the stack also below a frame that grows at run time
struct __attribute__((aligned(64))) Al64 { long a[4]; };
F(long alignedArg(int x, struct Al64 s), struct Al64* volatile p = &s; return (long)p & 63 ? 0 : x + p->a[3] * 10;)
#ifdef CALLER
static long growing(int n) {
  char buf[n];
  struct Al64 s = {{0, 0, 0, 2}};
  buf[n - 1] = 3;
  return alignedArg(1, s) + buf[n - 1] * 100;
}
#endif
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

// ELFv2, IA-64: singles use up the float registers before the slots, the next in integer registers,
// also one from the middle of a doubleword; IA-64: a struct across the last slot is split; Alpha: a
// struct of one float in an integer register
struct F8 { float f[8]; };
struct F5 { float f[5]; };
struct F3 { float f[3]; };
struct D1 { double d; };
struct D4 { double d[4]; };
F(double manyFloats(struct F8 s, struct F5 t, double x, long k), double r = 0;
  for (int i = 0; i < 8; i++) r = r * 2 + s.f[i];
  for (int i = 0; i < 5; i++) r = r * 2 + t.f[i]; return (r * 2 + x) * 2 + k;)
// (clang's big-endian callee takes such a single from the high half, its caller has it in the low one)
#if !defined(__powerpc64__) || defined(__LITTLE_ENDIAN__)
#define LATESINGLE
F(double lateSingle(struct F8 s, struct F5 t, float x, float y), return s.f[7] + t.f[4] * 10 + x * 100 + y * 1000;)
#endif
F(double tailFloats(struct F8 s, struct F3 t, struct F3 u, struct F1 v, double x, float y, int k),
  return s.f[7] + t.f[2] * 10 + u.f[0] * 100 + u.f[2] * 1000 + v.f * 10000 + x * 100000 + y * 1000000 + k * 10000000;)
F(double oddFloats(double x, struct F8 s, struct F5 t, struct F3 u, long k),
  return x + s.f[6] * 10 + s.f[7] * 100 + t.f[4] * 1000 + u.f[1] * 10000 + u.f[2] * 100000 + k * 1000000;)
F(double splitFloats(int a, int b, int c, int d, int e, int f, struct D4 s, struct F3 t, int k),
  return a + s.d[1] * 10 + s.d[2] * 100 + s.d[3] * 1000 + t.f[2] * 10000 + k * 100000;)
F(double oneFloat(struct D1 s, double x, struct F1 t, double y, int k),
  return s.d + x * 10 + t.f * 100 + y * 1000 + k * 10000;)

// MIPS n64: doubles of the first eight doublewords in float registers, whatever the size and
// further unions
#if defined(__mips__) && defined(__LP64__)
#define N64
struct Long { double a; long b[6]; double c; };
struct WithUnion { double d; union { int i; float f; } u; };
F(double longStruct(struct Long s), return s.a + s.b[5] * 10 + s.c * 100;)
F(double withUnion(struct WithUnion s, double x), return s.d + s.u.i * 10 + x * 100;)
#endif

// i386: a _Complex float is returned in edx:eax, a _Complex double through memory; others pass
// the two parts as two arguments or the words of their memory (32-bit PowerPC: clang other than GCC)
#if !defined(__powerpc__) || defined(__powerpc64__)
#define COMPLEX
F(_Complex float complexF(float a, float b), _Complex float z; __real__ z = a; __imag__ z = b; return z;)
F(_Complex double complexD(double a, double b), _Complex double z; __real__ z = a; __imag__ z = b; return z;)
F(double complexArg(_Complex float z, _Complex double w, int k),
  return __real__ z + __imag__ z * 10 + __real__ w * 100 + __imag__ w * 1000 + k * 10000;)
F(double complexMany(int k, _Complex double a, _Complex float b, _Complex float c, int d, _Complex double e),
  return k + __imag__ a * 10 + __real__ b * 100 + __imag__ c * 1000 + d * 10000 + __imag__ e * 100000;)
// MIPS n64: the real part in the last float register, the other on the stack
F(double complexLast(int a, int b, int c, int d, int e, int f, int g, _Complex double z, int h),
  return a + g * 10 + __real__ z * 100 + __imag__ z * 1000 + h * 10000;)
#endif
// GNU C's _Complex integers: two arguments, except on MIPS their memory's words
#if defined(__powerpc64__) || defined(__alpha__) || (defined(__mips__) && !defined(__LP64__))
#define COMPLEXINT
F(_Complex int complexI(int a), _Complex int z; __real__ z = a; __imag__ z = -a; return z;)
F(int complexInts(int k, _Complex int a, _Complex unsigned char b, _Complex short c, _Complex long long d, _Complex int e, int f),
  return k + __imag__ a * 10 + __real__ b * 100 + __imag__ b * 1000 + __real__ c * 10000 + (int)__imag__ d * 100000 + __imag__ e * 1000000 + f * 10000000;)
F(double vaComplex(int n, ...), va_list ap; va_start(ap, n); _Complex float a = va_arg(ap, _Complex float);
  _Complex short b = va_arg(ap, _Complex short); int c = va_arg(ap, int); _Complex double d = va_arg(ap, _Complex double);
  va_end(ap); return n + __real__ a * 10 + __imag__ a * 100 + __imag__ b * 1000 + c * 10000 + __real__ d * 100000 + __imag__ d * 1000000;)
#endif

// members of sizes that GCC has no mode for on m68k and SH-4, flexible and empty ones, packed
// ones, in integer registers on SPARC V9; one across two doublewords; bit-fields, which follow each
// other on m68k
#ifndef _WIN32
struct Odd { int a; char b[3]; };
struct Short3 { struct { short a[3]; } in; short b; };
struct Array1 { struct { short a; char b, c; } in[1]; int d; };
struct Cf1 { struct { _Complex float z[1]; } in; };
struct Empty { struct { } none; float a; int b; };
struct Empty1 { struct { } none; float a; };
struct __attribute__((packed)) PkD1 { double a; };
struct __attribute__((packed)) PkD2 { short b; double a; };
struct __attribute__((packed)) Span { char a[3]; int b; short c; };
struct Bits { char a; int b : 17, : 0, c : 3, d : 32; char e; };
struct Bits1 { int a : 3, : 0; short b; };
struct Zero { float a, b, z[0]; };
struct PkCf { struct __attribute__((packed)) { _Complex float z; int a, b; } in; _Complex float z[2]; };
struct Flex { double a; char b[]; };
#ifdef __x86_64__  // (clang in memory)
#define FLEX(X)
#else
#define FLEX(X) X(Flex, r.a = x + 1, r.a)
#endif
#ifdef __sparc__  // (clang in float registers)
#define PKFLOATS(X)
#else
#define PKFLOATS(X) \
  X(PkD1, r.a = x + 1, r.a) \
  X(PkCf, (__real__ r.in.z = x * 3, __imag__ r.in.z = r.in.b = x, __real__ r.z[0] = x * 2 - 1, __imag__ r.z[0] = r.z[1] = x), \
    __real__ r.in.z + __imag__ r.in.z - __real__ r.z[0] - __imag__ r.z[0])
#endif
#define RECORDS(X) FLEX(X) PKFLOATS(X) \
  X(Odd, (r.a = x, r.b[2] = 1), r.a + r.b[2]) \
  X(Short3, (r.in.a[2] = (short)x, r.b = 1), r.in.a[2] + r.b) \
  X(Array1, (r.in[0].a = (short)x, r.in[0].c = 1, r.d = 0), r.in[0].a + r.in[0].c + r.d) \
  X(Cf1, (__real__ r.in.z[0] = x, __imag__ r.in.z[0] = 1), __real__ r.in.z[0] + __imag__ r.in.z[0]) \
  X(Empty, (r.a = x, r.b = 1), r.a + r.b) \
  X(Empty1, r.a = x + 1, r.a) \
  X(PkD2, (r.b = 1, r.a = x), r.a + r.b) \
  X(Span, (r.b = x, r.c = 1), r.b + r.c) \
  X(Bits, (r.b = x, r.c = 1, r.d = r.e = 2), r.b + r.c + r.d - r.e) \
  X(Bits1, (r.a = 1, r.b = (short)x), r.a + r.b) \
  X(Zero, (r.a = x, r.b = 1), r.a + r.b)
#define RECORD(T, sets, sum) \
  F(struct T ret##T(int x), struct T r; sets; return r;) \
  F(int arg##T(int x, struct T r, int y), return x + (int)(sum) * 10 + y * 100;)
RECORDS(RECORD)
#endif

// pointers beside integers in one register, in structs of three words, on the stack, returned
struct PN { char* p; int n; };
struct PPN { char *p, *q; int n; };
F(int pointerInt(struct PN s, int k), return s.p[s.n] + s.p[-1] * 10 + k * 100;)
F(int pointers(struct PPN s, int k), return (int)(s.q - s.p) + s.n * 10 + k * 100;)
F(struct PPN pointersRet(char* p, int n), struct PPN r; r.p = p + n; r.q = p - n; r.n = n; return r;)
// narrow results of wider sums
F(unsigned char narrowU8(int x), return (unsigned char)(x * 5);)
F(short narrowS16(int x), return (short)(x * 5);)
F(_Bool narrowBool(int* p), return *p & 1;)
F(int narrowArgs(signed char a, unsigned short b, _Bool c), return a + b * 10 + c * 100;)
F(char* back(long long a, long long b, long long c, long long d, long long e, long long f, long long g, long long h, long long i, char* p, int n), return p + n;)
F(int through(int (*f)(struct PN, int), struct PN s), return f(s, 3);)
#ifdef VARIADIC
F(int vaPointers(int n, va_list ap), int r = 0; for (; n; n--) r = r * 10 + *va_arg(ap, char*) + (int)va_arg(ap, double); return r;)
F(int vaPass(int n, ...), va_list ap; va_start(ap, n); int r = vaPointers(n, ap); va_end(ap); return r;)
#endif
// x32: bits 32 to 63 of a pointer are zero in registers (psABI 10.1) and any on the stack
#if defined(__x86_64__) && defined(__ILP32__)
F(int stackPointer(int a, int b, int c, int d, int e, int f, char* p), return *p + a + f;)
F(unsigned upperHalf(unsigned long long p), return (unsigned)(p >> 32);)
F(int upperZero(char* p, unsigned n), unsigned (*volatile f)(char*) = (unsigned (*)(char*))upperHalf; return f(p + n) == 0;)
F(char* wrapped(char* p, unsigned n), return p + n;)
#endif

// long doubles of 128 bits, only moved: their arithmetic takes the C compiler's library
#if defined(COMPLEX) && __LDBL_MANT_DIG__ > 64
struct OneLong { long double x; };
struct TwoLongs { int a; long double x, y; };
F(long double quadArg(int k, long double a, double d, struct OneLong s, struct TwoLongs t, long double b, _Complex long double c, int l, long double e),
  return k == 0 ? a : k == 1 ? s.x : k == 2 ? t.y : k == 3 ? b : k == 4 ? __imag__ c : l == 7 && d == 0.5 ? e : 0;)
F(struct OneLong quadOne(struct OneLong a, long double b), a.x = b; return a;)
F(struct TwoLongs quadTwo(struct TwoLongs a, int k), long double t = a.x; a.x = a.y; a.y = t; a.a += k; return a;)
F(_Complex long double quadComplex(long double a, _Complex long double b), __real__ b = a; return b;)
// from odd registers and slots on
#if defined(__sparc__) && defined(__arch64__)
struct LongInt { long double x; };  // clang passes a union as its float member
#define LONGINT struct LongInt
#else
union LongInt { long double x; int i; };
#define LONGINT union LongInt
#endif
F(int quadOdd(int a, struct OneLong s, int b, LONGINT t, int c, long double* out),
  out[0] = s.x; out[1] = t.x; return a + b * 10 + c * 100;)
#if defined(__aarch64__) || defined(__riscv)
#define VAQUAD
F(int vaQuad(int n, ...),
  va_list ap; va_start(ap, n); struct OneLong s = va_arg(ap, struct OneLong); int r = n + va_arg(ap, int) * 10;
  long double x = va_arg(ap, long double); LONGINT t = va_arg(ap, LONGINT); r += va_arg(ap, int) * 100;
  struct OneLong* out = va_arg(ap, struct OneLong*); out[0] = s; out[1].x = x; out[2].x = t.x; va_end(ap); return r;)
#ifdef __aarch64__
F(int vaQuads(int n, ...),
  va_list ap; va_start(ap, n); _Complex long double z = va_arg(ap, _Complex long double); int r = n + va_arg(ap, int) * 10;
  r += (int)va_arg(ap, double) * 100; *va_arg(ap, _Complex long double*) = z; va_end(ap); return r;)
#endif
#endif
#endif

// i386: integers in eax, edx and ecx, the first that does not fit ends them
#if defined(__i386__) && !defined(_WIN32)
#define REGPARM(n) __attribute__((regparm(n)))
F(REGPARM(3) int regWide(short a, double d, long long b, int c), return a + (int)d * 10 + (int)(b >> 32) * 100 + c * 1000;)
F(REGPARM(3) long long regEnd(int a, int b, long long c, int d), return a + b * 10 + c * 100 + d * 1000;)
F(REGPARM(1) int regOne(int* a, int b), return *a + b * 10;)
#endif

#ifdef CALLER
// a value the compiler cannot see, so arguments really pass in registers
static volatile int opaque = 1;

static int differ(const void* a, const void* b) {
  for (int k = 0; k < 16; k++)
    if (((const volatile char*)a)[k] != ((const volatile char*)b)[k]) return 1;
  return 0;
}
#ifndef _WIN32  // (no weak functions in COFF)
__attribute__((weak))
#endif
void* memcpy(void* d, const void* s, __SIZE_TYPE__ n) {
  for (; n; n--) ((volatile char*)d)[n - 1] = ((const char*)s)[n - 1];
  return d;
}
extern void noFloats(void);  // tests/obj/check.c
int check(void) {
  int k = opaque;
#ifdef VARIADIC
  noFloats();
  struct Big big = vaRet(1 * k, 2, 3l, 4.0);
  if (big.a[0] != 1 || big.a[1] != 2 || big.a[2] != 3 || big.a[3] != 4) return 1;
  struct H3 h; h.a = 1 * k; h.b = 2; h.c = 3;
  if (vaHfa(h, h, h, 4.0, 5) != 54321) return 2;
  struct L2 l; l.a = 0; l.b = 3 * k;
  if (vaCore(1, 0, 0, 0, 0, 0, 2 * k, l, 4l, 5.0) != 54321) return 3;
  volatile long own[8] = {k, k, k, k, k, k, k, k};
  if (vaFew(1, 2 * k) != 2) return 3;
  for (int j = 0; j < 8; j++)
    if (own[j] != 1) return 3;
#endif
#ifdef VASTRUCT
  struct DL dl; dl.d = 2 * k; dl.l = 3;
  if (vaStruct(1, dl, big, 5) != 54321) return 4;
#endif
  struct Pad pad; pad.m = k;
  if (padArg(1, pad, 2 * k, 3) != 3211 || !padRet(2 * k).m || padRet(0).m) return 5;
#if defined(_WIN32) && defined(__i386__)
  if (!padDeep(5, pad)) return 5;
  struct Big8 b8; b8.a[39] = 2 * k;  // (an initializer may call memset)
  struct Dbl8 d8 = { 3 * k };
  struct Dbl dl = { 1, 4 * k };
  struct In8 in8 = { { { 0 }, { 5 * k } } };
  if (bigAt(1, b8, d8, dl, in8, 6) != 654321) return 5;
#endif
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
  struct F8 f8;
  struct F5 f5;
  struct F3 f3, g3;
  struct D4 d4;
  double sum = 0;
  for (int i = 0; i < 8; i++) sum = sum * 2 + (f8.f[i] = (float)(i + k));
  for (int i = 0; i < 5; i++) sum = sum * 2 + (f5.f[i] = (float)(9 - i * k));
  if (manyFloats(f8, f5, 3, 7) != (sum * 2 + 3) * 2 + 7) return 19;
  f3.f[0] = f3.f[1] = 0; f3.f[2] = 2; g3.f[0] = 3; g3.f[1] = 0; g3.f[2] = 4 * (float)k;
  f8.f[7] = 1; f1.f = 5;
  if (tailFloats(f8, f3, g3, f1, 6, 7, 8 * k) != 87654321) return 20;
  f8.f[6] = 2; f8.f[7] = 3; f5.f[4] = 4; g3.f[1] = 5; g3.f[2] = 6;
  if (oddFloats(1, f8, f5, g3, 7 * k) != 7654321) return 21;
  d4.d[0] = 0; d4.d[1] = 2; d4.d[2] = 3; d4.d[3] = 4 * k; f3.f[2] = 5;
  if (splitFloats(1, 0, 0, 0, 0, 0, d4, f3, 6) != 654321) return 22;
  struct D1 d1; d1.d = k; f1.f = 3;
  if (oneFloat(d1, 2, f1, 4, 5) != 54321) return 23;
#ifdef __x86_64__
  for (int n = 1; n < 80; n += 13)
    if (growing(n * k) != 321) return 25;
#endif
  char text[4]; text[0] = 1; text[1] = (char)(2 * k); text[2] = 3; text[3] = 4;
  struct PN pn; pn.p = text + k; pn.n = 1;
  if (pointerInt(pn, 2) != 213 || through(pointerInt, pn) != 313) return 26;
  struct PPN ppn; ppn.p = text; ppn.q = text + 3 * k; ppn.n = 2;
  if (pointers(ppn, 1) != 123) return 27;
  ppn = pointersRet(text + 2, -k);
  if (ppn.p != text + 1 || ppn.q != text + 3 || ppn.n != -1) return 28;
  if (back(1, 2, 3, 4, 5, 6, 7, 8, 9, text + 3, -2 * k) != text + 1) return 29;
  int wide = 0x70102 * k, two = 0x7002 * k;
  if (narrowU8(wide) != 10 || narrowS16(wide) != 0x50a || narrowBool(&two) || narrowArgs((signed char)(k - 2), (unsigned short)(wide >> 1), wide > 1) != 0x8081 * 10 + 99) return 41;
#if defined(__m68k__) || defined(__hppa__)
  // as g++ passes scoped enums: the upper bits are undefined
  int (*volatile unextended)(int, int, int) = (int (*)(int, int, int))narrowArgs;
  if (unextended(0x701ff, wide >> 1, 0x70101) != 0x8081 * 10 + 99) return 42;
#endif
#ifdef VARIADIC
  if (vaPass(4, text, 0., text + k, 1., text + 2, 2., text + 3, 3.) != 1357) return 30;
#endif
#if defined(__x86_64__) && defined(__ILP32__)
  int (*volatile sp)(int, int, int, int, int, int, unsigned long long) = (int (*)(int, int, int, int, int, int, unsigned long long))stackPointer;
  if (sp(k, 0, 0, 0, 0, 5, 0xdeadbeef00000000ull | (unsigned)(text + 3)) != 10) return 31;
  if (!upperZero(text, 1) || !upperZero(text, -1u) || !upperZero(text + 8, -16u)) return 32;
  unsigned long long (*volatile wp)(char*, unsigned) = (unsigned long long (*)(char*, unsigned))wrapped;
  if (wp(text, -8u) >> 32) return 33;
#endif
#ifdef LATESINGLE
  if (lateSingle(f8, f5, 5, 6) != 6543) return 24;
#endif
#ifdef COMPLEX
  _Complex float z = complexF(1 * (float)k, 2);
  _Complex double w = complexD(3 * k, 4);
  if (__real__ z != 1 || __imag__ z != 2 || __real__ w != 3 || __imag__ w != 4) return 17;
  if (complexArg(z, w, 5) != 54321) return 18;
  if (complexMany(1 * k, w, complexF(3 * k, 7), z, 6, w) != 462341) return 29;
  if (complexLast(1, 0, 0, 0, 0, 0, 2 * k, w, 5) != 54321) return 43;
#endif
#ifdef COMPLEXINT
  _Complex int ci = complexI(-2 * k);
  if (__real__ ci != -2 || __imag__ ci != 2) return 44;
  _Complex unsigned char cb; __real__ cb = (unsigned char)(3 * k); __imag__ cb = 4;
  _Complex short cs; __real__ cs = 5; __imag__ cs = (short)(-3 * k);
  _Complex long long cl; __real__ cl = 0; __imag__ cl = 6 * k;
  if (complexInts(1, ci, cb, cs, cl, ci, 7) != 72654321) return 45;
  if (vaComplex(1, z, cs, 5 * k, w) != 4347211) return 46;
#endif
#if defined(COMPLEX) && __LDBL_MANT_DIG__ > 64
  static const long double val[] = { 0.1L, -0.2L, 0.3L, 0.4L, 0.7L, 1.1L };
  struct OneLong q1 = { val[1] };
  struct TwoLongs q2 = { 5, val[4], val[2] };
  _Complex long double qc;
  __real__ qc = val[0];
  __imag__ qc = val[4];
  for (int j = 0; j < 6; j++) {
    long double x = quadArg(j * k, val[0], 0.5, q1, q2, val[3], qc, 7, val[5]);
    if (differ(&x, &val[j])) return 30 + j;
  }
  q1 = quadOne(q1, val[5]);
  q2 = quadTwo(q2, k);
  qc = quadComplex(val[3], qc);
  if (differ(&q1.x, &val[5]) || q2.a != 6 || differ(&q2.x, &val[2]) || differ(&q2.y, &val[4])) return 36;
  if (differ(&qc, &val[3]) || differ((char*)&qc + 16, &val[4])) return 37;
  long double got[3];
  LONGINT qi;
  qi.x = val[3];
  q1.x = val[1];
  if (quadOdd(1, q1, 2 * k, qi, 3, got) != 321 || differ(&got[0], &val[1]) || differ(&got[1], &val[3])) return 38;
#ifdef VAQUAD
  if (vaQuad(1, q1, 2 * k, val[4], qi, 3, got) != 321 || differ(&got[0], &val[1]) || differ(&got[1], &val[4]) || differ(&got[2], &val[3])) return 39;
#ifdef __aarch64__
  if (vaQuads(1, qc, 2 * k, 3.0, got) != 321 || differ(&got[0], &val[3]) || differ(&got[1], &val[4])) return 40;
#endif
#endif
#endif

#ifdef RECORDS
#define TRY(T, sets, sum) { struct T r = ret##T(5 * k); if ((int)(sum) != 6 || arg##T(1, r, 2 * k) != 261) return 47; }
  RECORDS(TRY)
#endif
#ifdef REGPARM
  if (regWide((short)k, 2, (3ll * k) << 32, 4) != 4321) return 26;
  if (regEnd(1, 2 * k, 3, 4) != 4321) return 27;
  if (regOne(&k, 2) != 21) return 28;
#endif
#ifdef VAFLOATS
  struct Cf cf; __real__ cf.z = 2; __imag__ cf.z = 3 * (float)k;
  union Uf uf; __real__ uf.z = 4 * (float)k; __imag__ uf.z = 9;
  struct Fl fl = { 5 }; struct Ff ff = { 8, 6 };
  if (vaFloats(1, cf, uf, 2 * k, fl, ff, cf) != 3654321) return 34;
#endif
  return 0;
}
#endif
