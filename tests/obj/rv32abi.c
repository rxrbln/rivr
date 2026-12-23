// RV32's ILP32D, ILP32F and ILP32 between rivr and the C compiler: compiled by both, by one as the
// functions and by the other (CALLER) as check(), which gives the number of the failing check; without
// float arithmetic, whose helpers each compiler names differently
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>

#ifdef CALLER
#define F(sig, ...) sig;
#else
#define F(sig, ...) sig { __VA_ARGS__ }
#endif

typedef unsigned u32;
typedef long long i64;
struct D { double d; };
struct DD { double a, b; };
struct FF { float a, b; };
struct FI { float f; int i; };
struct ID { int i; double d; };
struct FD { float f; double d; };
struct II { int a, b; };
struct L { i64 l; };
struct B7 { char c[7]; };
struct I3 { int a, b, c; };
struct __attribute__((aligned(8))) A8 { int a; };

// the words of the arguments as the callee has them
#ifdef CALLER
extern u32 seen[32], nseen;
#else
u32 seen[32], nseen;
static void put(const void* p, u32 n) {
  const u32* w = p;
  for (u32 i = 0; i < n / 4; i++)
    seen[nseen++] = w[i];
}
#define P(x) put(&x, sizeof(x));
#endif

F(void mixed(double a, int b, double c, i64 d, float e, double f), P(a) P(b) P(c) P(d) P(e) P(f))
F(void split(int a, int b, int c, int d, int e, int f, int g, i64 h, int i, i64 j), P(a) P(g) P(h) P(i) P(j))
// past fa7 floats go in integer registers, then on the stack
F(void doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i,
               float j, double k, int l, double m, double n, float o), P(a) P(h) P(i) P(j) P(k) P(l) P(m) P(n) P(o))
F(void structs(int x, struct D a, struct FF b, struct FI c, struct ID d, struct FD e),
  P(x) P(a) P(b) P(c) P(d.i) P(d.d) P(e.f) P(e.d))
F(void words(int x, struct L a, struct II b, struct DD c, struct I3 d, struct A8 e, int y),
  P(x) P(a) P(b) P(c) P(d) P(e.a) P(y))
F(double retD(double a), return a;)
F(float retF(int k, float a), return a;)
F(i64 retL(i64 a, int k), return a + k;)
F(struct DD retDD(double a, double b), struct DD r = {b, a}; return r;)
F(struct FI retFI(float a, int b), struct FI r = {a, b}; return r;)
F(struct ID retID(double a, int b), struct ID r = {b, a}; return r;)
F(struct II retII(int a, int b), struct II r = {b, a}; return r;)
F(struct D retSD(double a), struct D r = {a}; return r;)
F(struct B7 retB7(int k), struct B7 r = {{(char)k, 2, 3, 4, 5, 6, 7}}; return r;)
F(struct I3 retI3(int k), struct I3 r = {k, k + 1, k + 2}; return r;)

// '...': pairs of 8-byte alignment from an even register, read by the C compiler's va_arg
#if defined(CALLER) ? defined(__rivr__) : !defined(__rivr__)
#define VARIADIC
F(void va1(int n, ...), va_list ap; va_start(ap, n); i64 a = va_arg(ap, i64); int b = va_arg(ap, int);
  double c = va_arg(ap, double); int d = va_arg(ap, int); i64 e = va_arg(ap, i64); int f = va_arg(ap, int);
  va_end(ap); P(n) P(a) P(b) P(c) P(d) P(e) P(f))
F(struct I3 va2(int n, double x, ...), va_list ap; va_start(ap, x); double a = va_arg(ap, double);
  int b = va_arg(ap, int); struct D c = va_arg(ap, struct D); struct II d = va_arg(ap, struct II);
  struct DD e = va_arg(ap, struct DD); struct A8 f = va_arg(ap, struct A8); struct FI g = va_arg(ap, struct FI);
  va_end(ap); P(n) P(x) P(a) P(b) P(c) P(d) P(e) P(f.a) P(g) struct I3 r = {n, b, 3}; return r;)
#endif

#ifdef CALLER
static int bad(const u32* want, u32 n) {
  int r = nseen != n;
  for (u32 i = 0; i < n; i++)
    r |= seen[i] != want[i];
  nseen = 0;
  return r;
}
#define WANT(...) ({ static const u32 w[] = {__VA_ARGS__}; bad(w, sizeof(w) / sizeof(w[0])); })
// the words of 1.5 and 2.5, 0.5f and 3.5f and of a long long
#define D1 0, 0x3ff80000
#define D2 0, 0x40040000
#define F1 0x3f000000
#define F2 0x40600000
#define L1 0x89abcdef, 0x01234567

static volatile double d1 = 1.5, d2 = 2.5;
static volatile float f1 = 0.5f, f2 = 3.5f;
static volatile i64 l1 = 0x0123456789abcdef;
static volatile int one = 1;

int check(void) {
  int k = one;
  double a = d1, b = d2;
  float f = f1, g = f2;
  i64 l = l1;
  mixed(a, k, b, l, f, b);
  if (WANT(D1, 1, D2, L1, F1, D2)) return 1;
  split(k, 2, 3, 4, 5, 6, 7, l, 8, l);
  if (WANT(1, 7, L1, 8, L1)) return 2;
  doubles(a, a, a, a, a, a, a, b, a, g, b, k, a, b, f);
  if (WANT(D1, D2, D1, F2, D2, 1, D1, D2, F1)) return 3;
  struct D sd = {a};
  struct FF ff = {f, g};
  struct FI fi = {g, k + 1};
  struct ID id = {k + 2, b};
  struct FD fd = {f, a};
  structs(k, sd, ff, fi, id, fd);
  if (WANT(1, D1, F1, F2, F2, 2, 3, D2, F1, D1)) return 4;
  struct L sl = {l};
  struct II ii = {k, 2};
  struct DD dd = {a, b};
  struct I3 i3 = {k, 2, 3};
  struct A8 a8 = {k + 8};
  words(k, sl, ii, dd, i3, a8, 5);
  if (WANT(1, L1, 1, 2, D1, D2, 1, 2, 3, 9, 5)) return 5;
  d1 = retD(b);
  if (*(volatile u32*)&d1 != 0 || ((volatile u32*)&d1)[1] != 0x40040000) return 6;
  f1 = retF(k, g);
  if (*(volatile u32*)&f1 != F2) return 7;
  if (retL(l, k) != l + 1) return 8;
  dd = retDD(a, b);
  if (((u32*)&dd)[1] != 0x40040000 || ((u32*)&dd)[3] != 0x3ff80000) return 9;
  fi = retFI(f, k);
  if (*(u32*)&fi != F1 || fi.i != 1) return 10;
  id = retID(a, k);
  if (id.i != 1 || ((u32*)&id)[3] != 0x3ff80000) return 11;
  ii = retII(k, 7);
  if (ii.a != 7 || ii.b != 1) return 12;
  sd = retSD(b);
  if (((u32*)&sd)[1] != 0x40040000) return 13;
  struct B7 b7 = retB7(k);
  if (b7.c[0] != 1 || b7.c[4] != 5 || b7.c[6] != 7) return 14;
  i3 = retI3(k);
  if (i3.a != 1 || i3.c != 3) return 15;
#ifdef VARIADIC
  va1(k, l, 2, a, 3, l, 4);
  if (WANT(1, L1, 2, D1, 3, L1, 4)) return 16;
  dd.a = a, dd.b = b, sd.d = a;
  i3 = va2(k, b, a, 6, sd, ii, dd, a8, fi);
  if (WANT(1, D2, D1, 6, D1, 7, 1, D1, D2, 9, F1, 1)) return 17;
  if (i3.a != 1 || i3.b != 6 || i3.c != 3) return 18;
#endif
  return 0;
}
#endif
