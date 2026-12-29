// only: arm64
// modes: obj jit cpu
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* AArch64 inline assembly: integer, floating-point and vector instructions and their operands */
#include <stdint.h>
#include "rt.h"

typedef uint8_t v16 __attribute__((vector_size(16)));
typedef uint32_t v4 __attribute__((vector_size(16)));
typedef float f4 __attribute__((vector_size(16)));
typedef uint16_t h4 __attribute__((vector_size(8)));

static uint64_t add128(uint64_t a, uint64_t b, uint64_t* hi) {
  uint64_t lo, h;
  __asm__("adds %0, %2, %3\n\tadc %1, xzr, xzr" : "=&r"(lo), "=r"(h) : "r"(a), "r"(b) : "cc");
  *hi = h;
  return lo;
}

static uint32_t rev_bits(uint32_t v) {
  uint32_t r;
  __asm__("rbit %w0, %w1" : "=r"(r) : "r"(v));
  return r;
}

static int sum(const int* p, long n) {
  int s = 0, t;
  __asm__("1:\tldr %w[t], [%[p]], #4\n\tsubs %[n], %[n], #1\n\tadd %w[s], %w[s], %w[t]\n\tb.ne 1b"
          : [s] "+r"(s), [t] "=&r"(t), [p] "+r"(p), [n] "+r"(n) : : "cc", "memory");
  return s;
}

static unsigned swap_add(unsigned* p, unsigned v) {
  unsigned old, tmp, fail;
  __asm__ volatile("0: ldaxr %w0, %3\n  add %w1, %w0, %w4\n  stlxr %w2, %w1, %3\n  cbnz %w2, 0b"
                   : "=&r"(old), "=&r"(tmp), "=&r"(fail), "+Q"(*p) : "r"(v) : "memory");
  return old;
}

static double fused(double a, double b, double c) {
  double r;
  __asm__("fmadd %d0, %d1, %d2, %d3" : "=w"(r) : "w"(a), "w"(b), "w"(c));
  return r;
}

static float root(float a) {
  __asm__("fsqrt %s0, %s0" : "+w"(a));
  return a;
}

static uint32_t across(v4 a, v4 b) {
  uint32_t r;
  v4 t;
  __asm__("mla %0.4s, %2.4s, %3.s[1]\n\taddv %s0, %0.4s\n\tumov %w1, %0.s[0]" : "=&w"(t), "=r"(r) : "w"(a), "x"(b), "0"(a));
  return r;
}

static v16 shuffle(v16 a, v16 idx) {
  v16 r;
  __asm__("tbl %0.16b, {%1.16b}, %2.16b" : "=w"(r) : "w"(a), "w"(idx));
  return r;
}

static v4 widen(h4 a) {
  v4 r;
  __asm__("ushll %0.4s, %1.4h, %2" : "=w"(r) : "w"(a), "i"(3));
  return r;
}

static f4 scale(f4 a, float s) {
  __asm__("fmul %0.4s, %0.4s, %1.s[0]" : "+w"(a) : "w"(s));
  return a;
}

static void copy(uint8_t* d, const uint8_t* s) {
  __asm__("ld1 {v16.16b, v17.16b}, [%1]\n\trev64 v16.16b, v16.16b\n\text v17.16b, v17.16b, v17.16b, #8\n\t"
          "stp q16, q17, [%0]"
          : : "r"(d), "r"(s) : "v16", "v17", "memory");
}

static long constants(long x) {
  long r;
  __asm__("add %0, %1, %2\n\tand %0, %0, %3\n\tcmp %0, %x4\n\tcsel %0, %0, %x4, ne" : "=&r"(r) : "r"(x), "I"(4095), "L"(0xfff0), "rZ"(0L) : "cc");
  return r;
}

static long address(int k) {
  static const int t[] = {11, 22, 33};
  long r;
  __asm__("adr %0, 1f\n\tldr %w0, [%0, %w1, sxtw #2]\n\tb 2f\n1:\t.word 5, 6, 7\n2:" : "=&r"(r) : "r"(k));
  int m;
  __asm__("ldr %w0, %1" : "=r"(m) : "m"(t[k]));
  return r * 100 + m;
}

// eight bytes and no more, a call by an instruction
static void twice(h4* p) { asm("add %0.4h, %0.4h, %0.4h" : "+w"(*p)); }
static int hits;
static __attribute__((noinline)) void hit(void) { hits++; }
static __attribute__((noinline)) void branch(void) {
  register void (*f)(void) asm("x19") = hit;
  asm volatile("blr %0" : : "r"(f) : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
               "x14", "x15", "x16", "x17", "x30", "memory");
}

int main(void) {
  uint64_t hi;
  I(add128(~0ull, 5, &hi));
  I(hi);
  I(rev_bits(0x80000001u) == 0x80000001u);
  I(rev_bits(6) >> 28);
  static const int a[] = {1, 20, 300, 4000};
  I(sum(a, 4));
  NL;
  unsigned m = 40;
  I(swap_add(&m, 2));
  I(m);
  I(fused(3, 4, 5));
  I(root(81));
  NL;
  v4 x = {1, 2, 3, 4}, y = {5, 6, 7, 8};
  I(across(x, y));
  v16 b, r = {15, 14, 13, 12, 200, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  for (int i = 0; i < 16; i++)
    b[i] = (uint8_t)(i * 3 + 1);
  r = shuffle(b, r);
  for (int i = 0; i < 16; i++)
    I(r[i]);
  NL;
  v4 w = widen((h4){1, 2, 3, 0xffff});
  I(w[0]);
  I(w[3]);
  f4 f = scale((f4){1, 2, 3, 4}, 2.5f);
  I(f[0] * 10);
  I(f[3] * 10);
  uint8_t s[32], d[32];
  for (int i = 0; i < 32; i++)
    s[i] = (uint8_t)i;
  copy(d, s);
  I(d[0]);
  I(d[15]);
  I(d[16]);
  I(d[31]);
  NL;
  I(constants(0x12345));
  I(address(0));
  I(address(2));
  NL;
  h4 pair[2] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  twice(pair);
  branch();
  branch();
  I(pair[0][3]);
  I(pair[1][0]);
  I(pair[1][3]);
  I(hits);
  NL;
  return 0;
}
