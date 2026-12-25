// the parts of an initializer are made in their order, also temporaries that
// reference and list members keep; new T[] of a list for all elements
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: obj
#include "tests/c/rt.h"
#include <initializer_list>
#define P(s, n) putstr(s), I(n), putstr(" ")
struct T {
  int v;
  T(int x) : v(x) { P("C", v); }
  T(const T& o) : v(o.v + 100) { P("K", v); }
  ~T() { P("D", v); }
};
struct In {
  T m;
  int n;
};
struct R {
  int a;
  const T& r;
  T&& s;
  const int& n;
  int b;
};
struct L {
  T a;
  std::initializer_list<T> l;
  T b;
};
int g(int x) {
  P("g", x);
  return x;
}
int main() {
  {
    R r{g(1), T(2), In{3, 7}.m, In{4, 8}.n, g(5)};
    P("|", r.r.v + r.s.v + r.n);
  }
  putstr("\n");
  {
    R r[2] = {{g(1), 2, 3, 4, g(5)}, {g(6), 7, 8, 9, g(10)}};
    P("|", r[1].r.v + r[0].s.v);
  }
  putstr("\n");
  {
    L l{1, {2, 3}, 4};
    P("|", (int)l.l.size() + l.l.begin()[1].v);
  }
  putstr("\n");
  {
    static R r{g(1), T(2), T(3), g(4), g(5)};
    P("|", r.r.v + r.s.v + r.n);
  }
  putstr("\n");
  T* p = new T[2]{T(3), 4};
  P("|", p[1].v);
  delete[] p;
  p = new T[]{1, 2, 3};
  P("|", p[2].v);
  delete[] p;
  auto q = new T[2][2]{{1, 2}, {3, 4}};
  P("|", q[1][0].v);
  delete[] q;
  putstr("\n");
}
