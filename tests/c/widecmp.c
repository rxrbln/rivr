// modes: soft obj
// compares of two-word integers: the six relations, signed and unsigned, with
// constants and zero or sign extended halves, as branches, selects and values
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: i386 - lt sbb !and !or bytes<=28
// codegen: i386 - gt0 sbbi !setcc !and bytes<=40
// codegen: i386 - ugt32 sbb|sbbi !setcc !and bytes<=40
// codegen: i386 - three sbb !and !or bytes<=56
// codegen: i386 - both sbb !setcc !and
// codegen: i386 - ugt0 or !sbb|sbbi !setcc !and bytes<=32
// codegen: x86-64 - pairLt sbb !and !or
// codegen: arm - ult sbcs
// codegen: ppc - ult subfe
// codegen: m68k - ult subx
// codegen: sparc - ult subxcc
// codegen: hppa - ult subb
// codegen: sh4 - ult subc
// codegen: rv32 - ugt0 or !sltu !sltiu
// codegen: rv32 - ugt32 !and !sltiu
#include "rt.h"
#define NI __attribute__((noinline))
#define countof(a) (sizeof(a) / sizeof((a)[0]))
typedef long long i64;
typedef unsigned long long u64;

NI int lt(i64 a, i64 b) { return a < b; }
NI int le(i64 a, i64 b) { return a <= b; }
NI int gt(i64 a, i64 b) { return a > b; }
NI int ge(i64 a, i64 b) { return a >= b; }
NI int ult(u64 a, u64 b) { return a < b; }
NI int ule(u64 a, u64 b) { return a <= b; }
NI int ugt(u64 a, u64 b) { return a > b; }
NI int uge(u64 a, u64 b) { return a >= b; }
NI int eq(i64 a, i64 b) { return a == b; }
NI int ne(i64 a, i64 b) { return a != b; }

// constants in the low, the high and both halves
NI int gt0(i64 a) { return a > 0 ? 3 : 5; }
NI int le0(i64 a) { return a <= 0 ? 3 : 5; }
NI int ltk(i64 a) { return a < 100 ? 3 : 5; }
NI int gek(i64 a) { return a >= -100 ? 3 : 5; }
NI int ugtk(u64 a) { return a > 100 ? 3 : 5; }
NI int ultk(u64 a) { return a < 100 ? 3 : 5; }
NI int ltbig(i64 a) { return a < 0x500000003ll ? 3 : 5; }
NI int ulebig(u64 a) { return a <= 0x5ffffffffull ? 3 : 5; }
NI int ugtbig(u64 a) { return a > 0x5ffffffffull ? 3 : 5; }
NI int ugehi(u64 a) { return a >= 0x700000000ull ? 3 : 5; }
NI int lemin(i64 a) { return a <= -0x7fffffffffffffffll ? 3 : 5; }
NI int gemax(u64 a) { return a >= 0xfffffffffffffffeull ? 3 : 5; }
NI int ugt0(u64 a) { return a > 0 ? 3 : 5; }
NI int digits(u64 a) {
  int n = 0;
  while (a > 0)
    a /= 10, n++;
  return n;
}

// a zero or sign extended word against a pair
NI int ugt32(u64 a, unsigned b) { return a > b ? 3 : 5; }
NI int ult32(u64 a, unsigned b) { return a < b ? 3 : 5; }
NI int ule32(u64 a, unsigned b) { return a <= b ? 3 : 5; }
NI int lt32(i64 a, int b) { return a < b ? 3 : 5; }
NI int ge32(int a, i64 b) { return a >= b ? 3 : 5; }

// both orders of the same operands, selects, values in sums, a call between
NI int three(i64 a, i64 b) { return a < b ? -1 : a > b; }
NI i64 min(i64 a, i64 b) { return a < b ? a : b; }
NI u64 umax(u64 a, u64 b) { return a > b ? a : b; }
NI int count(i64 a, i64 b, u64 c, u64 d) { return (a < b) + (c <= d) + (a >= b) * 4 + (c > d) * 8; }
int calls;
NI void note(void) { calls++; }
NI int across(i64 a, i64 b) {
  int r = a <= b;
  note();
  if (a < b)
    note();
  return r + (b < a) * 2;
}
NI int both(u64 a, u64 b, u64 c) { return a < b && b <= c ? 3 : 5; }
// words that are no pair: x == 0 && y < z, and pairs written out
NI int zeroAnd(unsigned long x, unsigned long y, unsigned long z) { return x == 0 && y < z ? 3 : 5; }
NI int pairLt(long ah, unsigned long al, long bh, unsigned long bl) { return (ah < bh) | ((ah == bh) & (al < bl)); }
NI int pairLe(unsigned long ah, unsigned long al, unsigned long bh, unsigned long bl) { return (ah < bh) | ((ah == bh) & (al <= bl)); }

static const u64 v[] = {0, 1, 99, 100, 101, 0x7fffffffull, 0x80000000ull, 0xffffffffull, 0x100000000ull, 0x100000001ull,
                        0x500000002ull, 0x500000003ull, 0x5ffffffffull, 0x600000000ull, 0x700000000ull, 0x7fffffffffffffffull,
                        0x8000000000000000ull, 0x8000000000000001ull, 0xffffffff00000000ull, 0xffffffff7fffffffull,
                        0xffffffff80000000ull, 0xffffffffffffff9bull, 0xffffffffffffff9cull, 0xfffffffffffffffeull, 0xffffffffffffffffull};

int main(void) {
  u64 h = 0;
  for (unsigned i = 0; i < countof(v); i++) {
    u64 a = v[i];
    I(gt0(a) + le0(a) * 2 + ltk(a) * 4 + gek(a) * 8), I(ugtk(a) + ultk(a) * 2 + ltbig(a) * 4 + ulebig(a) * 8);
    I(ugtbig(a) + ugehi(a) * 2 + lemin(a) * 4 + gemax(a) * 8 + ugt0(a) * 16), I(digits(a));
    for (unsigned j = 0; j < countof(v); j++) {
      u64 b = v[j];
      unsigned r = lt(a, b) | le(a, b) << 1 | gt(a, b) << 2 | ge(a, b) << 3 | ult(a, b) << 4 | ule(a, b) << 5 | ugt(a, b) << 6 |
                   uge(a, b) << 7 | eq(a, b) << 8 | ne(a, b) << 9;
      r = r * 7 + ugt32(a, (unsigned)b) + ult32(a, (unsigned)b) * 2 + ule32(a, (unsigned)b) * 4 + lt32(a, (int)b) * 8 + ge32((int)a, b) * 16;
      r = r * 5 + three(a, b) + count(a, b, b, a) * 3 + across(a, b) * 64 + zeroAnd(a >> 32, (unsigned)a, (unsigned)b);
      h = (h ^ r) * 1099511628211ull + min(a, b) + umax(a, b);
      h += both(a, b, v[(i + j) % countof(v)]) + pairLt((int)(a >> 32), (unsigned)a, (int)(b >> 32), (unsigned)b) * 16;
      h += pairLe((unsigned)(a >> 32), (unsigned)a, (unsigned)(b >> 32), (unsigned)b) * 32;
    }
  }
  NL;
  U(h), I(calls), NL;
  return 0;
}
