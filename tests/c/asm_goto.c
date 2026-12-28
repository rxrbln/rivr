// asm goto: jumps out of the template, with outputs, loops and scopes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386 arm64 rv64 rv32
#include "rt.h"
#if defined __x86_64__ || defined __i386__
#define ZERO "test %0, %0\n\tjz %l[zero]"
#define NEG "test %0, %0; js %l[neg]"
#define COUNT "1: dec %0; jz 2f; inc %1; jmp 1b; 2: cmp $5, %1; jb %l4; .byte 0x90"
#elif defined __aarch64__
#define ZERO "cbz %w0, %l[zero]"
#define NEG "tbnz %w0, #31, %l[neg]"
#define COUNT ".inst 0x1b007c00\n cbnz %w0, %l4"
#else
#define ZERO "beqz %0, %l[zero]"
#define NEG "bltz %0, %l[neg]"
#define COUNT "blez %0, 1f; j %l4; 1:"
#endif

__attribute__((noinline)) int sign(int x) {
  __asm__ goto(ZERO "\n" NEG : : "r"(x) : "cc" : zero, neg);
  return 1;
zero:
  return 0;
neg:
  return -1;
}

static inline int isZero(int x) {
  asm goto(ZERO : : "r"(x) : "cc" : zero);
  return 0;
zero:
  return 1;
}

// "+" operands count twice for the numbers of labels
__attribute__((noinline)) int count(int n) {
  int c = 0;
  asm goto(COUNT : "+r"(n), "+r"(c) : : "cc" : few);
  return 100;
few:
  return 200;
}

int never(int x) {
  asm goto("" : : : : out);
  x++;
out:
  return x;
}

int main() {
  I(sign(5)), I(sign(0)), I(sign(-7)), NL;
  int n = 0;
  for (int i = -3; i < 4; i++) {
    if (isZero(i & 1))
      n += 10;
    asm goto(ZERO : : "r"(i) : "cc" : zero);
    n++;
    continue;
  zero:
    n += 1000;
  }
  I(n), I(count(3)), I(never(4)), NL;
  return 0;
}
