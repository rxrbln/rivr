// rivr C++ test: references to functions, parameter packs of the class
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int f(int x) { return x + 1; }
int g(int x) { return x * 2; }
int g(long) { return 0; }

typedef int F(int);
F h;
int h(int x) { return x + 9; }
F& pick(bool b) {
  if (b)
    return f;
  return g;
}
int ap(int (&p)(int), int x) { return p(x); }
template <class T>
int by_ref(T& t) {
  return t(5);
}
template <class R, class A>
R sig(R (&r)(A), A a) {
  return r(a);
}

template <class T>
struct Lv {
  enum { v = 0 };
};
template <class T>
struct Lv<T&> {
  enum { v = 1 };
};
template <class R, class A>
struct Lv<R (&)(A)> {
  enum { v = 2 };
};
template <class T>
int fwd(T&&) {
  return Lv<T>::v;
}

// a pattern of a pack as a function's parameters
template <class T>
struct Id {
  typedef T type;
};
template <class>
struct Count;
template <class R, class... A>
struct Count<R(A...)> {
  enum { v = sizeof...(A) };
};
template <class... T>
struct Fn {
  enum { v = Count<int(typename Id<T>::type*...)>::v };
};

// constructor templates with the class's pack against their own
template <class... T>
struct Tup {
  int k;
  template <int N = 0>
  Tup(const T&...) : k(1) {}
  template <class... U>
  Tup(U&&...) : k(2) {}
};
struct E {};

int main() {
  F& a = f;
  int (&b)(int) = g;
  auto& c = h;
  F* p = a;
  I(a(1));
  I(b(4));
  I(c(1));
  I(p(3));
  p = &b;
  I(p(5));
  I((*a)(3));
  NL;
  I(ap(g, 4));
  I(pick(true)(1));
  I(pick(false)(8));
  I(by_ref(f));
  I(sig(h, 3));
  NL;
  I(fwd(f));
  I(fwd(a));
  I(fwd(&f));
  I(fwd(p));
  I((Fn<int, char, long>::v));
  const E e{};
  E m;
  I(Tup<E>(e).k);
  I(Tup<E>(m).k);
  I((Tup<E, E>(e, e).k));
  I((Tup<E, int>(e, 1).k));
  NL;
  return 0;
}
