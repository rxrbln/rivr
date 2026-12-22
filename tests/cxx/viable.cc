// what a call's candidates are and how they compare: constraints before conversions, conversion functions by
// the object's qualifiers, aggregates from lists, friends, specializations declared before the template's body
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class T>
struct Hard {
  static_assert(sizeof(T) > 1, "instantiated");
  T v;
};
struct Src {
  template <class T>
  operator Hard<T>() const;
};
template <class T>
  requires(sizeof(T) > 1)
int cons(T, Hard<T> = {}) {
  return 1;
}
int cons(char) {
  return 2;
}

struct Flag {
  int v;
  operator bool() const { return v; }
  operator bool() const volatile { return !v; }
};

struct Text {
  int n;
  Text(const char* s) : n(0) {
    while (s[n])
      n++;
  }
};
struct Pair {
  Text a, b;
};
Pair pairs[] = {"a", "bc", "def", "ghij"};

struct Node {
  int& r;
  Hard<int> c;
};
int list(const Node&) {
  return 1;
}
int list(Node&&) {
  return 2;
}

namespace N {
struct X {
  int v;
  friend int hid(const X& x) { return x.v; }
  friend int late(X);
  template <class T>
  friend int tmpl(X x, T t) {
    return x.v + (int)t;
  }
};
int late(X x) {
  return x.v * 2;
}
inline namespace Cpo {
struct Fn {
  int operator()(int) const { return 5; }
};
inline constexpr Fn both{};
}  // namespace Cpo
struct Z {
  friend int both(const Z&) { return 7; }
};
}  // namespace N
int hid(int) {
  return -2;
}

template <class T>
int spec(T);
template <>
int spec(int);
template <class T>
int spec(T) {
  return sizeof(T);
}
int early() {
  return spec(3);
}
template <>
int spec(int) {
  return 77;
}

// a default names the parameters of its own declaration
template <class A, class B, class C = typename A::type>
struct Def;
template <class X, class Y, class Z>
struct Def {
  Z z[3];
};
struct Short {
  using type = short;
};

int main() {
  I(cons('c'));
  I(cons(5));
  Flag f{1};
  volatile Flag vf{1};
  I(f ? 1 : 0);
  I(vf ? 1 : 0);
  NL;
  I(sizeof(pairs) / sizeof(pairs[0]));
  I(pairs[1].b.n);
  int n = 3;
  I(list({n, {}}));
  NL;
  N::X x{4};
  I(hid(x));
  I(late(x));
  I(N::late(x));
  I(tmpl(x, 3L));
  I(N::both(4));
  I(both(N::Z()));
  I(hid(1));
  NL;
  I(early());
  I(spec('a'));
  I((sizeof(Def<Short, char>)));
  NL;
}
