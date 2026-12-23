// multiple and virtual inheritance: order, virtual calls while constructing, covariance
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

#define P(s, n) putstr(s), I(n), putstr(" ")
struct L {
  int n;
  L(int i) : n(i) { P("+", n); }
  ~L() { P("-", n); }
};
struct V {
  int v;
  V(int x = 1) : v(x) { P("V", x); }
  V(const V& o) : v(o.v) { P("Vc", v); }
  V& operator=(const V& o) {
    v = o.v;
    P("V=", v);
    return *this;
  }
  virtual ~V() { P("~V", v); }
  virtual int id() { return 1; }
  virtual V* self() { return this; }
};
struct W {
  int w = 9;
  virtual ~W() { P("~W", wid()); }
  virtual int wid() { return w; }
};
struct A : virtual V {
  int a;
  L la;
  A(int x) : V(x), a(x), la(20) { P("A", id()); }
  ~A() { P("~A", id()); }
  int id() override { return 2; }
  A* self() override { return this; }
};
struct B : virtual V, virtual W {
  int b;
  B() : V(7), b(3) { P("B", id()); }
  ~B() { P("~B", id()); }
  int id() override { return 3; }
  int wid() override { return b + w; }
};
struct D : A, B {
  int d;
  L ld;
  D() : V(42), A(5), d(8), ld(30) { P("D", id()); }
  D(int x) : D() { d = x; }
  ~D() { P("~D", id()); }
  int id() override { return 4; }
  D* self() override { return this; }
  int wid() override { return d; }
};
struct F : virtual D {
  int id() override { return 5 + d; }
  F* self() override { return this; }
};
struct I0 {
  virtual int m() = 0;
};
struct I1 : virtual I0 {};
struct I2 : virtual I0 {
  int m() override { return 77; }
};
struct I3 : I1, I2 {};
struct G {
  int g = 4;
};
struct G1 : virtual G {
  int g1 = 1;
};
struct G2 : virtual G {
  int g2 = 2;
};
struct G3 : G1, G2 {
  int g3 = 3;
};
// secondary tables
struct M1 {
  int p = 1;
  virtual int f() { return p; }
  virtual ~M1() {}
};
struct M2 {
  int q = 2;
  virtual int g(int x) { return q + x; }
  virtual M2* me() { return this; }
  virtual ~M2() { P("~M2:", q); }
};
struct M3 : M1, M2 {
  int r = 3;
  int g(int x) override { return r * x; }
  M3* me() override { return this; }
  ~M3() { P("~M3:", r); }
};
// a virtual primary base that is elsewhere in the whole object
struct N {
  virtual int f() { return 1; }
  virtual int g() { return 2; }
};
struct N1 : virtual N {
  int n = 20;
  int f() override { return n; }
};
struct N2 : virtual N, virtual N1 {
  int n2 = 30;
  int f() override { return n2; }
  int g() override { return n2 + 1; }
};

int main() {
  {
    A a(4);
    V* p = &a;
    P("| ", p->id()), I(p->self()->v);
  }
  NL;
  {
    D d;
    V* p = &d;
    W* w = &d;
    B* b = &d;
    A* a = &d;
    P("| ", p->id()), I(w->wid()), I(b->id()), I(a->id()), I(b->v), I(a->v), I(a->self() == a), I(p->self() == p);
  }
  NL;
  W* w = new D(6);
  delete w;
  NL;
  {
    D e, f(e);
    f = e;
    V& v = f;
    I(v.id());
  }
  NL;
  {
    F f;
    V* v = &f;
    P("| ", v->id()), I(v->self() == v), I(((A&)f).self()->self() == (A*)&f);
  }
  NL;
  I3 i;
  I0* i0 = &i;
  I1* i1 = &i;
  I(i0->m()), I(i1->m()), NL;
  G3 g, h;
  ((G1&)g).g = 11;
  h = g;
  h.g++;
  G1 s = g;
  I(((G2&)g).g), I(h.g), I(s.g), I(g.G::g), I(g.g1 + g.g2 + g.g3), NL;
  D* null = nullptr;
  V* nv = null;
  W* nw = static_cast<W*>(null);
  I(!nv), I(!nw), NL;
  M2* m = new M3;
  I(m->g(5)), I(m->me() == m), I(static_cast<M3*>(m)->f()), I(((M3*)m)->r), putstr(" ");
  delete m;
  NL;
  N2 n;
  N1* n1 = &n;
  N* n0 = n1;
  I(n1->f()), I(n1->g()), I(n0->f()), I(n0->g()), NL;
}
