// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [temp.spec.partial.match], [temp.deduct.type]: references, function types, defaulted and
// failing arguments of partial specializations
#include "tests/c/rt.h"

namespace t_refspec {
template <class E>
struct value {
  static const int v = 1;
};
template <class E>
struct value<E&> {
  static const int v = 2;
};
template <class E>
struct value<E const&> {
  static const int v = 3;
};
template <class T, int N>
struct term {};
template <class E>
struct vv;
template <class T>
struct vv<T*> {
  static const int v = 1;
};
template <class T>
struct vv<T const*> {
  static const int v = 2;
};
template <class T, int N>
struct vv<T (*)[N]> {
  static const int v = 3;
};
template <class T, class Ux>
struct p;
template <class T, class Ux>
struct p<T&, Ux> {
  static const int v = 1;
};
template <class T, class Ux>
struct p<T const&, Ux> {
  static const int v = 2;
};
template <class T, class Ux>
struct p<T const&, Ux*> {
  static const int v = 3;
};
static_assert(value<int>::v == 1 && value<int&>::v == 2 && value<const int&>::v == 3 && value<term<int, 0> const&>::v == 3 && value<term<int, 0>&>::v == 2, "");
static_assert(vv<int*>::v == 1 && vv<const int*>::v == 2 && vv<int (*)[2]>::v == 3, "");
static_assert(p<int&, int>::v == 1 && p<const int&, int>::v == 2 && p<const int&, int*>::v == 3, "");
int run() { return 0; }

}  // namespace t_refspec

namespace t_refarr {
template <class E>
struct value {
  static const int v = 1;
};
template <class E>
struct tv {
  typedef E type;
};
template <class T, int N>
struct tv<T (&)[N]> {
  typedef T type[N];
};
template <class T, int N>
struct tv<T const (&)[N]> {
  typedef T type[N];
};
template <class T>
struct tv<T&> {
  typedef T type;
};
template <class T>
struct tv<T const&> {
  typedef T type;
};
template <class T, unsigned long N>
struct tv<T[N]> {
  typedef int type;
};
template <class T, unsigned long N>
struct tv<T const[N]> {
  typedef long long type;
};
static_assert(sizeof(tv<const char (&)[4]>::type) == 4 && sizeof(tv<char (&)[4]>::type) == 4 && sizeof(tv<const short&>::type) == 2 && sizeof(tv<const char[3]>::type) == 8 && sizeof(tv<char[3]>::type) == 4, "");
int run() { return 0; }

}  // namespace t_refarr

namespace t_dotsfn {
template <class G, class T>
struct when : T {
  static const int v = 0;
};
template <class G, class R>
struct when<G, R()> {
  static const int v = 1;
};
template <class G, class R, class A>
struct when<G, R(A)> {
  static const int v = 2;
};
template <class G, class R, class A>
struct when<G, R(A, ...)> {
  static const int v = 3;
};
template <class G, class R, class A, class B>
struct when<G, R(A, B)> {
  static const int v = 4;
};
template <class G, class R>
struct when<G, R (*)()> : when<G, R()> {};
template <class G>
struct when<G, int(char*, int)> {
  static const int v = 5;
};
struct X {
  typedef int t;
};
static_assert(when<int, int()>::v == 1 && when<int, int(char)>::v == 2 && when<int, X(char, ...)>::v == 3 && when<int, int(X, X)>::v == 4 && when<int, X (*)()>::v == 1 && when<int, X>::v == 0 && when<int, int(char*, int)>::v == 5, "");
template <class T>
struct o : when<T, X(X())> {};
static_assert(o<int>::v == 2, "o");
template <class T>
struct o2 : when<T, X(X, X(...))> {};
static_assert(o2<int>::v == 4, "o2");
int run() { return 0; }

}  // namespace t_dotsfn

namespace t_lamarity {
struct na {};
struct vo {};
template <int N>
struct int_ {
  static const int value = N;
};
namespace aux {
template <int N>
struct ta_impl {
  static const int v = N;
};
template <class F>
struct template_arity;
}  // namespace aux
template <class T = na, class Tag = vo, class Ar = int_<aux::template_arity<T>::value>>
struct lambda;
template <class T, class Tag, class Ar>
struct lambda {
  typedef T type;
  static const int v = 1;
};
template <class T1 = na, class T2 = na>
struct quote {
  template <class Ux>
  struct apply {
    typedef Ux type;
  };
};
namespace aux {
template <class F>
struct template_arity {
  static const int value = -1;
};
template <template <class> class F, class T1>
struct template_arity<F<T1>> {
  static const int value = 1;
};
template <template <class, class> class F, class T1, class T2>
struct template_arity<F<T1, T2>> {
  static const int value = 2;
};
template <template <class, class, class> class F, class T1, class T2, class T3>
struct template_arity<F<T1, T2, T3>> {
  static const int value = 3;
};
}  // namespace aux
template <>
struct lambda<na, vo> {
  template <class T1, class T2, class T3 = na>
  struct apply : lambda<T1, T2> {};
};
template <>
struct lambda<lambda<na>, vo> {
  static const int v = 5;
};
template <template <class> class F, class T1, class Tag>
struct lambda<F<T1>, Tag, int_<1>> {
  static const int v = 2;
};
int run() { return lambda<int>::v + lambda<quote<int>>::v + lambda<int_<3>>::v + lambda<lambda<na>>::v - 8; }

}  // namespace t_lamarity

namespace t_specord {
struct A {
  static const bool ok = true;
};
enum ov { ill,
          one,
          two,
          many };
template <bool, class T = void>
struct en {};
template <class T>
struct en<true, T> {
  typedef T type;
};
template <bool B, class T = void>
using et = typename en<B, T>::type;
struct im {};
template <class Ix, class T, class P, class = void, class = void>
struct ct {
  static constexpr ov o = ill;
  typedef void rt;
};
template <class Ix, class T, class P>
struct ct<Ix, T, void(P), et<P::ok>> {
  static constexpr ov o = one;
  typedef T rt;
};
template <class Ix, class T, class P0, class P1>
struct ct<Ix, T, void(P0, P1), et<ct<Ix, T, void(P0)>::o != ill>, et<ct<Ix, typename ct<Ix, T, void(P0)>::rt, void(P1)>::o != ill>> {
  static constexpr ov o = two;
  typedef typename ct<Ix, typename ct<Ix, T, void(P0)>::rt, void(P1)>::rt rt;
};
template <class Ix, class T, class P0, class P1, class... PN>
struct ct<Ix, T, void(P0, P1, PN...), et<ct<Ix, T, void(P0)>::o != ill>, et<ct<Ix, typename ct<Ix, T, void(P0)>::rt, void(P1, PN...)>::o != ill>> {
  static constexpr ov o = many;
  typedef typename ct<Ix, typename ct<Ix, T, void(P0)>::rt, void(P1, PN...)>::rt rt;
};
static_assert(ct<im, int, void(A)>::o == one && ct<im, int, void(A, A)>::o == two, "two");
static_assert(ct<im, int, void(A, A, A)>::o == many && ct<im, int, void(A, A, A, A)>::o == many, "many");
int run() { return 0; }

}  // namespace t_specord

namespace t_voidspec {
struct callable {
  typedef void is_c;
};
template <class T, class V = void>
struct c2 {
  static const bool value = false;
};
template <class T>
struct c2<T, typename T::is_c> {
  static const bool value = true;
};
template <class T, long N = 0>
struct c1 : c2<T> {};
template <class T>
struct ic : c1<T> {};
struct A : callable {};
struct B {};
struct C {
  typedef int is_c;
};
enum E {};
template <>
struct ic<callable> {
  static const bool value = false;
};
static_assert(c2<A>::value, "A");
static_assert(!c2<B>::value, "B");
static_assert(!c2<C>::value, "C");
static_assert(!c2<void>::value, "void");
static_assert(!c2<int>::value, "int");
static_assert(!c2<E>::value, "E");
static_assert(!c2<int*>::value, "ptr");
static_assert(!c2<A&>::value, "ref");
static_assert(!c2<int(int)>::value, "fn");
static_assert(ic<A>::value, "icA");
static_assert(!ic<void>::value, "icv");
static_assert(!ic<A(void)>::value, "icf");
static_assert(!ic<callable>::value, "icc");
int run() { return 0; }

}  // namespace t_voidspec

namespace t_traits {
struct A {
  A();
};
struct B {
  B() noexcept;
  B(const B&) noexcept;
  B& operator=(const B&);
};
struct C {
  int x;
};
static_assert(!__has_nothrow_constructor(A) && __has_nothrow_constructor(B) && __has_nothrow_constructor(C) && __has_nothrow_constructor(int), "ctor");
static_assert(__has_nothrow_copy(A) && __has_nothrow_copy(B) && !__has_nothrow_assign(B) && __has_nothrow_assign(C), "copy");
static_assert(__has_trivial_constructor(C) && !__has_trivial_constructor(A) && __has_trivial_copy(C) && !__has_trivial_copy(B) && __has_trivial_assign(C) && !__has_trivial_assign(B) && __has_trivial_destructor(A) && !__has_virtual_destructor(A), "triv");
template <class T>
struct nt {
  static const bool value = __has_nothrow_constructor(T);
};
static_assert(nt<C>::value && !nt<A>::value, "t");
int run() { return 0; }

}  // namespace t_traits

int main() {
  I(t_refspec::run());
  I(t_refarr::run());
  I(t_dotsfn::run());
  I(t_lamarity::run());
  I(t_specord::run());
  I(t_voidspec::run());
  I(t_traits::run());
  NL;
}
