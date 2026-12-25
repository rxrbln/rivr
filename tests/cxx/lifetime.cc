// temporaries that live as long as the range, list, reference or declaration they initialize
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: obj
#include "tests/c/rt.h"
#include <initializer_list>
#define P(s, n) putstr(s), I(n), putstr(" ")
struct C {
  int v;
  C(int x) : v(x) { P("C", v); }
  C(const C& o) : v(o.v + 100) { P("K", v); }
  ~C() { P("D", v); }
  int g() const { return v; }
};
struct D {
  int v;
  D(int x) : v(x) { P("C", v); }
  D(const D& o) : v(o.v + 100) { P("K", v); }
  D g() { return D(*this); }
  ~D() { P("D", v); }
};
struct R {
  C c{9};
  int a[3]{1, 2, 3};
  const int* begin() const { return a; }
  const int* end() const { return a + 3; }
};
R mr() { return R(); }
C mk(int x) { return C(x); }
struct RefH {
  const C& r;
  int k;
};
struct RefV {
  C&& r;
  int k;
};
int sum(std::initializer_list<C> l) {
  int s = 0;
  for (auto& x : l)
    s += x.v;
  return s;
}
struct Q {
  int v;
  Q(int x) : v(x) { P("q", x); }
  int g() { return v; }
  ~Q() { P("~", v); }
};
int main() {
  for (int x : mr())
    P("", x);
  putstr("|1\n");
  for (auto& x : {C(1), C(2)})
    P("", x.v);
  putstr("|2\n");
  {
    C a(5);
    P("", sum({a, C(6)}));
  }
  putstr("|3\n");
  {
    const int& r = mk(4).v;
    P("r", r);
  }
  putstr("|4\n");
  {
    RefH h{mk(7), 3};
    P("h", h.r.v + h.k);
  }
  putstr("|5\n");
  {
    RefV h{mk(8), 3};
    P("h", h.r.v + h.k);
  }
  putstr("|6\n");
  {
    int b[2] = {Q(3).g(), Q(4).g()};
    P("b", b[0] + b[1]);
  }
  putstr("|7\n");
  {
    D b[2] = {D(3).g(), D(4).g()};
    P("b", b[0].v + b[1].v);
  }
  putstr("|8\n");
  {
    std::initializer_list<C> l = {1, 2};
    P("l", (int)l.size());
  }
  putstr("|9\n");
  {
    auto&& r = mk(3);
    P("", r.v);
  }
  putstr("|10\n");
  {
    const C& r = (const C&)mk(3);
    P("", r.v);
  }
  putstr("|11\n");
}
