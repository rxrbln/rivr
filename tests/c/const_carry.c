// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* constants of one bit, all but one, half words: alone and between the halves of a 64-bit sum, whose carry they keep */
#include "tests/c/rt.h"
typedef unsigned u;
typedef unsigned long long ull;
#define ALL                                                                                                                \
  C(80000000)                                                                                                              \
  C(40000000) C(100000) C(200000) C(7fffffff) C(bfffffff) C(ffefffff) C(3ff00000) C(7ff00001) C(12345678) C(ff80007f) \
      C(ff800080) C(ffff0000) C(0)
#define C(v)                                                           \
  __attribute__((noinline)) u c##v(void) { return 0x##v; }             \
  __attribute__((noinline)) ull a##v(ull x) { return x + 0x##v##00000000ull + 0x##v; } \
  __attribute__((noinline)) ull s##v(ull x) { return x - (0x##v##00000000ull | 0x##v); }
ALL
#undef C

static ull hex(const char* s) {
  ull v = 0;
  for (; *s; s++)
    v = v * 16 + (u)(*s <= '9' ? *s - '0' : *s - 'a' + 10);
  return v;
}
static volatile u his[] = {0, 1, 0x7fffffff, 0x80000000, 0xffffffff}, los[] = {0, 1, 0x7fffffff, 0x80000000, 0xffffffff};
static ull halves(u hi, u lo) { return (ull)hi << 32 | lo; }

int main(void) {
  int bad = 0;
#define C(v)                                                      \
  {                                                               \
    u k = (u)hex(#v);                                             \
    bad += c##v() != k;                                           \
    for (int i = 0; i < 25; i++) {                                \
      u h = his[i / 5], l = los[i % 5];                           \
      bad += a##v(halves(h, l)) != halves(h + k + (l + k < k), l + k); \
      bad += s##v(halves(h, l)) != halves(h - k - (l < k), l - k);     \
    }                                                             \
  }
  ALL
  I(bad);
  NL;
  return 0;
}
