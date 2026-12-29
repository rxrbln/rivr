// only: rv64 rv32
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* RISC-V instructions in inline assembly: arithmetic, memory, atomics, floating point, CSRs, constants */
#include <stdint.h>
#include "rt.h"

typedef unsigned long word;
#ifdef __LP64__
#define SX "sd"
#define LX "ld"
#else
#define SX "sw"
#define LX "lw"
#endif

static word mix(word a, word b) {
  word r, t;
  asm("add %0, %2, %3\n\tslli %1, %2, 3\n\txor %0, %0, %1\n\tmul %0, %0, %3\n\tsrl %1, %0, 5\n\tsub %0, %0, %1" : "=&r"(r), "=&r"(t) : "r"(a), "r"(b));
  return r;
}

static int copy(char* d, const char* s) {
  int n;
  char c;
  asm volatile("li %0, 0\n1:\tlbu %1, 0(%3)\n\tsb %1, (%2)\n\taddi %2, %2, 1\n\taddi %3, %3, 1\n\taddi %0, %0, 1\n\tbnez %1, 1b"
               : "=&r"(n), "=&r"(c), "+r"(d), "+r"(s) : : "memory");
  return n;
}

static uint32_t add_atomic(uint32_t* p, uint32_t v) {
  uint32_t old, failed;
  asm volatile("1: lr.w %0, (%2)\n bltz %0, 2f\n add %0, %0, %3\n sc.w.rl %1, %0, (%2)\n bnez %1, 1b\n2:" : "=&r"(old), "=&r"(failed) : "r"(p), "r"(v) : "memory");
  asm volatile("amoadd.w.aqrl %0, %z2, %1" : "=r"(old), "+A"(*p) : "rJ"(1) : "memory");
  asm volatile("amomaxu.w zero, %1, %0" : "+A"(*p) : "r"(7) : "memory");
  return old;
}

static word memory(word* p) {
  word v;
  asm(LX " %0, %1\n\taddi %0, %0, %2\n\t" SX " %0, %1" : "=&r"(v), "+m"(p[1]) : "I"(-5));
  return v;
}

#ifdef __riscv_flen
static double norm(double x, double y) {
  double r;
  asm("fmul.d %0, %1, %1\n\tfmadd.d %0, %2, %2, %0\n\tfsqrt.d %0, %0" : "=&f"(r) : "f"(x), "f"(y));
  return r;
}
static long nearest(double x, float y) {
  long r;
  double wide;
  asm("fcvt.d.s %1, %3\n\tfadd.d %1, %1, %2\n\tfcvt.w.d %0, %1, rtz" : "=r"(r), "=&f"(wide) : "f"(x), "f"(y));
  return r;
}
static word flags(double x, double y) {
  word f;
  double q;
  asm volatile("fsflags zero\n\tfdiv.d %1, %2, %3\n\tfrflags %0" : "=r"(f), "=f"(q) : "f"(x), "f"(y));
  return f;
}
#endif

// formats instead of names: add, addi, lw, sw, bne, lui, jal
static word formats(word a, word b, int32_t* m) {
  word r, t;
  asm volatile(".insn r 0x33, 0, 0, %0, %3, %4\n\t.insn i OP_IMM, 0, %0, %0, -5\n\t"
               ".insn s STORE, 2, %0, 4(%5)\n\t.insn i 0x03, 2, %1, 4(%5)\n\t"
               ".insn b 0x63, 1, %1, %0, 1f\n\t.insn u LUI, %0, 0x12\n\t.insn j JAL, zero, 2f\n"
               "1:\tli %0, 0\n2:\t.insn 4, 0x0100000f\n\t.insn 0x00000013"
               : "=&r"(r), "=&r"(t), "+m"(m[1]) : "r"(a), "r"(b), "r"(m));
  return r + t;
}

int main(void) {
  register word fixed asm("x15") = 12;
  char buf[16];
  uint32_t count = 40;
  word w[2] = {1, 105}, c;
  asm("sltiu %0, %1, 13\n\tneg %0, %0\n\tnot %0, %0" : "=r"(c) : "r"(fixed));
  U(mix(1000, 77)), U(c), NL;
  I(copy(buf, "riscv")), putstr(buf), NL;
  U(add_atomic(&count, 2)), U(count), NL;
  U(memory(w)), U(w[1]), NL;
  asm("li %0, 0x7ffff800\n\tseqz a5, %0\n\tadd %0, %0, a5" : "=r"(c) : : "x15");
  U(c), NL;
  word k[4];
  asm("jal %0, 1f\n\t.word 7, %c4 * 4 + 1, 9 - 2 - 3, -(%c4 - 27) | 1 << 4 + 2, ~8 / 3\n"
      "1:\tlw %1, 8(%0)\n\tlw %2, 12(%0)\n\tlw %3, 16(%0)\n\tlw %0, 4(%0)"
      : "=&r"(k[0]), "=&r"(k[1]), "=&r"(k[2]), "=&r"(k[3]) : "i"(sizeof w[0] * 0 + 25));
  I((int)k[0]), I((int)k[1]), I((int)k[2]), I((int)k[3]), NL;
#ifdef __LP64__
  asm("li %0, 0x123456789abcdef0" : "=r"(c));
  I(c == 0x123456789abcdef0);
  asm("li %0, -0x7000000000000001\n\tsext.w %0, %0" : "=r"(c));
  I(c == -1ul), NL;
#else
  I(1), I(1), NL;
#endif
  int32_t two[2] = {1, 2};
  U(formats(30, 12, two)), I(two[0]), I(two[1]), NL;
#ifdef __riscv_flen
  I((int)norm(3, 4)), I(nearest(-2.75, 1.5f)), U(flags(1, 4)), U(flags(1, 0)), NL;
  I(__builtin_elementwise_sqrt(6.25) == 2.5 && __builtin_elementwise_sqrt(2.25f) == 1.5f), NL;
#else
  I(5), I(-1), U(0), U(8), NL, I(1), NL;
#endif
  return 0;
}
