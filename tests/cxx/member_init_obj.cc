// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: default member initializers that use the object, next to given values
#include "tests/c/rt.h"

struct Refs {
  int v = 5;
  const int &r = v;
};
static Refs kept{6};

struct A {
  int a = 1;
  int b = a + 1;
  int c = 5;
  int twice() const { return a * 2; }
  int d = twice() + c;
};
struct B {
  int k;
  A a;
  int s = k + a.d;
};
struct M {
  int v;
  M(int v) : v(v) {}
  ~M() {}
};
struct C {
  int a;
  M m = a + 1;
  int b = m.v * 2;
};
struct Guard {
  int& r;
  bool on;
  int mark = on ? r++ : 0;
  ~Guard() { I(mark), I(on); }
};
struct Bits {
  int a, b = this->a, c : 4 = b + 1, d : 4 = 2;
};
struct Self {
  int v;
  Self* me = this;
};
int f(A x) { return x.d; }
int own(const Self& s) { return s.me == &s; }

A g{7}, h{.b = 9};
Self self{3};

int main() {
  A x{2}, y{.a = 3, .c = 1}, z{}, arr[2] = {{1}, {2}};
  I(x.b), I(x.d), I(y.b), I(y.d), I(z.d), I(arr[0].d), I(arr[1].d), NL;
  B b{4}, b2{1, {2}}, b3{1, 5};
  I(b.s), I(b2.s), I(b3.s), NL;
  C c{1}, c2{1, 7};
  I(c.b), I(c2.b), NL;
  int n = 3;
  {
    Guard g1{n, true}, g2{n, false};
  }
  I(n), NL;
  Bits q{3}, r{.a = 1, .d = 5};
  I(q.b), I(q.c), I(q.d), I(r.c), I(r.d), NL;
  static A s{4};
  I(f({5})), I(A{8}.d), I(g.d), I(h.d), I(s.d), NL;
  Self t{1}, u[2]{{1}, {2}};
  I(own(t)), I(own(u[1])), I(own(self)), I(own({5})), NL;
  // a temporary is the object it initializes or the reference binds to
  Refs k{}, o{7}, p;
  I(k.r), I(o.r), I(p.r), I(kept.r), I(&k.r == &k.v), I(&kept.r == &kept.v), NL;
  auto v = Self{4};
  Self w = Self{4};
  I(own(v)), I(own(w)), I(own(Self{5})), I(own(Self{})), NL;
}
