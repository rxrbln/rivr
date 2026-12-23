// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: calls through conversions to function pointers, default arguments of several declarations
#include "tests/c/rt.h"

int twice(int x) { return 2 * x; }
int thrice(int x) { return 3 * x; }
typedef int (*Fn)(int);
struct Conv {
  Fn f;
  operator Fn() const { return f; }
};
struct Two {
  typedef long (*G)(char, char);
  static long g(char a, char b) { return a + b; }
  operator Fn() const { return twice; }
  operator G() const { return g; }
};
struct Ref {
  int (&r)(int);
  typedef int (&R)(int);
  operator R() const { return r; }
};
struct Mixed {
  operator Fn() { return twice; }
  int operator()(int, int) const { return 77; }
};
template <class T>
struct Id {
  typedef T (*P)(T);
  static T id(T t) { return t; }
  operator P() const { return id; }
};
struct Derived : Conv {};

int f(int a, int b, int c = 3);
int f(int a, int b = 2, int c);
int f(int a = 1, int b, int c) { return a * 100 + b * 10 + c; }
struct S {
  int m(int a, int b = 5);
  static int s(int, int = 6);
  S(int, int);
  int v;
};
int S::m(int a = 4, int b) { return a * 10 + b; }
int S::s(int a, int b) { return a + b; }
S::S(int a = 1, int b = 2) : v(a + b) {}
template <class T>
T add(T a, T b = 7);
template <class T>
T add(T a, T b) { return a + b; }

// an inherited default constructor beside one's own constructors
struct Inherits : S {
  using S::S;
  int k = 5;
  Inherits(const Inherits&) = default;
};

int main() {
  Conv c{thrice};
  const Conv cc{twice};
  Two t;
  Ref r{twice};
  Mixed m;
  Id<long> id;
  Derived d;
  d.f = twice;
  I(c(5));
  I(cc(1));
  I(t(5));
  I(t(1, 2));
  I(r(7));
  I(r.r(8));
  I(m(4));
  I(m(1, 2));
  I(id(9));
  I(d(8));
  NL;
  S s;
  I(f());
  I(f(9));
  I(f(9, 8));
  I(f(9, 8, 7));
  I(s.m());
  I(s.m(1));
  I(S::s(1));
  I(s.v);
  I(add(1));
  NL;
  Inherits i, j(4);
  I(i.v);
  I(i.k);
  I(j.v);
  I(j.k);
  NL;
}
