// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// what the headers of C++ libraries do: specialized member templates, function types in
// partial specializations, injected names, friends, names hidden in functions
#include "tests/c/rt.h"

typedef decltype(sizeof 0) size_t;
inline void* operator new(size_t, void* p) noexcept { return p; }

namespace members {
template <class T, int N>
struct C {
  template <class P>
  static int run(P*);
};
template <class T, int N>
template <class P>
int C<T, N>::run(P*) {
  return 100;
}
template <>
template <>
int C<double, 1>::run<int>(int*) {
  return 7;
}
template <>
template <class P>
inline int C<float, 2>::run(P*) {
  return sizeof(P);
}

struct F1 {
  typedef int int_type;
};
template <typename F, int res, typename F::int_type adj, unsigned short d, typename V = long>
struct R {
  static const typename F::int_type tps = adj;
};

template <class S, typename T, T S::* P>
struct Mem {
  static T get(const S& s) { return s.*P; }
};
struct S {
  int a, b;
};

void test() {
  int a;
  char c;
  S s = {3, 4};
  I((C<double, 1>::run(&a)));
  I((C<double, 1>::run(&c)));
  I((C<float, 2>::run(&c)));
  I((R<F1, 5, 1000000, 6>::tps));
  I((Mem<S, int, &S::b>::get(s)));
}
}  // namespace members

namespace functions {
struct G {
  int v;
  G& operator()() { return *this; }
};
template <class T>
struct Res {
  enum { kind = 0 };
};
template <class F>
struct Res<F()> {
  enum { kind = 1 };
  typedef decltype(static_cast<F (*)()>(nullptr)()()) type;
};
template <class F>
struct Res<F(int)> {
  enum { kind = 2 };
};
template <class T>
struct Ref {
  enum { v = 0 };
};
template <class T>
struct Ref<T&()> {
  enum { v = 1 };
};
template <class T>
struct Ref<T& (*)()> {
  enum { v = 2 };
};
typedef G& Fn(int);

void test() {
  G g = {5};
  Res<G&()>::type r = g;
  r.v = 6;
  I(g.v);
  I(Res<Fn>::kind);
  I(Res<G*(int)>::kind);
  I(Ref<G&()>::v * 100 + Ref<G()>::v * 10 + Ref<G& (*)()>::v);
}
}  // namespace functions

namespace friends {
template <class D, class C>
struct Rc;
template <class D, class C>
void add(const Rc<D, C>*) noexcept;
template <class D, class C>
struct Rc {
  int count() const { return n; }

private:
  mutable int n = 0;
  friend void add<D, C>(const Rc<D, C>*) noexcept;
};
template <class D, class C>
inline void add(const Rc<D, C>* p) noexcept {
  p->n++;
}
struct Q : Rc<Q, int> {};

class W {
  enum class st : char;
  enum u : int;
  st s;

public:
  W();
  int get();
};
enum class W::st : char { a = 3,
                          b };
enum W::u : int { z = 4 };
W::W() : s(st::b) {}
int W::get() { return (int)s * 10 + z; }

void test() {
  Q q;
  add(&q);
  I(q.count());
  I(W().get());
}
}  // namespace friends

namespace names {
struct value {};
struct none_t {};
const none_t none = {};
struct S {
  int value;
  int f(int e) {
    value = e;
    {
      value = value + 1;
    }
    return value;
  }
};
namespace inner {
struct none {
  int v = 3;
};
int chk(none n) { return n.v; }
int f() { return chk(none()); }
}  // namespace inner

template <class T>
class Buffer {
protected:
  typedef void (*Grow)(Buffer&, size_t);
  Grow g;
  Buffer(Grow q) : g(q) {}

public:
  size_t n = 0;
  void go() { g(*this, 5); }
};
class Fixed : public Buffer<char> {
  static void grow(Buffer<char>& b, size_t n) { b.n = n; }

public:
  Fixed() : Buffer<char>(grow) {}
};

template <class R>
struct Dur {
  long c;
  explicit constexpr Dur(long x) : c(x) {}
};
template <class T, class R>
constexpr T cast(const Dur<R>& r) {
  return T(r.c);
}
long days(Dur<int> i) {
  using names::cast;
  return cast<Dur<char>>(i).c;
}

void test() {
  S s;
  Fixed b;
  b.go();
  I(s.f(4));
  I(inner::f());
  I(b.n);
  I(days(Dur<int>(8)));
}
}  // namespace names

namespace erased {
struct Base {
  void (*call)(Base*);
};
class Any {
  Base* i;
  alignas(8) char mem[32];
  template <class F, class A>
  struct Impl : Base {
    F f;
    Impl(F&& g, const A&) : f(static_cast<F&&>(g)) {}
  };
  template <class F, class A>
  static void complete(Base* b) {
    static_cast<Impl<F, A>*>(b)->f();
  }

public:
  template <class F, class A>
  Any(F f, const A& a) {
    i = new (mem) Impl<F, A>(static_cast<F&&>(f), a);
    i->call = &Any::complete<F, A>;
  }
  void operator()() { i->call(i); }
};
struct Print {
  int v;
  void operator()() { I(v); }
};

struct Ptr {
  int v = 7;
  Ptr* p = nullptr;
  typedef Ptr* (Ptr::*Bool)() const;
  operator Bool() const { return p ? &Ptr::get : nullptr; }
  Ptr* get() const { return p; }
};

template <class... A>
struct Tie {
  int n;
  explicit Tie(A&... a) : n(count(a...)) {}
  static int count(const A&...) { return sizeof...(A); }
};

void test() {
  Any((Print{9}), 0)();
  Ptr a, b;
  b.p = &a;
  I(static_cast<bool>(a) * 10 + static_cast<bool>(b));
  int x = 1;
  I((Tie<>().n * 10 + Tie<int, int>(x, x).n));
}
}  // namespace erased

// members of a class in a template that nothing uses are not instantiated
namespace unused {
template <class T>
struct Al {
  int n;
  explicit Al(int k) : n(k) {}
};
template <class T, class A>
struct Vec {
  struct Impl : A {
    Impl() : A() {}
    Impl(const A& a) : A(a) {}
    int bad() { return T::none; }
    struct Deep {
      int bad() { return T::none; }
      int good() { return 4; }
    };
  };
  Impl impl;
  typename Impl::Deep deep;
  explicit Vec(const A& a) : impl(a) {}
};
void test() {
  Vec<int, Al<int>> v(Al<int>(3));
  I(v.impl.n * 10 + v.deep.good());
}
}  // namespace unused

// a class pack before the pack of a member template; members of the class being defined
namespace packs {
template <class... P>
struct S {
  template <class... U>
  static int go(P&&... p, U&&... u) {
    return sizeof...(U) * 10 + sizeof...(P);
  }
};
template <class T>
T&& make();
struct Yes {
  enum { v = 1 };
};
struct No {
  enum { v = 0 };
};
struct Base {
protected:
  bool flag() const;
};
template <class T>
struct Has : T {
  template <class U = Has>
  static auto f(int) -> decltype(make<bool&>() = make<U const&>().flag(), Yes());
  static auto f(...) -> No;
  using type = decltype(f(0));
};
void test() {
  I(S<>::go(1, 2));
  I(S<int>::go(1));
  I((S<int, int>::go(1, 2, 3)));
  I(Has<Base>::type::v * 10 + Has<Yes>::type::v);
}
}  // namespace packs

namespace destroyed {
int log;
struct V {
  virtual ~V() { log = log * 10 + 1; }
};
struct W : V {
  ~W() { log = log * 10 + 2; }
};
int run(int how) {
  alignas(W) char m[sizeof(W)];
  V* p = new (m) W;
  log = 0;
  if (how == 0)
    p->~V();
  else if (how == 1)
    p->V::~V();
  else
    static_cast<W&>(*p).W::~W();
  return log;
}
void test() {
  for (int i = 0; i < 3; i++)
    I(run(i));
}
}  // namespace destroyed

int null(int) { return 1; }
int null(decltype(__null)) { return 2; }

int main() {
  I(null(__null) * 10 + (sizeof(__null) == sizeof(void*)));
  members::test();
  functions::test();
  friends::test();
  names::test();
  erased::test();
  unused::test();
  packs::test();
  destroyed::test();
  NL;
}
