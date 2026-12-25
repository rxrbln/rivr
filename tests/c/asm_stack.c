// only: x86-64 i386 ppc ppc64 ppc64be m68k
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a register variable of the stack pointer as an operand reads the register,
   and the statement does not write it */
#include "rt.h"

#if defined(__x86_64__)
#define SP "rsp"
#define COPY "movq %1,%0"
#elif defined(__i386__)
#define SP "esp"
#define COPY "movl %1,%0"
#elif defined(__powerpc__)
#define SP "r1"
#define COPY "mr %0,%1"
#else
#define SP "sp"
#define COPY "move.l %1,%0"
#endif

__attribute__((noinline)) unsigned long distance(char* p) {
  register unsigned long sp asm(SP);
  unsigned long x;
  asm(COPY : "=r"(x) : "r"(sp));
  return (unsigned long)p - x;
}

__attribute__((noinline)) unsigned long kept(char* p) {
  register unsigned long sp asm(SP);
  unsigned long x;
  asm volatile(COPY : "=&r"(x), "+r"(sp));
  return (unsigned long)p - x;
}

int main(void) {
  char here[16];
  U(distance(here) < 4096), U(kept(here) < 4096), NL;
  return 0;
}
