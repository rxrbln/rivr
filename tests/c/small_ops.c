// masks around constants, a shift before a multiplication, the top bit's
// number, the carry of a wide sum
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - fields ops<=6
// codegen: arm64 - fields ops<=7
// codegen: x86-64 - hash !shl ops<=5
// codegen: x86-64 - round8 !shri ops<=4
// codegen: x86-64 - high32 bsr !xori !sub ops<=3
// codegen: x86-64 - high64 bsr !xori !sub ops<=3
// codegen: x86-64 - width32 bsr !xori ops<=4
// codegen: x86-64 - sum128 adc !cmp ops<=6
#include "rt.h"

typedef unsigned long long u64;
struct Bits {
  unsigned a : 3, b : 5, c : 8, d : 4, e : 12;
};
void fields(struct Bits *p) { p->a = 1; p->b = 2; p->c = 3; p->d = 4; }
unsigned masks(unsigned x) { return ((((x & 0xff0f) | 0x20) & 0xf0ff) | 0x100) ^ (((x | 6) & 5) | 8); }
unsigned hash(unsigned x) { return (x << 24) * 2654435761u; }
u64 hash64(u64 x) { return (x << 24) * 889523592379ull; }
int mulneg(int x) { return (int)((unsigned)x << 3) * -7; }
u64 round8(u64 x) { return (x >> 3) << 3; }
long long rounds(long long x) { return (long long)((u64)(x >> 5) << 5); }
int high32(unsigned x) { int zeros = __builtin_clz(x); return 31 - zeros; }
int high64(u64 x) { return 63 - __builtin_clzll(x); }
int width32(unsigned x) { return 32 - __builtin_clz(x); }
int low(unsigned x) { return x ? __builtin_ctz(x) : -1; }
int guarded(unsigned x) { return x ? 31 - __builtin_clz(x) : -5; }
u64 sum128(u64 a, u64 b, u64 c, u64 d, u64 *h) { u64 l = a + b; *h = c + d + (l < a); return l; }

int main(void) {
  struct Bits b = {7, 31, 255, 15, 0xabc};
  fields(&b);
  U(b.a); U(b.b); U(b.c); U(b.d); U(b.e); NL;
  U(masks(0x12345678)); U(masks(~0u)); U(hash(0x1234567)); U(hash64(0x123456789abull)); I(mulneg(-12345)); NL;
  U(round8(~0ull)); I(rounds(-33)); I(rounds(95)); NL;
  for (int i = 0; i < 32; i += 7) {
    I(high32(3u << i >> 1)); I(high64(5ull << i << i)); I(width32(1u << i)); I(low(0x90u << i)); I(guarded(i));
  }
  NL;
  u64 h, l = sum128(~0ull, 1, 2, 3, &h);
  U(l); U(h);
  l = sum128(5, 6, ~0ull, 3, &h);
  U(l); U(h); NL;
  return 0;
}
