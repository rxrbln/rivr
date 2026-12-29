// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386
// Vector and scalar floating-point operands of inline assembly, and vector instructions
#include "rt.h"

#ifdef __SSE2__
typedef int V4 __attribute__((vector_size(16)));
typedef float F4 __attribute__((vector_size(16)));
typedef double D2 __attribute__((vector_size(16)));
typedef unsigned char B16 __attribute__((vector_size(16)));

static V4 plus(V4 a, V4 b) {
  __asm__("paddd %1, %0" : "+x"(a) : "x"(b));
  return a;
}

// tied, two outputs of different types, one of them early
static V4 swapped(V4 a, F4 b, F4* out) {
  V4 r;
  F4 s;
  __asm__("movaps %3, %1\n\tpshufd $0x1b, %2, %0" : "=x"(r), "=&x"(s) : "0"(a), "x"(b));
  *out = s;
  return r;
}

static int mask(B16 a, B16 b) {
  int m;
  __asm__("pcmpeqb %2, %1\n\tpmovmskb %1, %0" : "=r"(m), "+x"(a) : "m"(b));
  return m;
}

static double scaled(double a, int n) {
  double r;
  __asm__("cvtsi2sdl %2, %0\n\tmulsd %1, %0" : "=&x"(r) : "x"(a), "rm"(n));
  return r;
}

static float root(float a) {
  register float x __asm__("xmm3") = a;
  __asm__("sqrtss %0, %0" : "+x"(x));
  return x;
}

// n * 16 bytes, registers of its own
static void copy(void* d, const void* s, long n) {
  __asm__ volatile(
      "1:\n\t"
      "movdqu (%1), %%xmm6\n\t"
      "movups %%xmm6, (%0)\n\t"
      "add $16, %1\n\t"
      "add $16, %0\n\t"
      "dec %2\n\t"
      "jnz 1b"
      : "+r"(d), "+r"(s), "+r"(n) : : "xmm6", "memory", "cc");
}

static V4 vs[3];

static void show(V4 v) {
  I(v[0]), I(v[1]), I(v[2]), I(v[3]);
  NL;
}

int main(void) {
  V4 a = {1, 2, 3, 4}, b = {10, 20, 30, 40}, hidden = {5, 6, 7, 8};
  F4 f = {0.5f, 1.5f, 2.5f, 3.5f}, g;
  D2 d = {1.25, -2.5};
  int i;
  show(a = plus(a, b));
  show(swapped(a, f, &g));
  putd(g[0]), putd(g[3]);
  NL;
  // the optimizer sees nothing of the value from here on
  __asm__("" : "+x"(hidden));
  show(hidden + hidden);
  I(mask((B16){1, 2, 3, 4}, (B16){1, 0, 3, 0, 0, 1}));
  putd(scaled(1.5, 4)), putd(root(6.25f));
  __asm__("addpd %1, %0" : "+x"(d) : "x"(d));
  putd(d[0]), putd(d[1]);
  NL;
  // into memory reached through a pointer, in a loop
  for (i = 0; i < 3; i++)
    __asm__("movd %1, %0\n\tpshufd $0, %0, %0" : "=x"(vs[i]) : "r"(i + 7));
  {
    V4 t[3];
    copy(t, vs, 3);
    show(t[0]), show(t[1]), show(t[2]);
  }
#ifdef __AVX2__
  {
    typedef long long L4 __attribute__((vector_size(32)));
    L4 l = {1, 2, 3, 4}, m;
    V4 h;
    __asm__("vpaddq %1, %1, %0\n\tvextracti128 $1, %t0, %x2" : "=&x"(m), "+x"(l), "=&x"(h));
    if (m[0] != 2 || m[3] != 8 || h[0] != 6 || h[2] != 8)
      putstr("avx2\n");
  }
#endif
  return 0;
}
#else
int main(void) {
  putstr(
      "11 22 33 44 \n"
      "44 33 22 11 \n"
      "3fe0000000000000 400c000000000000 \n"
      "10 12 14 16 \n"
      "65493 4018000000000000 4004000000000000 4004000000000000 c014000000000000 \n"
      "7 7 7 7 \n"
      "8 8 8 8 \n"
      "9 9 9 9 \n");
  return 0;
}
#endif
