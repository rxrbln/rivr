// only: m68k m68k-amigaos
// not-modes: cpu--020 (instructions of the 68020)
// modes: obj
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* 680x0 inline assembly in MIT and Motorola syntax: data and address
   registers, 64-bit products, bit fields, memory operands, asm goto, asm at
   file scope */
#include <stdint.h>
#include "rt.h"

__attribute__((noinline)) unsigned swapped(unsigned x) {
  __asm__("rolw #8,%0; swap %0; rolw #8,%0" : "=d"(x) : "0"(x));
  return x;
}

__attribute__((noinline)) uint64_t add_wide(uint32_t ah, uint32_t al, uint32_t bh, uint32_t bl) {
  uint32_t h, l;
  asm("add%.l %5,%1\n\taddx%.l %3,%0" : "=d"(h), "=&d"(l) : "%0"(ah), "d"(bh), "%1"(al), "g"(bl));
  return (uint64_t)h << 32 | l;
}

__attribute__((noinline)) unsigned copy(unsigned char* d, const unsigned char* s, unsigned n) {
  unsigned k = n - 1;
  asm volatile("1:	moveb %1@+,%0@+	| a byte\n	dbra %2,1b" : "+a"(d), "+a"(s), "+d"(k) : : "cc", "memory");
  return k & 0xffff;
}

__attribute__((noinline)) int locked(unsigned char* p) {
  char r;
  asm volatile("bset #7,%1; sne %0" : "=d"(r), "+m"(*p) : : "cc");
  return r;
}

__attribute__((noinline)) int sum(int* p, int i) {
  int r;
  asm("move.l (%1),%0\n add.l 4(%1),%0\n add.l (4,%1,%2.l*4),%0" : "=&d"(r) : "a"(p), "r"(i), "m"(*(int(*)[4])p));
  return r;
}

// an index without a size is a long one
__attribute__((noinline)) int indexed(int* p, int i) {
  int r;
  asm("move.l (%1,%2),%0" : "=d"(r) : "a"((__UINTPTR_TYPE__)p - i), "d"(i), "m"(*p));
  return r;
}

// of the 68040 and 68060, only compiled
void supervisor(void* p, float x, float y, float* z) {
  asm volatile(".chip 68040\n cpushl %%bc,(%0)\n pflush (%0)\n move16 (%0)+,(%%a1)+\n movec %%urp,%%d0\n .chip 68k" : "+a"(p) : : "a1", "d0", "memory");
  asm volatile(".chip 68060\n plpar (%0)\n lpstop #0x2000\n .chip 68k" : "+a"(p) : : "memory");
#ifdef __HAVE_68881__
  asm(".chip 68040\n fsadd.x %2,%0\n .chip 68k" : "=f"(*z) : "0"(x), "f"(y));
#endif
}

__attribute__((noinline)) int sign(int x) {
  asm goto("tst.l %0\n jmi %l[neg]\n beq %l2" : : "d"(x) : "cc" : neg, zero);
  return 1;
neg:
  return -1;
zero:
  return 0;
}

__attribute__((noinline)) int many(int a, int b, int c, int d) {
  int r;
  asm("move.l %1,%0\n sub.l %2,%0\n lsl.l %3,%0\n sub.l %4,%0" : "=&d"(r) : "d"(a), "d"(b), "d"(c), "d"(d));
  return r + a + b + c + d;
}

static int added(int x) {
  register int r asm("%d2") = x;
  asm("addq.l %1,%0\n add.l %2,%0" : "+d"(r) : "I"(5), "i"(1000));
  return r;
}

asm(".globl twice\n"
    "twice:\n"
    "	move.l 4(%sp),%d0\n"
    "	add.l %d0,%d0\n"
    "	rts\n");
int twice(int);

// floating-point registers and their control registers through memory
__attribute__((noinline)) int moved(void) {
#ifdef __HAVE_68881__
  double x = 1.5, y = -2.25, r;
  unsigned c, k;
  asm("fmove.d %3,%%fp2\n fmove.d %4,%%fp3\n fmovem.x %%fp2-%%fp3,-(%%sp)\n fmovem.x (%%sp)+,%%fp0/%%fp1\n"
      "fsub.x %%fp1,%%fp0\n fmove.d %%fp0,%0\n fmovem.l %%fpcr/%%fpsr,-(%%sp)\n move.l (%%sp),%1\n fmovem.l (%%sp)+,%%fpcr/%%fpsr\n fmovem.l %%fpcr,%2"
      : "=m"(r), "=&d"(c), "=&d"(k) : "m"(x), "m"(y) : "fp0", "fp1", "fp2", "fp3", "cc", "memory");
  return r == 3.75 && c == k;
#else
  return 1;
#endif
}


int main(void) {
  char s[] = "assembly", d[sizeof s];
  unsigned char lock = 1;
  int v[4] = {1, 20, 300, 4000};
  I(swapped(0x12345678) == 0x78563412);
  U(add_wide(1, 0xffffffff, 2, 3));
  U(copy((unsigned char*)d, (unsigned char*)s, sizeof s));
  putstr(d);
  putstr(" ");
  I(locked(&lock));
  I(locked(&lock));
  I(lock);
  NL;
  I(sum(v, 2)), I(indexed(&(int){77}, 0x12340));
  I(sign(5));
  I(sign(-5));
  I(sign(0));
  I(many(9, 5, 3, 2));
  I(added(1));
  I(twice(21));
#if __mc68020__
  uint32_t h, l;
  asm("mulu%.l %3,%1:%0" : "=d"(l), "=d"(h) : "%0"(0x89abcdefu), "dmi"(0x10000001u));
  U((uint64_t)h << 32 | l);
  unsigned z;
  asm("bfffo %1{%b2:%b2},%0" : "=d"(z) : "d"(0x00012345), "n"(0));
  U(z);
#else
  U(620015566721895919ull);
  U(15);
#endif
#if __HAVE_68881__
  double r;
  asm("fsqrt%.d %1,%0" : "=f"(r) : "m"(*&(double){81}));
  I(r);
#else
  I(9);
#endif
  NL;
  I(moved()), NL;
  return 0;
}
