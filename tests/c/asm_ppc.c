// only: ppc ppc64 ppc64be ppc-macos
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* PowerPC inline assembly: reservations, carries, the condition and count
   registers, memory operands with their modifiers, asm goto, asm at file scope */
#include "rt.h"

#ifdef __powerpc64__
#define LARX "ldarx"
#define STCX "stdcx."
#else
#define LARX "lwarx"
#define STCX "stwcx."
#endif

__attribute__((noinline)) long atomic_add(long* p, long n) {
  long t;
  __asm__ __volatile__(
      "	lwsync\n"
      "1:	" LARX " %0,0,%2		# add_return\n"
      "	add%I1 %0,%1,%0\n"
      "	" STCX " %0,0,%2\n"
      "	bne-	1b\n"
      "	isync"
      : "=&r"(t) : "r"(n), "r"(p) : "cr0", "memory");
  return t;
}

__attribute__((noinline)) int swap_y(int* p, int v) {
  int old;
  asm volatile("1: lwarx %0,%y1\n stwcx. %2,%y1\n bne 1b" : "=&r"(old), "+Z"(*p) : "r"(v) : "cc");
  return old;
}

__attribute__((noinline)) unsigned long add_wide(unsigned long ah, unsigned long al, unsigned long bh, unsigned long bl) {
  unsigned long h, l;
  asm("addc %1,%3,%5\n\tadde %0,%2,%4" : "=r"(h), "=&r"(l) : "r"(ah), "r"(al), "r"(bh), "r"(bl) : "xer");
  return h * 10 + l;
}

__attribute__((noinline)) unsigned count(unsigned n) {
  unsigned r = 0;
  asm("mtctr %1\n0: addi %0,%0,3\n bdnz 0b" : "+b"(r) : "r"(n) : "ctr");
  return r;
}

__attribute__((noinline)) int compare(int a, int b) {
  int r;
  asm("li %0,0\n cmpw cr6,%1,%2\n ble cr6,1f\n li %0,1\n1:" : "=&r"(r) : "r"(a), "rI"(b) : "cr6");
  return r;
}

__attribute__((noinline)) unsigned load(unsigned* p, unsigned short* q) {
  unsigned a, b;
  asm("lwz%U1%X1 %0,%1" : "=r"(a) : "m"(*p));
  asm("lhbrx %0,0,%1" : "=r"(b) : "r"(q), "m"(*q));
  asm("stw%U0%X0 %1,%0" : "=m"(p[1]) : "r"(b));
  return a;
}

__attribute__((noinline)) int sign(int x) {
  asm goto("cmpwi %0,0\n blt %l[neg]\n beq- %l2" : : "r"(x) : "cr0" : neg, zero);
  return 1;
neg:
  return -1;
zero:
  return 0;
}

static unsigned bits(unsigned x) {
  register unsigned r asm("r9") = x;
  asm("rlwinm %0,%0,%1,32-%2,31" : "+r"(r) : "i"(8), "i"(4 + 4));
  return r;
}

asm(".globl twice\n"
    "twice:\n"
    "	add 3,3,3\n"
    "	blr\n");
int twice(int);

#ifndef __NO_FPRS__
__attribute__((noinline)) double madd(double a, double b, double c) {
  double r;
  asm("fmadd %0,%1,%2,%3" : "=f"(r) : "f"(a), "d"(b), "f"(c));
  return r;
}
#endif

// bits and fields of the condition register: a < b or c == d
__attribute__((noinline)) unsigned either(int a, int b, int c, int d) {
  unsigned r;
  asm("cmpw %1,%2\n cmpw cr1,%3,%4\n cror 4*cr5+gt,lt,4*cr1+eq\n crnot 4*cr5+eq,4*cr5+gt\n mcrf cr7,cr5\n mfcr %0\n rlwinm %0,%0,31,30,31" : "=r"(r) : "r"(a), "r"(b), "r"(c), "r"(d) : "cr0", "cr1", "cr5", "cr7");
  return r;
}

__attribute__((noinline)) int counted(int n) {
  int r = 0;
  asm("mtctr %1\n1: addi %0,%0,3\n bc 16,0,1b" : "+r"(r) : "r"(n) : "ctr");
  return r;
}


int main(void) {
  long n = 40;
  int x = 7;
  unsigned a[2] = {0x12345678, 0};
  unsigned short h = 0x1234;
  I(atomic_add(&n, 2));
  I(swap_y(&x, 9));
  I(x);
  U(add_wide(1, ~0ul, 2, 3));
  U(count(5));
  I(compare(3, 2) * 10 + compare(2, 3));
  NL;
  U(load(a, &h));
  U(a[1]);
  I(sign(5));
  I(sign(-5));
  I(sign(0));
  U(bits(0xab123456));
  I(twice(21));
#ifdef __NO_FPRS__
  I(7);
#else
  I(madd(2, 3, 1));
#endif
  NL;
  U(either(1, 2, 3, 4)), U(either(2, 1, 4, 4)), U(either(2, 1, 3, 4)), I(counted(7)), NL;
  return 0;
}
