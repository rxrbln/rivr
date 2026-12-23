// bit-fields: signs, promotions, layout
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
struct __attribute__((packed)) P {
  char c;
  long long b : 32;
  unsigned long long u : 32;
  long long w : 40;
};
struct U {
  unsigned long long b : 32;
  long long s : 32;
  unsigned long long w : 33;
};
struct L {
  char a;
  int b : 4 __attribute__((aligned(1)));
  int c : 4 __attribute__((aligned(1)));
  char d;
};
#pragma pack(1)
struct K {
  int a : 3;
  int b : 30;
  char c;
};
#pragma pack()
struct Z {
  unsigned long long : 0;
  int m;
};
struct Y {
  unsigned a : 24;
  long long b : 57;
};
#if defined(__i386__) && defined(_WIN32)
_Static_assert(sizeof(struct Y) == 16 && sizeof(long double) == 8, "Windows layout");
#elif defined(__i386__)
_Static_assert(sizeof(struct Y) == 12 && sizeof(long double) == 12, "i386 layout");
#elif defined(__aarch64__) || defined(__arm__)
_Static_assert(sizeof(struct Z) == 8 && _Alignof(struct Z) == 8, "AAPCS layout");
#elif defined(__x86_64__)
_Static_assert(sizeof(struct Y) == 16 && sizeof(struct Z) == 4, "x86-64 layout");
#endif
int f(int n) {
  struct U s = {n, -n, n + 1};
  return s.b == n && s.s == -n && s.w == n + 1;
}
// the right side of an update is a bit-field, too
struct Q { unsigned a : 3, b : 7, c : 9; int d : 5; _Bool e : 1, g : 1; };
__attribute__((noinline)) void update(struct Q* p, const struct Q* q) {
  p->a += q->b, p->b |= q->c, p->c ^= q->b, p->d -= q->d, p->e |= q->g;
}
int main(void) {
  static struct P p;
  p.b = -7, p.u = -7, p.w = -7;
  I(p.b < 0), I(p.b), I(p.u), I(p.w), I(sizeof p), NL;
  struct U s = {0xffffffff, -1, 0x1ffffffff};
  I(s.b + 1), I(s.b << 4), I(s.s >> 1), I(f(5)), NL;
  I(sizeof(struct L)), I(sizeof(struct K)), NL;
  struct Q x = {1, 2, 3, 4, 0, 0}, y = {6, 65, 300, -7, 0, 1};
  update(&x, &y);
  I(x.a), I(x.b), I(x.c), I(x.d), I(x.e), I(x.g), NL;
}
