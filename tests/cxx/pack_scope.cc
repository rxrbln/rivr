// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [temp.variadic], [basic.scope.param]: packs of the enclosing class, nested expansions,
// parameters named in later ones, and out-of-class definitions with names of their own
// not-on: avr32 bpf bpfel bpfeb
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

template <class... A>
void show(A... a) {
  (I(a), ...);
  NL;
}

namespace t_tmpack {
template <class S>
struct cf;
template <class R, class... A>
struct cf<R(A...)> {
  typedef R (*type)(A...);
  type f;
  constexpr cf(type g) : f(g) {}
  template <class H>
  static R impl(A... a) { return H()(a...); }
  R call(A... a) const { return f(a...); }
};
template <class... S>
struct fs;
template <class S>
struct fs<S> : cf<S> {
  using cf<S>::cf;
  using cf<S>::call;
};
template <class S, class... Ss>
struct fs<S, Ss...> : cf<S>, fs<Ss...> {
  template <class F, class... Fs>
  constexpr fs(F f, Fs... r) : cf<S>(f), fs<Ss...>(r...) {}
  using cf<S>::call;
  using fs<Ss...>::call;
};
struct df {
  typedef void (*type)(int*);
  template <class H>
  static void impl(int* p) { *p = H()(1); }
  type d;
  constexpr df(type t) : d(t) {}
};
template <class... S>
struct tb : df, fs<S...> {
  template <class... F>
  constexpr tb(df::type d, F... f) : df(d), fs<S...>(f...) {}
};
template <class H, class... S>
struct in {
  static constexpr tb<S...> value = tb<S...>(&df::impl<H>, &cf<S>::template impl<H>...);
};
template <class H, class... S>
constexpr tb<S...> in<H, S...>::value;
struct H {
  int operator()(int a) { return a + 1; }
  int operator()(int a, int b) { return a * b; }
  int operator()(char*) { return 9; }
};
int run() {
  const tb<int(int), int(int, int), int(char*)>* t = &in<H, int(int), int(int, int), int(char*)>::value;
  const tb<int(int)>* u = &in<H, int(int)>::value;
  int x;
  t->d(&x);
  return t->call(3) + t->call(3, 4) + t->call((char*)0) + u->call(4) + x - 32;
}

}  // namespace t_tmpack

namespace t_outpack {
struct A {
  int v;
};
struct B : A {};
template <class T, class Ux>
struct pr {
  T t;
  Ux u;
};
template <class T>
struct tag {};
template <class... S>
struct P {
  int n = 0;
  template <class T>
  int f(T t, S... s) { return (t + ... + s); }
  template <class T>
  int g(T, const S&...) { return sizeof...(S) + sizeof(T); }
  template <class T>
  int h(tag<T>, tag<S>...) { return sizeof(T); }
  template <class T>
  int k(pr<T, S>*...) { return sizeof(T); }
  template <class T>
  int k(...) { return -1; }
  template <class T>
  int m(void (*)(T, S...)) { return sizeof(T); }
  template <class T>
  int m(T) { return 90; }
  template <class T>
  static int q(tag<P<T, S...>>) { return sizeof(T); }
  template <class T>
  static int q(T) { return 50; }
};
void f1(int, char, long) {}
void f2(int, char) {}
int run() {
  P<char, long> p;
  P<> e;
  int r = p.f(1, 2, 3);
  r = r * 10 + p.g(2.0, 'a', 1);
  r = r * 10 + p.h(tag<int>(), tag<char>(), tag<long>());
  pr<int, char>* a = nullptr;
  pr<int, long>* b = nullptr;
  pr<char, long>* c = nullptr;
  r = r * 10 + p.k<int>(a, b);
  r = r * 10 + p.k<int>(a, c) + 1;
  r = r * 10 + (p.m(f1) == 4) + 2 * (p.m(f2) == 90);
  r = r * 10 + P<char>::q(tag<P<int, char>>());
  r = r * 10 + (P<char>::q(tag<P<int, long>>()) == 50);
  r += e.f(4) + e.g(1) + e.h(tag<int>()) + e.q(tag<P<int>>()) * 100 + (e.q(tag<P<int, int>>()) == 50);
  show(r);
  return 0;
}

}  // namespace t_outpack

namespace t_packargs {
template <class T>
struct w {
  int v = 0;
};
struct S {
  int n;
  template <class... A>
  S(A... a) : n(sizeof...(a)) {}
};
struct Ux {
  int a, b;
  Ux(int x, int y) : a(x), b(y) {}
  Ux() : a(7), b(8) {}
};
template <class... T>
int f1(w<T>... x) { return sizeof...(x); }
template <class... T>
int f2(w<T>...) { return sizeof...(T); }
template <class... T>
int f3(const w<T>&..., int) { return sizeof...(T); }
template <class... T>
S f4(T... t) {
  S s(t...);
  return s;
}
template <class... T>
int f5(T... t) {
  Ux u(t...);
  return u.a + u.b;
}
template <class... T>
int f6(T... t) {
  Ux u((t + 1)...);
  return u.a + u.b;
}
template <class... T>
int f7() {
  S s(T(1)..., 2);
  return s.n;
}
struct M {
  template <class... A>
  static int pk(A... a, int n) { return n + sizeof...(a); }
};
int run() {
  show(f1(w<int>(), w<char>()), f2(w<int>()), f2(), f1(), f3<int, char>({}, {}, 1));
  show(f4(1, 2, 3).n, f4().n, f5(1, 2), f5(), f6(1, 2), f7<int, char>(), f7<>(), M::pk<int, char>(1, 'c', 3));
  return 0;
}

}  // namespace t_packargs

namespace t_packctor {
template <class...>
struct hd;
template <class T, class... S>
class al {
  template <class, class...>
  friend class al;
  const void* f;
  int v;

public:
  template <class Ux>
  struct rebind {
    typedef al<Ux, S...> other;
  };
  constexpr al(const void* x, int a) : f(x), v(a) {}
  template <class Ux>
  constexpr al(const al<Ux, S...>& o) noexcept : f(o.f), v(o.v + 1) {}
  constexpr bool operator==(const al& o) const { return v == o.v; }
  int get() const { return v; }
};
template <class... S>
class al<void, S...> {
  template <class, class...>
  friend class al;
  const void* f;
  int v;

public:
  template <class Ux>
  struct rebind {
    typedef al<Ux, S...> other;
  };
  constexpr al(const void* x, int a) : f(x), v(a) {}
  template <class Ux>
  constexpr al(const al<Ux, S...>& o) noexcept : f(o.f), v(o.v + 1) {}
};
struct ec {};
template <class A>
struct im {
  struct del {
    typename A::template rebind<im>::other a;
  };
  static int go(const A& x) {
    del d{x};
    return d.a.get();
  }
};
int run() {
  al<void, void(ec, int)> a(0, 3);
  al<char, void(ec), void()> b(0, 5);
  al<void> c(0, 7);
  return im<al<void, void(ec, int)>>::go(a) + im<al<char, void(ec), void()>>::go(b) + im<al<void>>::go(c) - 18;
}

}  // namespace t_packctor

namespace t_seqpack {
template <int... N>
struct seq {};
template <class S, class... T>
struct tag {};
template <class T, class G>
struct hold {
  struct type {
    T v{};
  };
};
template <class T, int N, class... A>
struct hold<T, tag<seq<N>, A...>> {
  struct type {
    T v{};
    int n() const { return N * 10 + sizeof...(A); }
  };
};
template <class S, class... T>
struct base;
template <int... Ns, class... Ts>
struct base<seq<Ns...>, Ts...> : hold<Ts, tag<seq<Ns>, Ts...>>::type... {
  int sum() const { return (hold<Ts, tag<seq<Ns>, Ts...>>::type::n() + ... + 0); }
};
template <class T>
struct w {};
template <class T, class... Ux>
struct two {
  static const int n = sizeof(T) * 10 + sizeof...(Ux);
};
template <class... T>
int f(w<T>...) {
  int r = 0;
  int a[] = {two<two<T>, two<T, T...>>::n...};
  for (int x : a)
    r += x;
  return r;
}
int run() {
  base<seq<1, 2, 3>, char, int, long> b;
  show(b.sum(), f(w<int>(), w<char>()));
  return 0;
}

}  // namespace t_seqpack

namespace t_dexp {
template <bool B, class T = void>
struct en {};
template <class T>
struct en<true, T> {
  typedef T type;
};
template <bool B, class T = int>
using ent = typename en<B, T>::type;
template <class A, class B>
struct same {
  static const bool value = false;
};
template <class A>
struct same<A, A> {
  static const bool value = true;
};
template <class T>
struct ic {
  static const bool value = false;
};
struct cr {
  const char* begin() const { return ""; }
};
struct cm {
  char* begin() { return nullptr; }
};
template <class C>
auto bg(C& c, ent<!ic<C>::value> = 0) noexcept -> decltype(c.begin()) { return c.begin(); }
template <class C>
auto bg(const C& c, ent<!ic<C>::value> = 0) noexcept -> decltype(c.begin()) { return c.begin(); }
template <class>
char h(...);
template <class T>
char (&h(T* t, ent<!same<decltype(bg(*t)), void>::value>*))[2];
template <class>
char h2(...);
template <class T>
char (&h2(T* t, ent<!same<decltype(t->begin()), void>::value>*))[2];
template <class>
char h3(...);
template <class T>
char (&h3(T* t, decltype(bg(*t))*))[2];
int run() {
  show((int)sizeof(h<cr>(0, 0)), (int)sizeof(h2<cr>(0, 0)), (int)sizeof(h3<cr>(0, 0)), (int)sizeof(h<cm>(0, 0)), (int)sizeof(h<ic<int>>(0, 0)), (int)sizeof(h2<int>(0, 0)), (int)sizeof(h<const cr>(0, 0)));
  return 0;
}

}  // namespace t_dexp

namespace t_parscope {
struct cr {
  int v = 3;
  const char* begin() const { return "x"; }
};
int p1(cr* t, decltype(t->v) k = 4, decltype(k)* q = nullptr) { return k + (q != nullptr) + t->v; }
template <class T>
int p2(T t, decltype(t.v) k, decltype(&k) q = 0) { return sizeof(k) + (q == 0); }
typedef long long L;
int p3(int L, decltype(L) x) { return sizeof(x); }
struct M {
  int go(int n, decltype(n + 0LL) m) const;
  template <class... A>
  static int pk(A... a, decltype(sizeof...(a)) n);
};
int M::go(int n, decltype(n + 0LL) m) const { return sizeof(m) + n; }
template <class... A>
int M::pk(A... a, decltype(sizeof...(a)) n) { return (sizeof(n) == sizeof(void*)) + sizeof...(a); }
int (*fp)(int a, decltype(a) b) = p3;
template <class T>
char ov(T* t, int (*)[sizeof(t->v)]);
template <class T>
long long ov(...);
auto lam = [](int a, decltype(a)* b) { return a + *b; };
int df(int a, int b = sizeof(a)) { return a + b; }
int run() {
  cr c;
  int i = 5;
  M m;
  show(p1(&c), p2(c, 1), p3(1, 2), m.go(1, 2), M::pk<int, char>(1, 'c', 3), fp(1, 2), (int)sizeof(ov<cr>(0, 0)), (int)sizeof(ov<int>(0, 0)), lam(2, &i), df(1));
  return 0;
}

}  // namespace t_parscope

namespace t_nestren {
template <int N>
struct sz {
  static const int v = N;
};
template <class... B>
class V {
public:
  class it;
  int n;
  it begin() const;
};
template <class... Bn>
class V<Bn...>::it {
public:
  struct inc {
    it& s;
    int go() { return (*this)(sz<sizeof...(Bn)>()) + (*this)(1); }
    int operator()(sz<sizeof...(Bn)>) {
      auto constexpr Ix = sizeof...(Bn);
      return Ix;
    }
    int operator()(int) { return s.k; }
    template <int Ix>
    int tm(sz<Ix>) { return Ix * sizeof...(Bn); }
  };
  int k;
  int run() {
    inc i{*this};
    return i.go() * 10 + i.tm(sz<2>());
  }
  int out(sz<sizeof...(Bn)>);
};
template <class... Q>
int V<Q...>::it::out(sz<sizeof...(Q)>) { return sizeof...(Q); }
template <class... Q>
auto V<Q...>::begin() const -> it {
  it x;
  x.k = n;
  return x;
}
int run() {
  V<int, char> v;
  v.n = 5;
  auto i = v.begin();
  return i.run() + i.out(sz<2>()) - 74 - 2;
}

}  // namespace t_nestren

namespace t_outctor {
template <class... T>
struct tp {
  int n;
  tp(T const&... t) : n((0 + ... + int(t))) {}
};
template <class... B>
struct V {
  tp<B...> b_;
  explicit V(B const&... bn);
  int g(B... bn) const;
  struct it {
    int k;
    it(tp<B...> const& t, int);
  };
};
template <class... Bn>
V<Bn...>::V(Bn const&... bn) : b_(bn...) {}
template <class... Bn>
int V<Bn...>::g(Bn... bn) const { return (b_.n + ... + int(bn)); }
template <class... Bn>
V<Bn...>::it::it(tp<Bn...> const& bn, int e) : k(bn.n + e) {}
const char (&s)[3] = "ab";
const int (&ia)[2] = {4, 5};
const char* const& cp = "xy";
struct R {
  const char (&m)[3];
};
R rr = {"cd"};
int run() {
  V<int, char> v(1, 'a');
  V<> e;
  V<int> o(5);
  V<int>::it i(o.b_, 2);
  static const char (&ls)[2] = "z";
  const char (&l2)[2] = "y";
  return v.b_.n + v.g(1, 2) + e.b_.n + e.g() + o.g(1) + i.k - 98 - 101 - 6 - 7 + s[1] - 'b' + ia[1] - 5 + cp[1] - 'y' + rr.m[0] - 'c' + ls[0] - 'z' + l2[0] - 'y';
}

}  // namespace t_outctor

namespace t_epack {
struct S {
  int v;
  S() : v(7) {}
  S(int a) : v(a) {}
  S(int a, int b) : v(a * b) {}
};
template <class... T>
struct V {
  S s;
  template <lib::size_t Ix, class... A>
  void emplace(A&&... a) {
    lib::size_t const J = Ix + 1;
    using Ux = S;
    Ux tmp(lib::forward<A>(a)...);
    s.v = tmp.v + J;
  }
  template <class Ux, class... A>
  Ux mk(A&&... a) {
    Ux t(static_cast<A&&>(a)...);
    Ux u(lib::forward<A>(a)..., 1);
    return u.v + t.v;
  }
};
template <class Ux, class... A>
int sc(A... a) {
  Ux t(a...);
  Ux b{a...};
  Ux c = Ux(a...) + Ux{a...};
  int* p = new int(a...);
  struct M {
    Ux m;
    M(A... x) : m(x...) {}
  } m(a...);
  return t + b + c + *p + m.m;
}
int run() {
  V<int> v;
  if (sc<int>() != 0 || sc<int>(3) != 18)
    return 9;
  v.emplace<1>();
  int r = v.s.v;
  v.emplace<0>(3, 4);
  r += v.s.v;
  v.emplace<0>(5);
  r += v.s.v;
  r += v.mk<S>().v + v.mk<S>(3).v;
  return r - (9 + 13 + 6 + 8 + 6);
}

}  // namespace t_epack

namespace t_hof {
template <int N>
struct sp {};
struct call {
  template <class F, class... Ts>
  constexpr auto operator()(F&& f, Ts&&... xs) const -> decltype(f(lib::forward<Ts>(xs)...)) { return f(lib::forward<Ts>(xs)...); }
};
struct not_ {
  template <class T>
  constexpr auto operator()(T&& x) const -> decltype(!x) { return !x; }
};
template <class F, class A>
struct inv {
  F f;
  A a;
  template <class... Ts>
  constexpr auto operator()(Ts&&... xs) const -> decltype(f(xs...)) { return f(xs...); }
};
template <class F>
struct lz {
  F f;
  template <class... Ts>
  constexpr auto operator()(Ts... xs) const -> inv<F, sp<sizeof...(Ts)>> { return {f, {}}; }
};
template <class F>
constexpr lz<F> lazy(F f) { return {f}; }
template <int N>
struct ph {
  template <class... Ts>
  constexpr auto operator()(Ts&&... xs) const -> decltype(lazy(call())(sp<N>(), lib::forward<Ts>(xs)...)) { return lazy(call())(sp<N>(), lib::forward<Ts>(xs)...); }
  constexpr auto operator!() const -> decltype(lazy(not_())(sp<N>())) { return lazy(not_())(sp<N>()); }
};
int run() {
  ph<1> p;
  auto q = !p;
  p(1);
  return q(1);
}

}  // namespace t_hof

// arguments of `...` that the function does not read
constexpr int dots(int x, ...) { return x; }
static_assert(dots(3, 2.5) == 3 && dots(4) == 4);

int main() {
  I(t_tmpack::run());
  I(t_outpack::run());
  I(t_packargs::run());
  I(t_packctor::run());
  I(t_seqpack::run());
  I(t_dexp::run());
  I(t_parscope::run());
  I(t_nestren::run());
  I(t_outctor::run());
  I(t_epack::run());
  I(t_hof::run());
  NL;
}
