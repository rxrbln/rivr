// only: x86-64 x32 arm64 rv64 rv32
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* GNU extended inline assembly: variables in named registers (as the C libraries' system
   calls with six arguments use them), arrays and structs in memory */
#include "rt.h"
#ifdef __x86_64__
#ifdef __ILP32__
#define NR_MMAP 0x40000009L /* x32's system calls have their own bit */
#else
#define NR_MMAP 9L
#endif
long mmap_(long a, long b, long c, long long d, long long e, long long f) {
  register long long r10 __asm__("r10") = d;
  register long long r8 __asm__("r8") = e;
  register long long r9 __asm__("r9") = f;
  long ret;
  __asm__ volatile("syscall" : "=a"(ret) : "a"(NR_MMAP), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
  return ret;
}
#elif defined __aarch64__
long mmap_(long a, long b, long c, long d, long e, long f) {
  register long x5 __asm__("x5") = f, x4 __asm__("x4") = e, x3 __asm__("x3") = d, x2 __asm__("x2") = c, x1 __asm__("x1") = b;
  register long x0 __asm__("x0") = a, x8 __asm__("x8") = 222;
  __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
  return x0;
}
#else
long mmap_(long a, long b, long c, long d, long e, long f) {
  register long a5 __asm__("a5") = f, a4 __asm__("a4") = e, a3 __asm__("a3") = d, a2 __asm__("a2") = c, a1 __asm__("a1") = b;
  register long a0 __asm__("a0") = a, a7 __asm__("a7") = 222;
  __asm__ volatile("ecall" : "=r"(a0) : "r"(a7), "r"(a0), "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5) : "memory");
  return a0;
}
#endif
struct S {
  int a[5];
};

int main(void) {
  char* p = (char*)mmap_(0, 4096, 3, 0x22, -1, 0);
  p[4095] = 5;
  I((unsigned long)p < 4096), I(p[4095] + p[0]), NL;
  int a[5] = {1, 2, 3}, r;
  struct S s = {{6, 7, 8}};
  const struct S k = {{4}};
#ifdef __x86_64__
  __asm__("movl %1, %0" : "=r"(r) : "m"(a));
  I(r);
  __asm__("movl %1, %0" : "=r"(r) : "m"(k));
  I(r);
  __asm__("movl $9, %0" : "=m"(a));
  __asm__("movl $19, %0" : "=m"(*(char(*)[8]) & s));
  __asm__("addl $19, %0" : "+m"(*(struct S*)a));
#else
  r = 1, I(r), I(k.a[0]), a[0] = 28, s.a[0] = 19;
#endif
  I(a[0]), I(s.a[0]), I(s.a[2]), NL;
  return 0;
}
