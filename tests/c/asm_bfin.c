// only: bfin
// modes: obj
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* Blackfin inline assembly in Analog Devices' syntax: data and pointer
   registers, halves, shifts, memory with side effects, hardware loops, jumps,
   the stack, register names, asm goto, asm at file scope */
#include <stdint.h>
#include "rt.h"

__attribute__((noinline)) int sums(int a, int b) {
  int r;
  __asm__("%0 = %1 + %2; %0 <<= 3; %0 += -5; %0 = -%0;" : "=d"(r) : "d"(a), "d"(b));
  return r;
}

__attribute__((noinline)) unsigned swapped(unsigned x) {
  unsigned r;
  __asm__("%0 = PACK (%h1, %d1);" : "=d"(r) : "d"(x));
  return r;
}

__attribute__((noinline)) int bits(unsigned x) {
  int n, t;
  __asm__("%h0 = ONES %2;\n %0 = %h0 (Z);\n %1 = %2 >> 4;\n %0 = %0 | %1;" : "=&d"(n), "=&d"(t) : "d"(x));
  return n;
}

/* the size of an access of a P register's displacement, its steps */
__attribute__((noinline)) int gather(const int* p, const unsigned char* b, const short* h) {
  int r, t;
  __asm__("%0 = [%2 + 4]; %1 = [%2++]; %0 = %0 + %1; %1 = [%2];\n"
          "%0 = %0 + %1; %1 = B[%3 + 3] (Z); %0 = %0 + %1; %1 = W[%4 - 2] (X); %0 = %0 + %1;"
          : "=&d"(r), "=&d"(t), "+a"(p) : "a"(b), "a"(h));
  return r;
}

__attribute__((noinline)) void fill(int* p, int v, unsigned n) {
  __asm__ volatile("LSETUP (1f, 2f) LC0 = %1;\n1: [%0++] = %2;\n2: %2 += 1;" : "+a"(p), "+a"(n), "+d"(v) : : "LC0", "LT0", "LB0", "memory", "cc");
}

__attribute__((noinline)) unsigned count(unsigned x) {
  unsigned n;
  __asm__("%0 = 0;\n1: CC = %1 == 0; IF CC JUMP 2f (BP);\n\t%0 += 1; %1 >>= 1; JUMP.S 1b;\n2:" : "=&d"(n), "+d"(x) : : "cc");
  return n;
}

__attribute__((noinline)) int synced(int v) {
  int r;
  __asm__ volatile("CSYNC; SSYNC; %0 = %1; %0 += 7;" : "=&d"(r) : "d"(v));
  return r;
}

__attribute__((noinline)) int pushed(int a, int b) {
  __asm__ volatile("[--SP] = %0; [--SP] = (P5:3); %0 = %1; (P5:3) = [SP++]; %1 = [SP++];" : "+d"(a), "+d"(b));
  return a * 1000 + b;
}

__attribute__((noinline)) unsigned named(unsigned a) {
  register unsigned r __asm__("R3") = a;
  __asm__("P0 = R3; P0 += 4; I0 = P0; M0 = 8 (X); I0 += M0; R3 = I0;" : "+d"(r) : : "P0", "I0", "M0");
  return r;
}

/* the call overwrites the return address */
__attribute__((noinline)) int called(int x) {
  __asm__ volatile("CALL 1f; JUMP 2f;\n1: %0 += 1; RTS;\n2:" : "+d"(x) : : "RETS");
  return x;
}

__attribute__((noinline)) int sign(int x) {
  __asm__ goto("CC = %0 < 0; IF CC JUMP %l1; CC = %0; IF !CC JUMP %l2;" : : "d"(x) : "cc" : minus, zero);
  return 1;
minus:
  return -1;
zero:
  return 0;
}

__attribute__((noinline)) int test_and_set(unsigned char* p) {
  int was;
  __asm__ volatile("TESTSET (%1); %0 = CC;" : "=d"(was) : "a"(p) : "cc", "memory");
  return was;
}

int main(void) {
  int a[6] = {10, 200, 3000, 0, 0, 0};
  unsigned char b[4] = {1, 2, 3, 250}, lock = 0;
  short h[2] = {-1000, 7};
  I(sums(3, 4)), U(swapped(0x12345678)), I(bits(0xf0f)), I(gather(a, b, h + 1)), NL;
  fill(a, 40, 6);
  for (int i = 0; i < 6; i++)
    I(a[i]);
  NL;
  I(count(0x1234)), I(synced(5)), I(pushed(12, 34)), I(named(100)), I(called(9)), NL;
  I(sign(-5)), I(sign(0)), I(sign(5)), NL;
  I(test_and_set(&lock)), I(test_and_set(&lock)), I(lock), NL;
  return 0;
}
