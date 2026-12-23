// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: new expressions and GNU statement expressions are prvalues, decltype(..)::
#include "tests/c/rt.h"

template <class T, class U>
constexpr bool same = false;
template <class T>
constexpr bool same<T, T> = true;

struct S {
  int v;
  int operator()(int a) const { return v + a; }
  int operator+(int a) { return v - a; }
};
template <class T>
struct Lval {
  static const int v = 1;
};
template <class T>
struct Lval<T&> {
  static const int v = 2;
};
template <class T>
Lval<T> cat(T&&);
int which(int*&) { return 1; }
int which(int*&&) { return 2; }

struct Tr {
  using type = short;
  struct In {
    int q;
  };
};
Tr tr();
decltype(tr())::type global = 2;

template <class R, class C, class... A>
int arity(R (C::*)(A...) const) {
  return sizeof...(A);
}

int main() {
  int x = 3, y = 4;
  I((same<decltype(new int(3)), int*>)), I((same<decltype(new S[2]), S*>)), NL;
  I(decltype(cat(new int(1)))::v), I(decltype(cat(new S{2}))::v), NL;
  I(decltype(cat(({
    int z = 1;
    z;
  })))::v),
      I(decltype(cat((x, y)))::v), I(decltype(cat(x++))::v), I(decltype(cat(x += 1))::v), NL;
  int* p = &x;
  I(which(({
    int* q = p;
    q;
  }))),
      I(which(p)), I(({
        int z = x + y;
        z;
      })),
      NL;
  I(arity(&S::operator())), I((same<decltype(&S::operator+), int (S::*)(int)>)), I((S{5}.*&S::operator())(2)), NL;
  decltype(tr())::In in{3};
  const decltype(tr())::type c = 1;
  I(in.q + c + global), I(sizeof(decltype(tr())::type)), I((decltype(tr())::type)65537), NL;
}
