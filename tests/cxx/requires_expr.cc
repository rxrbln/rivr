// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: requires-expressions: noexcept, value categories, parameter packs
#include "tests/c/rt.h"
template <class A, class B>
constexpr bool same = false;
template <class A>
constexpr bool same<A, A> = true;
template <class A, class B>
concept Same = same<A, B>;

struct A {
  void f() noexcept;
  void g();
  int v;
  int& r;
  int&& rv() noexcept;
  A() noexcept;
  A(int);
  ~A();
};
struct X {
  ~X() noexcept(false);
};
struct HasType {
  typedef int type;
};
void quiet() noexcept;
void loud();

template <class T>
concept Quiet = requires(T a) { { a.f() } noexcept; };
template <class T>
concept Loud = requires(T a) { { a.g() } noexcept; };
template <class T>
concept Both = requires(T a) { { a.g() }; { a.f() } noexcept -> Same<void>; };
template <class T>
concept Cats = requires(T a) {
  { a.v } -> Same<int&>;
  { a.r } -> Same<int&>;
  { (a.v) } noexcept -> Same<int&>;
  { static_cast<T&&>(a).v } -> Same<int&&>;
  { a.rv() } noexcept -> Same<int&&>;
  { a.v + 1 } noexcept -> Same<int>;
};
template <class... T>
concept Two = requires(T... x, const T&... y, T*... z) {
  (x + ... + 0);
  { (y + ... + 0) } -> Same<int>;
  requires sizeof...(T) == 2;
  { (*z + ...) } noexcept;
};
template <class T>
concept New = requires { { T() } noexcept; };
template <class T>
concept New1 = requires { { T(1) } noexcept; };
// a parameter that cannot be formed
template <class T>
concept Param = requires(typename T::type y) { ++y; };

int main() {
  I(Quiet<A>);
  I(Loud<A>);
  I(Both<A>);
  I(Cats<A>);
  NL;
  I((Two<int, int>));
  I(Two<int>);
  I((Two<int, long>));
  NL;
  I(New<A>);
  I(New1<A>);
  I(New<X>);
  NL;
  I(Param<int>);
  I(Param<HasType>);
  NL;
  I((requires { { quiet() } noexcept; }));
  I((requires { { loud() } noexcept; }));
  I((requires { loud(); }));
  NL;
}
