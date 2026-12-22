// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: what a pack expansion repeats: bases, using declarations, folds, parameters
// flags: -std=c++17
#include "tests/c/rt.h"

template <class T>
struct Is {
  static const bool value = sizeof(T) > 1;
};
template <class... T>
constexpr bool all() { return (Is<T>::value && ...); }
template <class... T>
int sums(T... a) { return (a + ...) + (... + a) + (a + ... + 1) + ((a * 2) + ...); }
template <class... T>
int assigns(T... a) {
  int r = 1;
  ((r += a), ...);
  (r += ... += a);
  return r;
}
template <class... T>
int store(T&... a) { return (a = ... = 7); }

template <int N, class T>
struct Fn {
  static int f(T) { return N; }
};
template <class, class>
struct Set;
template <int...>
struct Ints {};
template <class...>
struct Types {};
template <int... N, class... T>
struct Set<Ints<N...>, Types<T...>> : Fn<N, T>... {
  using Fn<N, T>::f...;
};

template <class... A>
auto add(A... a) -> decltype((a + ...)) { return (a + ...); }

template <class... T>
struct Outer {
  int count();
  template <class... U>
  static int sum(U... u);
  struct In {
    static int size(T... a);
  };
};
template <class... T>
int Outer<T...>::count() { return sizeof...(T); }
template <class... T>
template <class... U>
int Outer<T...>::sum(U... u) { return (u + ... + (int)sizeof...(T)); }

struct Late {
  long v = 9;
  auto get() -> decltype(this->v) { return v; }
};

int main() {
  I((all<int, long>()));
  I((all<int, char>()));
  I(sums(1, 2, 3));
  I(assigns(1, 2, 3));
  int x = 0, y = 0;
  I(store(x, y) + x + y);
  typedef Set<Ints<1, 2, 3>, Types<int, char*, double>> S;
  I(S::f(0) * 100 + S::f((char*)0) * 10 + S::f(1.5));
  I(add(1, 2, 3));
  I(sizeof(add((char)1, 2L)) == sizeof(long));
  I((Outer<int, char>().count()));
  I((Outer<int, char>::sum(1, 2, 3)));
  auto tr = [](int n) -> decltype(n) { return n; };
  I(tr(5));
  I(Late().get());
  NL;
  return 0;
}
