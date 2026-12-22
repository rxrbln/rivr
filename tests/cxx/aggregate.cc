// class objects in arrays and aggregates: constructed in their places, omitted ones by
// their default constructors and member initializers, each destroyed once
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int alive, bad;
// knows its address: a copy of its bytes is noticed
struct S {
  S* me;
  int v;
  S(int a = 7) : me(this), v(a) { alive++; }
  S(const S& o) : me(this), v(o.v) { alive++; }
  ~S() {
    alive--;
    bad += me != this;
  }
};
struct A {
  int k;
  A(int x) : k(x) {}
  A() : k(9) {}
};
struct W {
  S s;
  int n;
};
struct U {
  int n;
  S s[2];
  int t[3];
};
struct AA {
  int a;
  A b, c[3];
  int d;
};
template <class T, int N>
struct Arr {
  T e[N];
};
struct M {
  int a = 3;
  S s;
  int b = 4;
  S t = S(5);
  int c[2] = {1, 2};
  W w = {S(8), 9};
  S x[3] = {S(6)};
};
struct E {
  ~E() { alive += 100; }
};
struct NC {
  int v;
  NC(int a) : v(a) {}
  NC(const NC&) = delete;
};
struct Conv {
  operator S() const { return S(70); }
};

W table[] = {{S(1), 1}, {S(2), 2}};
static A few[4] = {A(1)};
AA nested = {1, A(2), {A(3)}};
A none[2] = {};
M m0, m1 = {}, m2 = {1}, m3{1, S(2)};
int one{5};
constinit int constant = 4;
struct Op {
  const char* name;
  int (*f)(int);
} ops[] = {{"twice ", [](int x) { return 2 * x; }}, {"next ", [](int x) { return x + 1; }}};

NC make() { return 5; }
NC notCopied = make();
W ret() { return {S(3), 4}; }

void show(const M& m) {
  puti(m.a * 1000 + m.s.v * 100 + m.b * 10 + m.t.v);
  puti(m.c[0] * 1000 + m.c[1] * 100 + m.w.s.v * 10 + m.w.n);
  puti(m.x[0].v * 10 + m.x[2].v);
}
void locals() {
  S r;
  S a[2] = {r, r}, b[3] = {S(1)};
  W w = {S(1), 2}, x{S(1), 2}, y[2] = {{S(1), 1}, w}, z = ret();
  U u = {1, {S(4), S(5)}, {7}}, v[2] = {u, {2, {S(1), S(2)}}};
  Arr<S, 2> t = {{S(1), S(2)}};
  M m, n = {1}, o{1, S(2)};
  AA p = {1, A(2)}, q = {};
  A l[3] = {A(1)};
  static A sl[3] = {A(1)};
  static NC sn = make();
  E e[2] = {};
  S c = Conv();
  puti(alive);
  puti(a[1].v + b[2].v + y[1].n + z.s.v);
  puti(v[0].t[0] + v[1].s[1].v + u.t[2] + t.e[1].v);
  show(m);
  show(n);
  show(o);
  puti(p.b.k * 100 + p.c[2].k * 10 + p.d);
  puti(q.a * 100 + q.b.k * 10 + q.c[0].k);
  puti(l[2].k + sl[2].k + sn.v + c.v);
}

int main() {
  int before = alive;
  locals();
  puti(alive - before);
  puti(bad);
  putstr("\n");
  puti(table[1].s.v + table[1].n);
  puti(few[0].k * 10 + few[3].k);
  puti(nested.b.k * 100 + nested.c[0].k * 10 + nested.c[1].k);
  puti(none[1].k + one + constant + notCopied.v);
  show(m0);
  show(m1);
  show(m2);
  show(m3);
  for (Op& o : ops) {
    putstr(o.name);
    puti(o.f(20));
  }
  putstr("\n");
  return 0;
}
