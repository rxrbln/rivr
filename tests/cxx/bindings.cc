// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: structured bindings of tuple-like classes, base class members and arrays
#include "tests/c/rt.h"

template <class A, class B>
constexpr bool same = false;
template <class A>
constexpr bool same<A, A> = true;
using size = decltype(sizeof(0));

namespace std {
template <class T>
struct tuple_size;
template <size N, class T>
struct tuple_element;
// only of what has one
template <class T, class = T, size = tuple_size<T>::value>
using sized = T;
template <class T>
struct tuple_size<const sized<T>> : tuple_size<T> {};
template <size N, class T>
struct tuple_element<N, const T> {
  using type = const typename tuple_element<N, T>::type;
};
}  // namespace std

struct Pt {
  int x, y;
};
template <>
struct std::tuple_size<Pt> {
  static constexpr int value = 3;
};
template <size N>
struct std::tuple_element<N, Pt> {
  using type = const int;
};
template <size N>
int get(const Pt& p) { return N == 2 ? p.x + p.y : N ? p.y
                                                     : p.x; }

struct Rec {
  int a = 1;
  int& r;
  template <size N>
  decltype(auto) get() & {
    if constexpr (N == 0)
      return (a);
    else
      return (r);
  }
  template <size N>
  decltype(auto) get() const& {
    if constexpr (N == 0)
      return (a);
    else
      return (r);
  }
  template <size N>
  decltype(auto) get() && {
    if constexpr (N == 0)
      return static_cast<int&&>(a);
    else
      return (r);
  }
};
template <>
struct std::tuple_size<Rec> {
  static constexpr int value = 2;
};
template <>
struct std::tuple_element<0, Rec> {
  using type = int;
};
template <>
struct std::tuple_element<1, Rec> {
  using type = int&;
};

struct B {
  int a;
  long b;
};
struct D : B {};
struct E : D {
  static int s;
  void f() {}
};

int main() {
  auto [x, y, z] = Pt{3, 4};
  I(x);
  I(y);
  I(z);
  I((same<decltype(x), const int>));
  NL;
  int n = 5;
  Rec rec{2, n};
  auto [a, r] = rec;
  a++, r++;
  auto& [a2, r2] = rec;
  a2 = 9;
  const auto& [a3, r3] = rec;
  I(a);
  I(n);
  I(rec.a);
  I(a3);
  I(r3);
  I((same<decltype(a), int>));
  I((same<decltype(r), int&>));
  I((same<decltype(a3), const int>));
  NL;
  D d{{1, 2}};
  auto [p, q] = d;
  auto& [rp, rq] = d;
  rp = 10;
  E e;
  e.a = 5, e.b = 6;
  const auto& [ep, eq] = e;
  I(p);
  I(q);
  I(d.a);
  I(rq);
  I(ep);
  I(eq);
  I((same<decltype(p), int>));
  I((same<decltype(eq), const long>));
  NL;
  int arr[2] = {7, 8};
  auto& [u, v] = arr;
  u += v;
  I(arr[0]);
  I((same<decltype(u), int>));
  NL;
}
