// a bit-field's store writes no other member (C11 3.14), updates in place
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - narrow st16 st8 !st32
// codegen: ppc - narrow sth stb !stw
// codegen: x86-64 - set or.mi !shli
// codegen: x86-64 - top add.mi !shli
#include "rt.h"
struct A {
  int a : 20;
  unsigned char b;
};
struct B {
  char a;
  unsigned b : 24;
  unsigned c : 5, d : 20, : 0, e : 9;
  char f;
};
struct __attribute__((packed)) C {
  char a;
  long long b : 37;
  char c;
  unsigned d : 13;
  int e : 11;
};
struct D {
  unsigned flags : 7, n : 9;
  signed char s;
  int t : 4;
  _Bool u : 1, v : 1;
};
union E {
  int a : 20;
  unsigned char b[4];
};
#pragma pack(2)
struct F {
  short a;
  unsigned long long b : 41;
  unsigned char c;
};
#pragma pack()

// the value stored changes the ordinary member after a wide read of its unit
int touch(unsigned char* p, int v) {
  ++*p;
  return v;
}
struct D* q;
int calls;
struct D* next(void) {
  calls++;
  return q;
}

void narrow(struct A* p, int v) { p->a = v; }
void set(struct D* p) { p->n |= 5; }
void top(struct { unsigned a : 24, b : 8; } * p) { p->b++; }

int main(void) {
  struct A a = {-5, 200};
  a.a = touch(&a.b, 77), I(a.a), I(a.b), a.a -= 100, I(a.a), I(a.b), NL;
  struct B b = {1, 0xabcdef, 7, 0xfffff, 300, 9};
  b.b += 0x123456, b.c--, b.d ^= 0x5a5a5, b.e <<= 1, b.f++;
  I(b.a), I(b.b), I(b.c), I(b.d), I(b.e), I(b.f), NL;
  volatile struct C c = {1, -3, 5, 8000, -1000};
  c.b *= 1ll << 30, c.d += 200, c.e -= 30, c.a++;
  I(c.a), I(c.b), I(c.c), I(c.d), I(c.e), I(sizeof c), NL;
  struct D d = {3, 500, -1, 7, 1, 0};
  q = &d;
  I(next()->flags |= 0x7c), I(next()->n += 20), I(next()->t++), I(next()->t--), I(next()->u ^= 1), I(next()->v |= 4), I(calls);
  I(d.flags), I(d.n), I(d.s), I(d.t), I(d.u), I(d.v), NL;
  d.flags &= ~5, d.n &= 0x155, d.t ^= -1, d.u |= d.n, d.v &= 2, d.n -= 400;
  I(d.flags), I(d.n), I(d.s), I(d.t), I(d.u), I(d.v), d.v++, d.flags += 1.5, I(d.v), I(d.flags), NL;
  union E e = {.b = {1, 2, 3, 0xf0}};
  e.a = 0;
  I(e.a), I(e.b[1]), NL;
  struct F f = {1, 0x1ffffffffff, 3};
  f.b -= 0x10000000000, f.a = 7;
  I(f.a), I(f.b), I(f.c), I(sizeof f), NL;
  return 0;
}
