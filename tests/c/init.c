// initializers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
struct F {
  int n;
  short a[];
};
struct F f = {3, {1, 2, 3}};
int after = 99;
static struct F s2 = {2, .a = {[1] = 5}};
struct T0 {
  int a, b;
};
struct T1 {
  struct T0 s;
  int z;
};
struct T2 {
  struct T0 v[2];
  int q;
};
struct B {
  unsigned a : 3, b : 7;
  int c;
};
int a[5];
int x;
__UINTPTR_TYPE__ past = (__UINTPTR_TYPE__)&x + 1;
long dist = &a[3] - &a[1];
_Bool some = &x;
char par[] = ("abc");
__typeof__(L'x') w4[] = L"ab";
unsigned short w2[8] = {u"a\U0001F600"};
struct {
  char s[4];
  unsigned w[3];
} st = {"xyz", U"\u20ac"};
struct T1 un = {.s.b = 4, 6};
struct T2 de = {.v[0].a = 1, 2, 3, 4, 5};
__attribute__((noinline)) struct B bits(int n) {
  struct B b = {n, n + 1, n + 2};
  return b;
}
struct T0 get(void) { return (struct T0){7, 8}; }
int main(void) {
  I(f.n), I(f.a[0]), I(f.a[1]), I(f.a[2]), I(after), I(sizeof f), I(s2.a[0]), I(s2.a[1]), NL;
  struct T0 s0 = {7, 8};
  struct T1 t = {.s = s0, .s.a = 5}, u = {.s = get(), .s.b = 1, 2}, v = {.s.a = 5, .s = s0};
  I(t.s.a), I(t.z), I(u.s.b), I(u.z), I(v.s.a), I(v.s.b), NL;
  I(past - (__UINTPTR_TYPE__)&x), I(dist), I(some), I(sizeof par), putstr(par), NL;
  I(sizeof w4 / sizeof *w4), I(w4[1]), I(w2[0]), I(w2[1]), I(w2[2]), I(w2[3]), I(sizeof u"\U0001F600"), NL;
  putstr(st.s), I(st.w[0]), I(st.w[1]), I(un.s.a), I(un.s.b), I(un.z), NL;
  I(de.v[0].a), I(de.v[0].b), I(de.v[1].a), I(de.v[1].b), I(de.q), NL;
  struct B b = bits(5);
  I(b.a), I(b.b), I(b.c), I('ab'), I(L'\u20ac'), NL;
  I((sizeof(int[]){1, 2, 3})), I((sizeof(struct T0){1, 2}.a)), NL;
  int* p = &x;
  I(0 == p), I(p == 0), I((void*)0 != p), NL;
  static struct {
    int n;
    union {
      struct T0 pairs[];
      short halves[];
    };
  } tail = {4};
  I((sizeof tail)), I((char*)tail.halves - (char*)&tail), I(tail.n), NL;
}
