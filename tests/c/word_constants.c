// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// 32-bit operations take any 32-bit constant as an immediate.
// codegen: x86-64 - equal !cmp cmpi
// codegen: x86-64 - above !cmp cmpi
// codegen: x86-64 - mixed !cmp cmpi
// codegen: x86-64 - hash !movi|imul
#include "rt.h"

#define FN __attribute__((noinline))
FN int equal(unsigned x) { return x == 0xfffffff0u ? 3 : 8; }
FN int above(unsigned x) { return x > 0xfffffff0u ? 3 : 8; }
FN int atMost(unsigned x) { return x <= 0x80000001u ? 3 : 8; }
FN int less(unsigned x) { return x < 0xfffffffeu; }
FN int mixed(unsigned x) { return (x ^ x >> 1) == 0x80000001u ? 3 : 8; }
FN int mixedAbove(unsigned x) { return (x ^ x >> 1) > 0x80000001u ? 3 : 8; }
FN int allOnes(const unsigned* p) { return *p == 0xffffffffu; }
FN int loaded(const unsigned* p) { return 0xf0000000u < *p; }
FN int wide(unsigned long long x) { return x == 0xfffffff0u ? 3 : 8; }
FN int wideAbove(unsigned long long x) { return x > 0xfffffff0u ? 3 : 8; }
FN int wideSigned(long long x) { return x > 0xfffffff0ll ? 3 : 8; }
FN int byte(const signed char* p) { return (unsigned)*p > 0xfffffff0u; }
FN int byteEqual(const signed char* p) { return (unsigned)*p == 0xfffffff0u; }
FN int zero(unsigned x, unsigned y) { return (x & y) == 0 ? 3 : 8; }
FN unsigned hash(unsigned x) { return x * 0x9e3779b1u; }
FN unsigned long long hashWide(unsigned x) { return x * 0x9e3779b1ull; }
FN unsigned long long hashExt(unsigned x) { return (unsigned)(x * 0x9e3779b1u); }
FN unsigned hashHigh(unsigned x) { return x * 0x9e3779b1u >> 20; }

int main() {
  static const unsigned v[] = {0, 1, 0x7fffffff, 0x80000000, 0x80000001, 0x80000002, 0xf0000000, 0xffffffef, 0xfffffff0, 0xfffffff1, 0xfffffffe, 0xffffffff};
  for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
    unsigned x = v[i];
    signed char c = (signed char)x;
    // x ^ x >> 1 is the Gray code: its inverse gives every value
    unsigned g = x;
    for (unsigned s = 16; s; s >>= 1)
      g ^= g >> s;
    I(equal(x) + above(x) + atMost(x) + less(x));
    I(mixed(g) * 10 + mixedAbove(g));
    I(allOnes(&x) * 2 + loaded(&x));
    I(wide(x) * 100 + wideAbove(x) * 10 + wideSigned(x));
    unsigned long long w = 0xffffffff00000000ull | x;
    I(wide(w) * 100 + wideAbove(w) * 10 + wideSigned((long long)w));
    I(byte(&c) * 2 + byteEqual(&c));
    I(zero(x, 0xfffffff0u));
    U(hash(x));
    U(hashWide(x));
    U(hashExt(x));
    U(hashHigh(x));
    NL;
  }
  return 0;
}
