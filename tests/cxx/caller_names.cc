// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: default arguments, template instances and lambdas do not see their caller's names
// flags: -std=c++17
#include "tests/c/rt.h"

const int g = 5;
enum { K = 50 };
int dflt(int x = g) { return x; }
template <class T>
int body(T) { return g + K; }
template <class T>
struct X {
  char a[g];
  int m = g;
  static const int c = g;
  static int s() { return g + K; }
};
template <class T, int N = g>
int targ(T) { return N; }
template <class T>
constexpr int var = g;
template <class T>
auto ret(T) -> char (&)[g];

struct S {
  static const int g = 9, q = 100;
  int member() { return g; }
  int local() {
    const int g = 11;
    struct L {
      int f() { return g; }
    };
    return L().f();
  }
  int stat() {
    static int q = 4;
    struct L {
      int f() { return q + K; }
    };
    return L().f() + [] { return q; }();
  }
};

auto escape() {
  int a = 3;
  const int g = 7;
  static int s = 20;
  (void)g;
  return [a](auto x) { return a + x + g + s; };
}
template <class F>
int call(F f) {
  int a = 1000;
  const int g = 2000;
  static int s = 3000;
  (void)a, (void)g, (void)s;
  return f(1);
}

template <class T>
int count(T) {
  static int n = 0;
  return ++n;
}
int enum1() {
  enum E { A };
  return count(A);
}
int enum2() {
  enum E { A,
           B };
  int r = count(A);
  {
    enum E { A };
    r += 10 * count(A);
  }
  return r + 100 * count(B);
}

// a name of the namespace hides the file's, also in lambdas and local classes
int near(int) { return 1; }
int nearVar = 2;
namespace ns {
enum { near = 40,
       nearVar = 41 };
int lookup() {
  auto l = [](int x) { return x + near + nearVar; };
  struct L {
    int f() { return near + nearVar; }
  } o;
  return l(100) + o.f();
}
}  // namespace ns

int main() {
  const int g = 200;
  enum { K = 70 };
  int a = 100;
  static int s = 4000;
  I(dflt());
  I(body(1));
  I(sizeof(X<int>::a));
  I(X<long>().m);
  I(X<short>::c);
  I(X<char>::s());
  I(targ(1));
  I(var<int>);
  I(sizeof(ret(1)));
  NL;
  S o;
  I(o.member());
  I(o.local());
  I(o.stat());
  NL;
  I(escape()(1));
  I(call(escape()));
  auto l = [&](auto x) {
    auto m = [&](auto y) { return a + y + x + g + s; };
    int a = 5;
    const int g = 9;
    (void)a, (void)g;
    return m(1) + call(m);
  };
  I(l(1));
  I(call(l));
  NL;
  I(enum1());
  I(enum2());
  I(ns::lookup());
  NL;
}
