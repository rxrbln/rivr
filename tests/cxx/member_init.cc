// default member initializers and arguments: their names, base parts, static objects
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int n = 3, m = 4;
int f(int x = n) { return x; }
struct K {
  static const int c = 6;
  int v = c, w = m;
  int f(int z = c) { return z; }
  K() {}
  K(int m) {}
};
struct Ag {
  int v = m, t = f();
};
template <int M>
struct T {
  int v = M + n;
  int h(int z = M) { return z + v; }
};

// one member from another
struct P {
  int a = 1, b = a + 1;
  int g() { return b; }
  int c = g();
};
struct S {
  const S* me = this;
  int z = 7;
};
struct O {
  P p;
  int e = 3;
};

// a base class whose tail padding is used
struct B {
  long x = 5;
  int a = 6;
};
struct D : B {
  int d = 8;
};
struct R {
  R() { putstr("R "); }
  ~R() { putstr("~R "); }
  long l = 3;
  int q = 4;
};
struct DR : R {
  int d = 8;
};

// of static storage: constants before any code runs
struct Late {
  int seen();
  int v = seen();
};
extern D late;
int Late::seen() { return late.a + late.d; }
Late early;
D late;
static O go = {{}, 9};
D gd{};

void show(const P& p) { I(p.a), I(p.b), I(p.c); }
void show(const D& d) { I(d.x), I(d.a), I(d.d); }
template <class X>
const X& fixed() {
  static const X x{};
  return x;
}

int main() {
  int n = 50, m = 60, c = 70, M = 90;
  K k, k1(1);
  Ag a{}, b;
  T<2> t, t2{};
  I(f()), I(k.v), I(k.w), I(k.f()), I(k1.w), I(a.v), I(a.t), I(b.v), I(t.h()), I(t2.v);
  auto l = [=] { return f() * 1000 + n + m; };
  I(l()), I(c + M);
  putstr("\n");
  P p{}, w[2]{};
  static P s{}, s2;
  P* h = new P{};
  O o{{}, 5};
  S me{}, me2;
  show(p), show(w[1]), show(s), show(s2), show(*h), show(o.p), show(go.p), show(fixed<P>());
  I(o.e), I(go.e), I(me.me == &me), I(me2.me == &me2), I(me.z);
  delete h;
  putstr("\n");
  D d{}, d2 = {{}, 4}, d3{{1}, 2};
  static D d4{};
  show(d), show(d2), show(d3), show(d4), show(gd), show(fixed<D>()), I(early.v);
  putstr("\n");
  DR r{}, r2{{}, 5};
  I(r.l), I(r.q), I(r.d), I(r2.d);
  static const int e[2]{1, 2};
  I(e[1]);
  putstr("\n");
}
