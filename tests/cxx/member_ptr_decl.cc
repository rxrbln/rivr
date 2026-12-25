// declarations of pointers to members that begin with the name of a type
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

enum S { S0, S5 = 5 };
enum class T : unsigned char { X, Y = 7 };
typedef int Int;
namespace n {
template <class A>
struct V {
  A k;
  S f(int x) { return x + k > 3 ? S5 : S0; }
  T g() const { return T::Y; }
  static S h(int) { return S5; }
};
}  // namespace n
using V = n::V<int>;
S (V::*gp)(int) = &V::f;

int main() {
  S (V::*ps)(int) = &V::f;
  T (n::V<int>::*pt)() const = &V::g;
  S (::n::V<int>::*const pc)(int) = &V::f;
  S (*const pf)(int) = &V::h;
  S (V::*arr[2])(int) = {&V::f, nullptr};
  Int (V::*pk) = &V::k;
  V v{2}, *p = &v;
  I((v.*ps)(9)), I((int)(p->*pt)()), I((v.*pc)(1)), I(pf(0)), I((v.*arr[0])(0)), I(arr[1] == nullptr), I(v.*pk), I((v.*gp)(5)), NL;
}
