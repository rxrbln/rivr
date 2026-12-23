// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: names in templates are those declared before them, and by their arguments;
// unqualified ones are not looked up in bases that depend on the parameters
#include "tests/c/rt.h"
int f(long) { return 1; }
int f() { return 10; }
int v = 20;
struct Ty {
  char c[3];
};
template <class T>
int early(T t) { return f(1) * 10 + g(t); }
struct U {
  int x;
};
int g(U) { return 7; }
int f(int) { return 2; }
template <class T>
struct B {
  int v = 5;
  int w = 6;
  int f() { return 11; }
  struct Ty {
    char c[9];
  };
  static int s;
  int n() { return 1; }
};
struct P {
  int f() { return 12; }
  int v = 21;
};
template <class T>
struct D : B<T> {
  using B<T>::w;
  using B<T>::n;
  int a() { return f(); }
  int b() { return this->f(); }
  int c() { return D::f(); }
  int d() { return v; }
  int e() { return this->v; }
  int h() { return w + n(); }
  int t() { return sizeof(Ty); }
  int u() { return sizeof(typename D::Ty); }
  int l() {
    return [&] { return f() + v; }();
  }
};
int w = 100;
int n() { return 200; }
template <class T>
struct E : P, B<T> {
  int a() { return f() + v; }
};
struct F : D<int> {
  int a2() { return f() + v + sizeof(Ty); }
};
namespace N {
struct Q {};
int op(Q) { return 1; }
template <class T>
int call(T t) { return op(t) + (t + t); }
int operator+(Q, Q) { return 40; }
}  // namespace N
struct R {};
template <class T>
int plus(T a) { return a + a; }
int operator+(R, R) { return 50; }
int x = 1;
template <class T>
int useX(T) {
  extern int late;
  return x + late;
}
int late = 3;
namespace M {
template <class T>
int id(T) { return x; }
int x = 9;
}  // namespace M
template <class T>
auto has(T t, int) -> decltype(later(t), 1) { return 1; }
template <class T>
int has(T, long) { return 0; }
void later(int);
struct La {};
void later(La);
template <class T>
int rec(T n) { return n ? rec(n - 1) + 1 : 0; }
template <class T>
int fwd(T);
template <class T>
int ufwd(T t) { return fwd(t); }
template <class T>
int fwd(T t) { return 77; }
int main() {
  I(early(U{1})), NL;
  D<int> d;
  I(d.a()), I(d.b()), I(d.c()), I(d.d()), I(d.e()), I(d.h()), I(d.t()), I(d.u()), I(d.l()), NL;
  E<int> e;
  I(e.a());
  F q;
  I(q.a2()), NL;
  I(N::call(N::Q())), I(plus(R())), I(useX(1)), I(M::id(1)), I(has(1, 0)), I(has(La(), 0)), I(rec(4)), I(ufwd(1)), NL;
}
