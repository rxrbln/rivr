// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a failed substitution leaves the scope as it was
// flags: -std=c++17
#include "tests/c/rt.h"

template <bool B>
struct If {};
template <>
struct If<true> {
  typedef int type;
};
template <class T>
struct IsInt {
  static constexpr bool value = false;
};
template <>
struct IsInt<int> {
  static constexpr bool value = true;
};

template <class C>
struct Str {
  const C* p;
  int n;
  constexpr Str(const C* s) : p(s), n(0) {
    while (p[n])
      n++;
  }
  template <class S, typename If<sizeof(typename S::value_type) == sizeof(C)>::type = 0>
  constexpr Str(const S& s) : p(s.p), n(s.n) {}
  constexpr auto size() const -> int { return n; }
  friend constexpr auto operator==(Str a, Str b) -> bool { return a.size() == b.size(); }
};
struct Num {
  int v;
  template <class T, typename If<IsInt<T>::value>::type = 0>
  constexpr explicit operator T() const { return v; }
  friend constexpr auto operator==(const Num& a, const Num& b) -> bool { return a.v == b.v; }
  friend constexpr auto operator!=(const Num& a, const Num& b) -> bool { return !(a == b); }
};
template <class T>
struct Holds {
  T v;
  template <class V, typename If<IsInt<V>::value>::type = 0>
  operator V() const { return v; }
};

double level(double);
int level(int, int);
struct Text {
  typedef char value_type;
  const char* p;
  int n;
  template <class V, typename If<IsInt<V>::value>::type = 0>
  operator V() const { return n; }
};
// at file scope: no conversion function gives a Str<char>, its constructor does
Str<char> made = Text{"abc", 3};
// the parameter is not in the scope of the functions of its name
auto after(int level) -> int { return level; }
// in the body of a function that a conversion to Any instantiates, values convert to Any as well
struct Any {
  int k;
  Any(int) : k(1) {}
  Any(double) : k(2) {}
  template <class T>
  Any(const T& t) : k(t.make()) {}
};
struct Two {
  Any v[2];
};
template <class... T>
int kinds(const T&... a) {
  Two s{{a...}};
  return s.v[0].k * 10 + s.v[1].k;
}
struct Lazy {
  template <class T = int>
  auto make() const { return kinds(1.5, 2); }
};
int take(Any v) { return v.k; }

int main() {
  Num a{1}, b{2};
  I((a != b) * 10 + (a != a));
  I((int)a);
  I((Str<char>("ab") == Str<char>("cd")) * 10 + (Str<char>("a") == Str<char>("cd")));
  Holds<int> h{7};
  int x = h;
  I(x);
  I(made.size());
  I(after(3));
  I(take(Lazy()));
  NL;
  return 0;
}
