// pointers to members: virtual functions, other base class parts, null ones
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct A {
  int x = 1, y = 2;
  virtual int f(int a) { return a + x; }
  int g(int a) const { return a * 10 + x; }
  int& r() { return x; }
};
struct B {
  int z = 3;
  virtual int h(int a) { return a + z; }
  int i(int a) { return a - z; }
};
struct C : A, B {
  int w = 4;
  int f(int a) override { return a + 100; }
  int h(int a) override { return a + 200 + w; }
  int own(int a) { return a + w; }
};
struct Vb : virtual A {};
typedef int (A::*PA)(int);
typedef int (B::*PB)(int);
typedef int (C::*PC)(int);
PA gp = &A::f;
PC gn, gcv = static_cast<PC>(&B::h);
int C::* gd;
int C::* gy = &A::y;
struct H {
  PA p;
  int A::* d;
  int k;
};
H gh, gh2 = {&A::f, &A::y, 7}, gh3[2] = {{0, 0, 1}};
template <class T, class R, class X> R ca(T& t, R (T::*m)(X), X x) { return (t.*m)(x); }
int pick(bool) { return 1; }
int pick(int C::*) { return 2; }
struct Op {
  int v;
  int operator->*(int k) { return v * k; }
};

int main() {
  A a;
  B b;
  C c;
  A* pa = &c;
  B* pb = &c;
  I(sizeof(PA) / sizeof(void*)), I(sizeof(int A::*) / sizeof(void*)), NL;
  I((a.*gp)(1)), putstr(" "), I((c.*gp)(1)), putstr(" "), I((pa->*gp)(1)), NL;
  PC r = &B::h;
  I((c.*r)(1)), r = &B::i, I((c.*r)(1)), r = &C::own, I((c.*r)(1)), r = &C::f, I((c.*r)(1)), NL;
  PB back = static_cast<PB>(gcv);
  I(back == &B::h), I((pb->*back)(5)), NL;
  I(gn == nullptr), I(gd == nullptr), I(!gd), I(!!gp), I(c.*gy), NL;
  int B::* nb = nullptr;
  int C::*n = &B::z, C::*nc = nb;
  c.*n = 9;
  I(c.z), I(nc == nullptr), I(static_cast<int B::*>(nc) == 0), NL;
  I(gh.p == 0), I(gh.d == 0), I(gh2.d == &A::y), I((a.*gh2.p)(4)), I(gh2.k), I(gh3[0].d == 0), I(gh3[1].d == 0), I(gh3[0].k), NL;
  H l{}, l2 = {&A::f};
  I(!l.d), I(!l.p), I(!l2.d), I(!l2.p), NL;
  int (A::*cg)(int) const = &A::g;
  int& (A::*rr)() = &A::r;
  (a.*rr)() = 5;
  I((a.*cg)(2)), I(ca(c, &C::own, 3)), I(ca(a, &A::f, 3)), I(pick(&A::x)), NL;
  PA t = c.w > 3 ? &A::f : nullptr;
  I(t ? 1 : 0), I(t == &A::f), I(t != gp), NL;
  Vb v;
  I((v.*gp)(6)), I(Op{6}->*7), NL;
}
