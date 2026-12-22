// rivr C++ test: ordering by constraints
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class T>
concept Int = (T(1) / 2 == 0);
template <class T>
concept Small = Int<T> && sizeof(T) < 4;

template <class T>
int f(T) { return 0; }
template <Int T>
int f(T) { return 1; }
template <Small T>
int f(T) { return 2; }
template <class T>
  requires Int<T>
int g(T) { return 1; }
template <class T>
int g(T) { return 0; }
template <class T>
struct S {
  enum { v = 0 };
};
template <Int T>
struct S<T> {
  enum { v = 1 };
};
template <Small T>
struct S<T> {
  enum { v = 2 };
};
template <class T>
struct M {
  int h()
    requires Int<T>
  {
    return 1;
  }
  int h() { return 0; }
};
struct Eq {
  int v;
  bool operator==(int x) const { return v == x; }
};

// their names are those at the templates
namespace N {
namespace D {
template <class I>
concept It = requires(I i) { *i; };
template <class I>
concept In = It<I> && requires(I i) { ++i; };
}  // namespace D
template <class T, class U>
struct P;
template <class T>
  requires D::It<T>
struct P<T, void> {
  enum { v = 1 };
};
template <class T>
  requires D::In<T>
struct P<T, void> {
  enum { v = 2 };
};
}  // namespace N

int main() {
  I(f(1.0));
  I(f(1));
  I(f('c'));
  I(g(1));
  I(g(1.));
  I(S<double>::v);
  I(S<int>::v);
  I(S<char>::v);
  I(M<int>().h());
  I(M<double>().h());
  I(3 == Eq{3});
  I(3 != Eq{3});
  I((N::P<int*, void>::v));
  NL;
}
