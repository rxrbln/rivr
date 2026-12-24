// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [over.match.copy], [over.match.ref], [temp.deduct.conv]: conversion functions and their templates
#include "tests/c/rt.h"

namespace lib {
typedef decltype(sizeof 0) size_t;
template <class A, class B>
struct is_same {
  static const bool value = __is_same(A, B);
};
template <class T, class... A>
struct is_constructible {
  static const bool value = __is_constructible(T, A...);
};
template <bool B, class T = void>
struct enable_if {};
template <class T>
struct enable_if<true, T> {
  typedef T type;
};
template <class T>
T&& declval() noexcept;
template <class T>
constexpr T&& forward(T& t) noexcept {
  return static_cast<T&&>(t);
}
}  // namespace lib

namespace t_convown {
template <class T, class A = int>
struct str {
  T* p;
  str(T* q) : p(q) {}
  str(const str& o) : p(o.p) {}
  str(str&& o) : p(o.p) {}
  str& operator=(const str& o) {
    p = o.p;
    return *this;
  }
};
struct sv {
  char* p;
  template <class A>
  operator str<char, A>() const { return str<char, A>(p); }
};
int run() {
  char c = 'a';
  sv s{&c};
  str<char> a = s;
  str<char> b(s);
  str<char> d = {s};
  b = s;
  return *a.p + *b.p + *d.p - 3 * 'a';
}

}  // namespace t_convown

namespace t_convown3 {
template <class T, int N>
struct arr {
  T v[N];
};
struct any {
  template <class T>
  operator T*() const {
    static T t{5};
    return &t;
  }
};
struct mk {
  template <class T, int N>
  operator arr<T, N>() const {
    arr<T, N> a;
    for (int i = 0; i < N; i++)
      a.v[i] = i;
    return a;
  }
};
struct rf {
  mutable int k = 7;
  template <class T>
  operator T&() const { return (T&)k; }
};
struct cr {
  template <class T>
  operator const T&() const {
    static T t = 9;
    return t;
  }
};
int run() {
  arr<int, 4> a = mk();
  arr<char, 3> b = mk();
  int* p = any();
  long* q = any();
  rf r;
  int& x = r;
  x++;
  const int& y = cr();
  return a.v[3] + b.v[2] + *p + (int)*q + r.k + y - 32;
}

}  // namespace t_convown3

namespace t_cbool {
struct ec {
  int v;
  explicit operator bool() const { return v != 0; }
};
struct id {
  int v;
  template <class T, typename lib::enable_if<lib::is_constructible<T, ec>::value, int>::type = 0>
  operator T() const noexcept { return ec{v}; }
  explicit operator bool() const noexcept { return v != 0; }
  friend int operator!(id const& x) { return x.v == 0; }
};
struct P {
  bool ok;
  P(id const& i) : ok(i) {}
  P() : ok(id{1}) {}
};
int run() {
  id a{1};
  if (a) {
  }
  bool b(a);
  bool c = static_cast<bool>(a);
  P p(a);
  return a && b && c && p.ok && (a || b) && (a ? 1 : 0) && !!a ? 0 : 1;
}

}  // namespace t_cbool

namespace t_implasg {
struct ec {
  int v;
  template <class T>
  typename T::q& operator=(T) { return *this; }
  void operator=(char* p) { v = -1; }
};
struct M {
  ec a;
  int b;
};
struct cv {
  operator ec() const { return ec{9}; }
};
struct dd : ec {
  int w;
};
int run() {
  ec a{1}, b{2};
  a = b;
  const ec c{3};
  b = c;
  M m{{4}, 5}, n{};
  n = m;
  ec d{};
  d = cv();
  ec& r = a;
  r = static_cast<ec&&>(b);
  dd x{};
  x.v = 6;
  ec y{};
  y = x;
  ec z{};
  z = (char*)0;
  ec w{};
  w = {12};
  return a.v + b.v + n.a.v + n.b + d.v + y.v + z.v + w.v - (3 + 3 + 4 + 5 + 9 + 6 - 1 + 12);
}

}  // namespace t_implasg

namespace t_assignable {
template <class A, class B>
constexpr bool as = __is_assignable(A, B);
struct E {
  int v;
  template <class T>
  typename T::q& operator=(T) { return *this; }
};
struct F {
  int v;
  template <class T>
  F& operator=(T*) { return *this; }
  F& operator=(int) { return *this; }
};
struct G {
  int v;
  G& operator=(G&) = default;
  void operator=(int);
};
struct H {
  const int v;
  void operator=(int);
};
struct C {
  operator E();
};
static_assert(as<E&, E>, "1");
static_assert(as<E&, const E&>, "2");
static_assert(!as<E&, int>, "3");
static_assert(as<F&, F> && as<F&, int> && as<F&, int*> && !as<F&, E> && !as<const F&, F>, "4");
static_assert(!as<H&, H> && as<H&, int>, "5");
static_assert(as<E&, C>, "6");
struct D : E {};
static_assert(as<E&, D>, "7");
static_assert(__is_nothrow_assignable(E&, E) && __is_trivially_assignable(E&, E&&) && !__is_trivially_assignable(F&, int) && !__is_nothrow_assignable(F&, int), "8");
int run() { return 0; }

}  // namespace t_assignable

namespace t_friendtr {
namespace u {
template <class A, class B>
struct im {
  static const bool value = lib::is_same<A, B>::value;
};
struct dv {
  int v;
  dv operator*() const { return *this; }
  template <class S0, class S1>
  constexpr friend auto operator==(S0 const& l, S1 const& r) noexcept -> typename lib::enable_if<im<S0, S1>::value, bool>::type { return l.v == r.v; }
};
struct k {
  dv operator*() const { return {3}; }
};
}  // namespace u
int run() {
  u::dv a{3};
  u::k q;
  const u::k* p = &q;
  return !(a == *q) + !(**p == **p);
}

}  // namespace t_friendtr

namespace t_iter {
namespace c {
template <class P, bool C>
struct vi {
  P p;
  typedef vi<P, true> cv;
  friend bool operator==(const vi& l, const vi& r) { return l.p == r.p; }
  friend bool operator!=(const vi& l, const vi& r) { return l.p != r.p; }
  vi& operator++() {
    ++p;
    return *this;
  }
  int& operator*() const { return *p; }
};
template <class T>
struct vec {
  T a[3] = {1, 2, 3};
  vi<T*, false> begin() { return {a}; }
  vi<T*, false> end() { return {a + 3}; }
  vi<const T*, true> begin() const;
};
}  // namespace c
template <class T>
struct pv {
  T v;
  int n() {
    int s = 0;
    for (const auto& e : v)
      s += e;
    return s;
  }
};
int run() {
  c::vec<int> v;
  pv<c::vec<int>&> p{v};
  return p.n() - 6;
}

}  // namespace t_iter

int main() {
  I(t_convown::run());
  I(t_convown3::run());
  I(t_cbool::run());
  I(t_implasg::run());
  I(t_assignable::run());
  I(t_friendtr::run());
  I(t_iter::run());
  NL;
}
