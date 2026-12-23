// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: pack expansions in captures, base initializers, nested lists; deep instantiation
#include "tests/c/rt.h"

template <class... T>
int byVal(T... t) {
  auto l = [t...] { return (t + ... + 0); };
  return l();
}
template <class... T>
int byRef(T... t) {
  auto l = [&t...](int k) { ((t += k), ...); return (t + ...); };
  return l(2);
}
template <class... T>
int init(T... t) {
  auto l = [... u = t + 1] { return (u * ... * 1); };
  auto r = [&... u = t] { return (++u + ... + 0); };
  return l() * 100 + r();
}
template <class... T>
int nested(T&&... t) {
  return [&](auto... x) { return [x..., &t...] { return (x + ... + 0) * (t + ... + 0); }(); }(t...);
}
int plain() {
  int a = 5;
  auto l = [x{a}, y(a + 1), &z = a] { return ++z * 100 + x * 10 + y; };
  return l();
}

struct A {
  int a;
  A(int x = 1) : a(x) {}
};
struct B {
  int b;
  B(int x = 2) : b(x) {}
};
template <class... F>
struct Bases : F... {
  Bases() : F(3)... {}
  Bases(F... f) : F(f)... {}
  Bases(int k) : F{k}... {}
};

template <class... T>
struct Tup {
  static const int n = sizeof...(T);
};
template <class T, class... V>
int one(T, V... u) {
  return sizeof(T) * 100 + sizeof...(u);
}
template <class... T, class... V>
int inner(Tup<T...>, Tup<V...>) {
  return ((one(T(), V()...)) + ... + 0);
}
template <class... T, class... V>
int types(Tup<T...>, Tup<V...>) {
  return Tup<Tup<T, V...>...>::n * 10 + Tup<Tup<T, V>...>::n;
}
template <int... N>
struct Seq {};
template <class... T>
int sum(T... t) {
  return (t + ... + 0);
}
template <int... N, int... M>
int mat(Seq<N...>, Seq<M...>) {
  return sum((N * sum(M...))...);
}
// the first ',' ends an argument with a comparison
template <class... T>
int less(int a, int b, T... t) {
  return sum(a < b, t...);
}

template <int N>
struct Tri {
  static const long v = Tri<N - 1>::v + N;
};
template <>
struct Tri<0> {
  static const long v = 0;
};
template <int N>
constexpr int depth() {
  if constexpr (N == 0)
    return 0;
  else
    return depth<N - 1>() + 1;
}
template <int N, class... T>
struct Grow : Grow<N - 1, int, T...> {};
template <class... T>
struct Grow<0, T...> {
  static const int n = sizeof...(T);
};

int main() {
  I(byVal(1, 2, 3));
  I(byVal());
  I(byRef(1, 2, 3));
  I(init(1, 2, 3));
  I(init());
  I(nested(1, 2));
  I(plain());
  NL;
  Bases<A, B> s, t(A(5), B(6)), u(9);
  I(s.a);
  I(s.b);
  I(t.a);
  I(t.b);
  I(u.a);
  I(u.b);
  NL;
  I(inner(Tup<int, char>(), Tup<int, int, int>()));
  I(types(Tup<int, char>(), Tup<char, short>()));
  I(mat(Seq<1, 2>(), Seq<3, 4>()));
  I(less(1, 2, 3, 4));
  NL;
  I(Tri<800>::v);
  I(depth<500>());
  I(Grow<200>::n);
  NL;
}
