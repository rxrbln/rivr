// functions found through the namespaces of enumerations, functions and members ([basic.lookup.argdep])
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

namespace N {
namespace K {
enum F : unsigned { A = 1,
                    B = 2 };
constexpr F operator|(F a, F b) { return (F)((unsigned)a | (unsigned)b | 64); }
enum class S { p,
               q };
S operator+(S a, int b) { return (S)((int)a + b); }
int adl(S*) { return 5; }
int cb(S (*)(int)) { return 6; }
struct M {
  int v;
};
int pm(int M::*) { return 7; }
struct T {
  enum In { x = 3 };
  friend int operator%(In a, int b) { return a * b; }
};
}  // namespace K
int g(K::F f) { return f; }
template <class T>
int t(T, K::F f = K::A) { return f; }
template <class T>
int t(T*, K::F f = K::A) { return f + 1000; }
}  // namespace N
namespace O {
inline namespace V1 {
struct Q {};
}  // namespace V1
int in(Q) { return 8; }
}  // namespace O
N::K::S mk(int) { return N::K::S::q; }

// a friend of a member template is of the namespace
template <class T>
struct Outer {
  template <bool C>
  struct Inner {
    T v;
    friend bool operator==(const Inner& a, const Inner& b)
      requires(sizeof(T) == 4)
    {
      return a.v == b.v;
    }
  };
};

enum class Flag : bool { off,
                         on };
int sw(Flag f) {
  switch (f) {
  case Flag::off: return 1;
  case Flag::on: return 2;
  }
  return 3;
}

int main() {
  N::K::F x = N::K::B;
  N::K::S s = N::K::S::p;
  I(N::g(x | N::K::A));
  I(N::t(1, x | N::K::A));
  I(N::t(&x, x | N::K::A));
  I(s + 1);
  I(adl(&s));
  I(cb(mk));
  I(pm(&N::K::M::v));
  I(N::K::T::x % 5);
  I(in(O::Q()));
  I(operator|(x, x));
  NL;
  Outer<int>::Inner<true> a{1}, b{2};
  I(a == a);
  I(a == b);
  Flag f = Flag::off, o = Flag::on;
  I(f == o);
  I(f < o);
  I(sw(f));
  I(sw(o));
  NL;
}
