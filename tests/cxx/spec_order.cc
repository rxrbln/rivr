// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// partial specializations ordered through packs and default arguments, templates
// hiding those of bases and used namespaces, constants of classes
#include "tests/c/rt.h"

template <int...>
struct Idx {};
template <class T, class I>
struct Inv;
template <class T, int... Is>
struct Inv<T, Idx<Is...>> { enum { v = 1 }; };
template <class T, int I>
struct Inv<T, Idx<I>> { enum { v = 2 }; };
template <class T>
struct Inv<T, Idx<>> { enum { v = 3 }; };

struct None;
template <class A = None, class B = None, class C = None, class D = void>
struct Env;
template <class A>
struct Env<A> { enum { v = 1 }; };
template <class A, class B>
struct Env<A, B> { enum { v = 2 }; };

struct Base {
  template <class S>
  struct Sig { enum { v = 1 }; };
};
struct Derived : Base {
  typedef Base Inherited;
  template <class S>
  struct Sig { enum { v = 10 + Inherited::Sig<S>::v }; };
};
namespace X {
template <class S>
struct T { enum { v = 1 }; };
}  // namespace X
namespace Y {
using namespace X;
template <class S>
struct T { enum { v = 2 }; };
}  // namespace Y
namespace Z {
inline namespace v1 {
template <class S>
struct T;
}
}  // namespace Z
template <class S>
struct Z::T { enum { v = 3 }; };

// first named in a class, declared in the namespace
namespace N {
struct A {
  int f(struct P* p);
  struct Q* q;
};
struct P { int x; };
struct Q { int y; };
int A::f(P* p) { return p->x + q->y; }
}  // namespace N

template <bool b>
struct Bool {
  constexpr operator bool() const { return b; }
};
template <bool b>
constexpr Bool<b> boolc{};
constexpr auto yes = boolc<true>;

constexpr int sum(const bool* a, const bool* e) { return a == e ? 0 : *a + sum(a + 1, e); }
template <int n>
struct Size { enum { v = n }; };
template <class T>
struct Has {
  static constexpr bool all[] = {true, sizeof(T) == 1, true};
  using type = Size<sum(all, all + 3)>;
};

int main() {
  I((Inv<int, Idx<1, 2>>::v));
  I((Inv<int, Idx<1>>::v));
  I((Inv<int, Idx<>>::v));
  I(Env<int>::v);
  I((Env<int, int>::v));
  NL;
  I(Base::Sig<int>::v);
  I(Derived::Sig<int>::v);
  I(X::T<int>::v);
  I(Y::T<int>::v);
  I(Z::T<int>::v);
  NL;
  N::P p = {3};
  N::Q q = {4};
  N::A a;
  a.q = &q;
  I(a.f(&p));
  I(yes);
  I(Has<char>::type::v);
  I(Has<int>::type::v);
  NL;
}
