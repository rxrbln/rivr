// only: x86-64 x32 i386
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* GNU extended inline assembly: memory operands, byte registers, lock, operand sizes */
#include <stdint.h>
#include "rt.h"

static uint32_t load_idx(const uint32_t* p, uintptr_t i) {
  uint32_t r;
  asm("movl 4(%1,%2,4), %0" : "=r"(r) : "r"(p), "r"(i) : "memory");
  return r;
}

static uint32_t swap_low_bytes(uint32_t x) {
  asm("xchgb %h0, %b0" : "+a"(x));
  return x;
}

static uint32_t fetch_add(uint32_t* p, uint32_t v) {
  asm volatile("lock xaddl %0, %1" : "+r"(v), "+m"(*p) : : "memory", "cc");
  return v;
}

static uint32_t cas(uint32_t* p, uint32_t old, uint32_t nw) {
  asm volatile("lock cmpxchgl %2, %1" : "+a"(old), "+m"(*p) : "r"(nw) : "memory", "cc");
  return old;
}

static uint32_t above(uint32_t a, uint32_t b) {
#ifdef __x86_64__
  asm(".p2align 4\n\tcmpl %1, %0\n\tcmova %1, %0" : "+r"(a) : "r"(b) : "cc");
#else  // the i486 has no cmov
  if (a > b)
    a = b;
#endif
  return a;
}

static uint32_t below(uint32_t a, uint32_t b) {
#ifdef __x86_64__
  asm("cmpl %1, %0\n\tcmovbl %1, %0" : "+r"(a) : "rm"(b) : "cc");
#else  // the i486 has no cmov
  if (a < b)
    a = b;
#endif
  return a;
}

static uint32_t lea_imul(uint32_t a, uint32_t b) {
  uint32_t r;
  asm("leal 3(%1,%2,2), %0\n\t"
      "imull $5, %0, %0"
      : "=&r"(r)
      : "r"(a), "r"(b)
      : "cc");
  return r;
}

static uint32_t shl_cl(uint32_t x, uint32_t n) {
  asm("shll %%cl, %0" : "+r"(x) : "c"(n) : "cc");
  return x;
}

static uint16_t neg16(uint16_t x) {
  asm("negw %0" : "+r"(x) : : "cc");
  return x;
}

static uint8_t add8(uint8_t a, uint8_t b) {
  asm("addb %b1, %b0" : "+q"(a) : "q"(b) : "cc");
  return a;
}

static uint32_t alu_mem(uint32_t* p) {
  asm volatile("addl $1000, (%0)\n\t"
               "subl $3, (%0)\n\t"
               "xorl $0xff, 4(%0)\n\t"
               "notl 8(%0)"
               :
               : "r"(p)
               : "memory", "cc");
  return p[0] + p[1] + p[2];
}

// operand modifiers: a constant negated and without '$', an address, 8 bytes behind the operand
static int modifiers(const int* p) {
  int r, s, t;
  asm("movl %a3, %0; addl $%n4, %0; movl %c4(%3), %1; movl %H5, %2" : "=&r"(r), "=&r"(s), "=&r"(t) : "r"(p), "i"(4), "m"(*p) : "cc");
  return r + s * 10 + t * 100;
}
static int hits;
static void hit(void) { asm("incl %0" : "+m"(hits) : : "cc"); }
// a function's address in a register
static void call(void) {
  void (*f)(void);
  asm("" : "=r"(f) : "0"(hit));
  f();
}

// an input tied by its name, '&' behind the letter
static int tied(int a, int b) {
  asm("imull %[b], %[r]" : [r] "=r"(a) : [b] "r"(b), "[r]"(a + 1) : "cc");
  return a;
}
static int early(int x, int y) {
  int r;
  asm("movl $1, %0; addl %1, %0; addl %2, %0" : "=r&"(r) : "r"(x), "r"(y) : "cc");
  return r;
}

// memory with a segment
static int segment(const int* p) {
  int a, b;
  __asm__("movl %%ds:4(%2), %0\n\tmovl %%es:%3, %1" : "=&r"(a), "=r"(b) : "r"(p), "m"(p[2]));
  return a * 10 + b;
}

int main(void) {
  asm("nop");
  uint32_t a[4] = {10, 20, 30, 40};
  I(load_idx(a, 1));
  I(swap_low_bytes(0x1234));
  uint32_t cell = 5;
  I(fetch_add(&cell, 7));
  I(cell);
  I(cas(&cell, 12, 99));
  I(cas(&cell, 12, 1));
  I(cell);
  I(lea_imul(10, 4));
  I(shl_cl(3, 4));
  I(neg16(5));
  I(add8(200, 100));
  uint32_t m[3] = {0, 0x0f, 0};
  I(alu_mem(m));
  I(above(3, 9)), I(above(9, 4)), I(below(3, 9)), I(below(9, 4));
  NL;
  int far[3] = {1, 2, 3};
  call();
  I(modifiers(far)), I(hits), I(tied(4, 6)), I(early(20, 30)), I(segment(far));
  NL;
  return 0;
}
