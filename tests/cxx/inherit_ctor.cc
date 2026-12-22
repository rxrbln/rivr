// inherited constructors, value-initialization, {} calls the default constructor
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#include <initializer_list>
#include <new>

struct S {
  int v;
  S(int x) : v(x) {}
  S(const S& o) : v(o.v + 10) {}
  S(S&& o) : v(o.v + 1) {}
  ~S() { putstr("~"); }
};
struct Vb {
  int q = 5;
  virtual int id() { return 1; }
};
struct A {
  int a;
  A(int x, int y = 4) : a(x + y) {}
  A(S s, const S& t, int* p = nullptr) : a(s.v + t.v + (p ? *p : 0)) {}
  template <class T>
  A(T* p, T k) : a(*p * k) {}
  virtual int id() { return 2; }
};
struct M {
  int m = 3;
  M() {}
};
struct B : M, A {
  using A::A;
  int d = 7;
  M z;
  int* self = &d;
  int id() override { return 30 + d; }
  B(char c) : A(c) { d = c; }
};
struct C : B {
  using B::B;
  int e = d + 1;
  int id() override { return 40 + e; }
};
struct D : virtual A, Vb {
  using A::A;
  int f = 9;
  int id() override { return 50 + f; }
};
template <class T>
struct Tm {
  T t;
  Tm(T x) : t(x) {}
};
struct Tn : Tm<int> {
  using Tm<int>::Tm;
  int k = 6;
};
struct De {
  De(int) : k(1) {}
  De() : k(2) {}
  int k;
};
struct Dd : De {
  using De::De;
  int j = 1;
};

struct T {
  int a, b;
  T() = default;
};
struct V {
  T t;
  V() : t() {}
};
struct X {
  int k;
  X() {}
};
struct Y {
  int j;
  X x;
  Y() = default;
};
struct Dm {
  int p;
  int q = 3;
  Dm() = default;
};
struct IL {
  int n;
  IL() : n(1) {}
  IL(std::initializer_list<int> l) : n(20 + (int)l.size()) {}
};
struct Has {
  IL in{};
  IL two{4, 5};
  IL one;
  Has() : one{} {}
};

template <class U>
[[gnu::noinline]] U* fill() {
  alignas(16) static unsigned char p[64];
  for (auto& c : p)
    c = 0xff;
  return (U*)p;
}

int main() {
  B b(1), b2(1, 2);
  A& r = b;
  I(b.a), I(b.d), I(b.z.m), I(b.self == &b.d), I(r.id()), I(b2.a);
  C c(5);
  A* p = &c;
  I(c.a), I(c.e), I(p->id());
  S one(1);
  C c2(one, S(2));
  I(c2.a);
  int k = 6;
  C c3(&k, 2), c4('a');
  I(c3.a), I(c3.e), I(c4.a), I(c4.d);
  D d(3);
  D* q = new D(4, 4);
  A* o = q;
  I(d.a), I(d.f), I(o->id()), I(q->a);
  Tn n(4);
  Dd e, f(1);
  I(n.t), I(n.k), I(e.k), I(e.j), I(f.k), I(f.j);
  putstr("\n");

  auto* v = new (fill<V>()) V;
  I(v->t.a);
  auto* y = new (fill<Y>()) Y();
  I(y->j);
  auto* dm = new (fill<Dm>()) Dm();
  I(dm->p), I(dm->q);
  T t{}, u = T();
  T x[2]{};
  I(t.b), I(u.a), I(x[1].b);
  Has h;
  IL l{}, l2 = {}, l3{{}};
  I(h.in.n), I(h.two.n), I(h.one.n), I(l.n), I(l2.n), I(l3.n);
  putstr("\n");
}
