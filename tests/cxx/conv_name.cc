// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// calls of conversion functions by their name
#include "tests/c/rt.h"

namespace A {
struct X { int v; };
template <class T>
struct Y { T v; };
}  // namespace A
namespace B {
struct X { int v; };
}  // namespace B

struct S {
  operator A::X() const { return {1}; }
  operator B::X() const { return {2}; }
  operator A::Y<int>() const { return {4}; }
  operator A::Y<long>() const { return {8}; }
  operator bool() const { return true; }
  operator const char*() const { return "a"; }
  operator int&() {
    static int k = 16;
    return k;
  }
  int both() { return operator int&() + this->operator bool(); }
};
struct T : S {
  operator int&() {
    static int k = 32;
    return k;
  }
};
// a conversion to another class of the same name hides none
struct U {
  operator A::X() const { return {5}; }
};
struct V : U {
  operator B::X() const;
};
V::operator B::X() const { return {6}; }

static int use(A::X x) { return x.v; }
static int use2(B::X x) { return x.v; }

int main() {
  T t;
  V v;
  I(t.operator A::X().v);
  I(t.operator B::X().v);
  I(t.operator A::Y<int>().v);
  I((int)t.operator A::Y<long>().v);
  I(*t.operator const char*());
  I(t.operator int&());
  I(t.S::operator int&());
  I(t.both());
  I(use(v));
  I(use2(v));
  NL;
}
