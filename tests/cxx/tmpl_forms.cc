// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// templates: member functions as arguments, variables of templates, late definitions,
// deduction guides and lists for constructors
#include "tests/c/rt.h"
#include <initializer_list>

template <class... A>
void show(A... a) {
  (I(a), ...);
  NL;
}

namespace t_pmarg {
struct base {
  int v = 5;
  int f() { return v; }
  int g(int a) { return v * a; }
  int c() const { return v + 1; }
  virtual int w(int a) { return a; }
  int ov(int) { return 1; }
  int ov(char*) { return 2; }
  virtual ~base() {}
};
struct dv : base {
  int w(int a) override { return a * 2; }
  int h() { return 70; }
};
template <int (base::*F)()>
int c0(base& b) { return (b.*F)(); }
template <class T, T F>
struct ck {
  static int go(base& b) { return (b.*F)(3); }
};
template <class T, int (T::*F)()>
int c1(T* t) { return (t->*F)(); }
template <auto F>
int c2(dv& d) { return (d.*F)(); }
template <int (base::*F)(int) = nullptr>
struct op {
  static int go(base& b) { return F ? (b.*F)(2) : -1; }
  static constexpr bool has = F != nullptr;
};
template <class C, class R, class... A>
struct wrp {
  template <R (C::*F)(A...)>
  static R call(void* c, A... a) { return (((C*)c)->*F)(a...); }
};
template <int (base::*F)(int)>
struct fwd : op<F> {};
template <class A, class B>
struct same {
  static const bool v = false;
};
template <class A>
struct same<A, A> {
  static const bool v = true;
};
static_assert(same<op<&base::g>, op<&dv::g>>::v && !same<op<&base::g>, op<&base::w>>::v && !op<>::has && op<&base::g>::has, "");
int run() {
  dv d;
  base b;
  int r = c0<&base::f>(b) + ck<int (base::*)(int), &base::g>::go(d) + c1<dv, &dv::h>(&d) + c2<&base::c>(d) + c2<&dv::f>(d) + op<>::go(b) + op<&base::w>::go(d) + op<&base::w>::go(b) + op<&base::ov>::go(b);
  r += wrp<base, int, int>::call<&base::g>(&b, 4) + fwd<&base::g>::go(b) + fwd<nullptr>::go(b);
  return r - (5 + 15 + 70 + 6 + 5 - 1 + 4 + 2 + 1 + 20 + 10 - 1);
}

}  // namespace t_pmarg

namespace t_guide {
namespace d {
template <class T>
constexpr bool ptr = false;
template <class T>
constexpr bool ptr<T*> = true;
template <class R>
constexpr auto mb(R& r) noexcept {
  if constexpr (ptr<R>)
    return r;
  else if constexpr (!__is_class(R))
    return &r[0];
  else
    return r.begin();
}
template <class R>
constexpr auto me(R& r) noexcept {
  if constexpr (ptr<R> || !__is_class(R))
    return 0LL;
  else
    return r.end();
}
template <class T>
constexpr bool ok = true;
template <>
constexpr bool ok<int> = false;
template <bool, class T = void>
struct en {};
template <class T>
struct en<true, T> {
  typedef T type;
};
}  // namespace d
struct V {
  constexpr V() {}
  constexpr const char* begin() const { return "v"; }
  constexpr int end() const { return 1; }
};
template <class Ix, class S>
struct sp {
  constexpr sp() : a(), b() {}
  template <class R, class E = typename d::en<d::ok<R>>::type>
  constexpr sp(R&& r) : a(d::mb(r)), b(d::me(r)) {}
  Ix a;
  S b;
};
template <class R>
sp(R r) -> sp<decltype(d::mb(r)), decltype(d::me(r))>;
template <class P>
struct pi {
  P p;
  constexpr pi(P q) : p(static_cast<const P&>(q)) {}
};
template <class R>
constexpr auto str(R&& s) noexcept { return pi{sp(s)}; }
inline namespace lit {
constexpr auto operator""_l(const char* s, unsigned long) { return str(s); }
}  // namespace lit
int run() {
  auto a = str("ab");
  auto b = "cd"_l;
  V v;
  auto c = str(v);
  show((int)sizeof(a.p.b), (int)sizeof(b.p.b), (int)sizeof(c.p.b), a.p.a[1], b.p.a[0], c.p.a[0]);
  return 0;
}

}  // namespace t_guide

namespace t_aggconv {
template <class T>
struct al {
  int v;
  explicit al(int a) : v(a) {}
  template <class Ux>
  al(const al<Ux>& o) : v(o.v + 1) {}
  template <class Ux>
  struct rebind {
    typedef al<Ux> other;
  };
  al(const al& o) noexcept : v(o.v) {}
};
template <class H>
struct impl {
  H h;
  struct del {
    typename H::template rebind<impl>::other alloc;
    int operator()() { return alloc.v; }
  };
  struct two {
    typename H::template rebind<impl>::other a, b;
  };
  static al<int> get(const H& h) noexcept { return al<int>(h.v); }
  int go() {
    del d{(get)(h)};
    return d();
  }
  int go2() {
    two t{get(h), h};
    two u = {h, get(h)};
    return t.a.v + t.b.v * 10 + u.a.v + u.b.v;
  }
  int go3() {
    del d{get(h)};
    del e{d};
    del f[2] = {{h}, {get(h)}};
    return e() + f[0]() + f[1]();
  }
};
int run() {
  impl<al<char>> i{al<char>(4)};
  return i.go() + i.go2() + i.go3() - 5 - 65 - 15;
}

}  // namespace t_aggconv

namespace t_listctor {
template <class T>
struct ii {
  static const bool value = false;
};
template <>
struct ii<int> {
  static const bool value = true;
};
template <bool, class T = void>
struct en {};
template <class T>
struct en<true, T> {
  typedef T type;
};
struct dv {};
struct cl {
  int v;
  cl(int a) : v(a) {}
};
struct sq {
  int n, k;
  sq() noexcept : n(0), k(0) {}
  template <class T, class = typename en<ii<T>::value>::type>
  sq(std::initializer_list<T> l);
  template <class Ix>
  sq(Ix, Ix) : n(-1), k(sizeof(Ix)) {}
  sq(const sq&) = delete;
};
template <class T, class>
sq::sq(std::initializer_list<T> l) : n(l.size()), k(*l.begin()) {}
struct bo {
  int n;
  bo(std::initializer_list<double> l) : n(100 + l.size()) {}
  bo(std::initializer_list<int> l) : n(200 + l.size()) {}
  bo(int a, int b) : n(1) {}
  bo(std::initializer_list<cl> l, int x = 3) : n(300 + l.size()) {}
  bo(const char*, int) : n(2) {}
};
struct ho {
  int s;
  template <class T>
  ho(std::initializer_list<T> l, int z = 5) : s(z + sizeof(T)) {}
  ho(int) : s(-7) {}
};
int f(sq) { return 0; }
int g(const ho& h) { return h.s; }
int h(bo b) { return b.n; }
int run() {
  sq a{1, 2, 3}, b{1.0, 2.0}, c(4, 5), d{};
  bo e{1, 2}, k{1.0, 2.0}, m(1, 2), o{cl(1), cl(2), cl(3)}, p{"a", 1};
  ho q{1, 2}, r{'a'}, s(3);
  show(a.n, a.k, b.n, b.k, c.n, d.n, e.n, k.n, m.n, o.n, p.n, q.s, r.s, s.s, g({2.0, 3.0}), h({7, 8, 9}));
  return 0;
}

}  // namespace t_listctor

namespace t_zero {
template <class M, class = void>
struct zi {
  static constexpr int apply() { return 3; }
};
template <class M>
struct zero_t {
  constexpr decltype(auto) operator()() const;
};
template <class M>
constexpr zero_t<M> zero{};
template <class M>
constexpr decltype(auto) zero_t<M>::operator()() const {
  static_assert(sizeof(M) == 4, "M");
  using Z = zi<M>;
  return Z::apply();
}
struct lz {
  template <class T>
  constexpr auto operator()(T) const { return zero<T>(); }
};
int run() { return zero<int>() - lz{}(1); }

}  // namespace t_zero

namespace t_zero2 {
template <class M, bool = true>
struct zi {
  static constexpr int apply() { return 3; }
};
template <class M, class = void>
struct zero_i : zero_i<M, int> {};
template <class M>
struct zero_t {
  constexpr decltype(auto) operator()() const;
};
template <class M>
inline constexpr zero_t<M> zero{};
template <class T>
struct Mon {
  static constexpr bool value = true;
};
template <class M>
constexpr decltype(auto) zero_t<M>::operator()() const {
  using Z = zi<zero_i<M>, (Mon<M>::value)>;
  return Z::apply();
}
int run() { return zero<int>() - 3; }

}  // namespace t_zero2

namespace t_outvt {
template <class Ix, class S, class R>
struct method;
template <class Ix, class... P, class Rt, class R>
struct method<Ix, Rt(P...), R> {
  using FP = Rt (*)(P...);
  static method fn;
  template <auto F>
  static FP next;
  static int n;
  Rt call(P... p) { return next<1>(p...); }
};
template <class Ix, class... P, class Rt, class R>
method<Ix, Rt(P...), R> method<Ix, Rt(P...), R>::fn;
template <class Ix, class... P, class Rt, class R>
template <auto F>
typename method<Ix, Rt(P...), R>::FP method<Ix, Rt(P...), R>::next;
template <class Ix, class... P, class Rt, class R>
int method<Ix, Rt(P...), R>::n = 7;
int g(int a) { return a + 1; }
int run() {
  using M = method<char, int(int), long>;
  M::next<1> = g;
  return M::fn.call(6) - M::n;
}

}  // namespace t_outvt

namespace t_ttdef2 {
template <class E, class... A>
struct impl {
  E e;
};
template <class E>
struct actor;
namespace ro {
template <class E, class... A>
struct actor : impl<E, A...> {};
template <class E>
struct actor<E> : impl<E> {};
}  // namespace ro
namespace ex {
template <class T, template <class> class A = actor>
struct term {
  typedef T type;
};
template <class T>
struct cust : term<T> {};
}  // namespace ex
template <class E>
struct actor {
  E e;
};
int run() {
  ex::cust<int>::type t{4};
  return t - 4;
}

}  // namespace t_ttdef2

int main() {
  I(t_pmarg::run());
  I(t_guide::run());
  I(t_aggconv::run());
  I(t_listctor::run());
  I(t_zero::run());
  I(t_zero2::run());
  I(t_outvt::run());
  I(t_ttdef2::run());
  NL;
}
