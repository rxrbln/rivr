// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [namespace.udir], [namespace.alias], [basic.lookup]: directives, block aliases, names of
// namespaces used for members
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

namespace t_nsalias {
namespace b {
namespace fs {
inline int f(int x) { return x; }
}  // namespace fs
}  // namespace b
struct ip {
  bool add(const char* p);
  static int n;
};
int ip::n;
inline bool ip::add(const char* p) {
  namespace fs = b::fs;
  if (p) {
    namespace g = ::t_nsalias::b::fs;
    n = fs::f(3) + g::f(4);
  }
  if (!p)
    return false;
  {
    namespace h = fs;
    n += h::f(1);
  }
  return true;
}
int run() {
  ip i;
  return i.add("a") ? ip::n - 8 : 1;
}

}  // namespace t_nsalias

namespace t_nsmerge {
namespace b {
namespace r {
template <class T>
int d(const T& t) { return 1; }
}  // namespace r
using namespace r;
}  // namespace b
namespace b {
namespace its {
namespace dd {
template <class T>
int d(T a, T e) { return 2; }
}  // namespace dd
using namespace dd;
}  // namespace its
using namespace its::dd;
}  // namespace b
namespace b {
namespace e1 {
int f(int) { return 4; }
}  // namespace e1
namespace e2 {
int f(char*) { return 8; }
}  // namespace e2
using namespace e1;
using namespace e2;
}  // namespace b
template <class R>
int g(const R& x) { return ::t_nsmerge::b::d(x) + b::d(x, x) + b::f(0) + b::f("a" ? (char*)0 : nullptr); }
using namespace b;
int h() { return d(1) + d(1, 2) + f(1) + f((char*)0); }
int run() { return g(1) + h() - 30; }

}  // namespace t_nsmerge

namespace t_nsdetail {
namespace m {
namespace detail {
template <class T, T N>
struct mi {
  typedef T type;
};
}  // namespace detail
template <class T, T N>
using ms = typename detail::mi<T, N>::type;
template <class... T>
using isf = ms<unsigned long, sizeof...(T)>;
}  // namespace m
namespace u {
namespace detail {
struct z {};
}  // namespace detail
struct w {
  int detail = 2;
  m::isf<int, char> f() { return 4; }
  template <class... A>
  int g(A... a) {
    m::isf<A...> q = 5;
    return q;
  }
  int operator()(int detail) {
    m::isf<int> k = 1;
    return k + detail;
  }
};
}  // namespace u
template <class T>
int h(T detail) {
  m::isf<T, T> x = 3;
  return x + detail;
}
int run() {
  u::w w;
  return w.f() + w.g(1, 2) + w(3) + h(4) - 20;
}

}  // namespace t_nsdetail

namespace t_nshide {
namespace lib {
namespace detail {
template <class T>
struct box {
  typedef T type;
};
inline int pick(int) { return 1; }
}  // namespace detail
template <class T>
using un = typename detail::box<T>::type;
template <class T>
int call(T t) {
  un<T> x = t;
  return detail::pick(x);
}
}  // namespace lib
namespace app {
namespace g {
namespace detail {
struct other {};
inline int pick(long) { return 100; }
}  // namespace detail
inline int one() { return 1; }
typedef int num;
}  // namespace g
int run() {
  using namespace g;
  lib::un<int> v = 2;
  auto l = [](auto a) { num n = a; return n + one(); };
  struct L {
    int f() { return one() + num(3); }
  };
  {
    using namespace lib;
    un<long> w = 5;
    v += w + call(3);
  }
  return v + l(4) + L().f();
}
}  // namespace app
int run() { return app::run() - (2 + 5 + 1 + 5 + 4); }

}  // namespace t_nshide

namespace t_friendattr {
namespace n {
template <class P>
struct it {
  P p;
  it& operator++() {
    ++p;
    return *this;
  }
  [[nodiscard]] inline __attribute__((always_inline)) friend bool operator==(const it& l, const it& r) noexcept { return l.p == r.p; }
  [[nodiscard]] inline friend bool operator!=(const it& l, const it& r) noexcept { return l.p != r.p; }
};
}  // namespace n
int run() {
  n::it<int> a{1}, b{1};
  ++a;
  return (a == b) + !(a != b);
}

}  // namespace t_friendattr

namespace t_ecloc {
namespace s {
struct sl {
  int l;
  constexpr sl(int x) : l(x) {}
};
template <class T>
struct is_e {
  static const bool value = false;
};
struct cat {};
struct ec {
  int v = 0;
  int l = 0;
  constexpr ec() noexcept {}
  ec(int a, const cat& c) noexcept : v(a) {}
  ec(int a, const cat& c, sl const* p) noexcept : v(a) {}
  template <class E>
  ec(E e, typename lib::enable_if<is_e<E>::value>::type* = 0) noexcept { *this = make_ec(e); }
  ec(ec const& e, sl const* p) noexcept {
    *this = e;
    l = p->l;
  }
};
}  // namespace s

namespace u {
enum class error { a = 1,
                   b };
}
namespace s {
template <>
struct is_e<::t_ecloc::u::error> {
  static bool const value = true;
};
}  // namespace s
namespace u {
s::ec make_ec(error e) { return s::ec((int)e, s::cat()); }
template <class T>
struct res {
  T t;
  int e;
  res(s::ec c) : t(), e(c.v + c.l) {}
  res(T x) : t(x), e(0) {}
};
auto f(int x) noexcept -> res<int> {
  if (x) {
    static constexpr auto loc1((s::sl(5)));
    return ::t_ecloc::s::ec((error::b), &loc1);
  }
  return 1;
}
}  // namespace u
int run() { return u::f(1).e - 7 + u::f(0).e; }

}  // namespace t_ecloc

namespace t_ambig {
struct base {
  void f();
  void g();
  int d;
  static void s();
};
struct X {
  void f() const;
};
struct Y {};
struct Z {
  int f;
};
struct W {
  static int f(int);
};
struct V {
  template <class T>
  void f(T);
};
template <class T>
struct dv : T, base {};
template <class T, T>
struct ck {};
template <class T>
char h(ck<void (base::*)(), &dv<T>::f>*);
template <class>
char (&h(...))[2];
template <class T>
char hc(decltype(((T*)0)->f(), 0));
template <class>
char (&hc(...))[2];
static_assert(sizeof(h<Y>(0)) == 1, "Y");
static_assert(sizeof(h<X>(0)) == 2, "X");
static_assert(sizeof(h<Z>(0)) == 2, "Z");
static_assert(sizeof(h<W>(0)) == 2, "W");
static_assert(sizeof(h<V>(0)) == 2, "V");
static_assert(sizeof(hc<dv<Y>>(0)) == 1, "cY");
static_assert(sizeof(hc<dv<X>>(0)) == 2, "cX");
static_assert(sizeof(hc<dv<Z>>(0)) == 2, "cZ");
static_assert(sizeof(hc<dv<W>>(0)) == 2, "cW");
struct A {
  void f();
  static int s();
  enum { e = 3 };
  typedef int t;
  int d;
};
struct B : A {};
struct C : A {};
struct D : B, C {};
struct E : virtual A {};
struct F : virtual A {};
struct G : E, F {};
struct H : B, C {
  using B::f;
};
struct Ix : virtual A {
  void f();
};
struct J : Ix, F {};
static_assert(sizeof(h<G>(0)) == 2, "G");
int en = D::e;
D::t dt = 4;
void (Ix::*pj)() = &J::f;
void use(G& g, J& j, H& hh) {
  g.f();
  j.f();
}
void A::f() {}
void Ix::f() {}
int run() { return en + dt - 7; }

}  // namespace t_ambig

int main() {
  I(t_nsalias::run());
  I(t_nsmerge::run());
  I(t_nsdetail::run());
  I(t_nshide::run());
  I(t_friendattr::run());
  I(t_ecloc::run());
  I(t_ambig::run());
  NL;
}
