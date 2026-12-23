// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: members defined outside of their class template, whose parameters have other names there
// flags: -std=c++17
#include "tests/c/rt.h"

template <class A, class B>
struct S {
  A a;
  B b;
  S(A x, B y);
  template <class C>
  S(C c);
  ~S();
  template <class C>
  int mix(C c);
  template <class... P>
  int count(P... p);
  int sizes() const;
  static int total;
  struct In {
    A z;
    int g(B);
  };
};
// (in the other order)
template <class B, class A>
S<B, A>::S(B x, A y) : a(x), b(y) {
  I(sizeof(B) * 10 + sizeof(A));
}
template <class X, class Y>
template <class Z>
S<X, Y>::S(Z c) : a((X)c), b((Y)c) {}
template <class P, class Q>
S<P, Q>::~S() {
  I(-(int)sizeof(P));
}
template <class X, class Y>
template <class Z>
int S<X, Y>::mix(Z c) {
  return sizeof(X) * 100 + sizeof(Y) * 10 + sizeof(Z);
}
template <class P, class Q>
template <class... R>
int S<P, Q>::count(R... r) {
  return sizeof...(R) * 10 + sizeof(P);
}
template <class P, class Q>
int S<P, Q>::sizes() const {
  return sizeof(P) * 10 + sizeof(Q);
}
template <class P, class Q>
int S<P, Q>::total = sizeof(P) + sizeof(Q);
template <class P, class Q>
int S<P, Q>::In::g(Q q) {
  P p = 3;
  return p + q + sizeof(Q);
}

template <class T>
struct S<T, char*> {
  int f(T);
};
template <class U>
int S<U, char*>::f(U u) {
  U k = u;
  return k + sizeof(U);
}
template <int... N>
struct Seq {
  int sum();
};
template <int... M>
int Seq<M...>::sum() {
  return (M + ... + 0);
}

// a substitution that fails within a braced initializer
struct One {
  int a;
};
template <class T>
auto braces(int) -> decltype(T{1, 2}) {
  return T{};
}
template <class T>
int braces(long) {
  return 5;
}

// a class of the file, not another's member of its name
struct Item {
  int v;
};
struct Box {
  struct Item {
    int w;
  };
};
int items(Item* p) {
  struct L {
    int get(Item* q) {
      Item* r = q;
      return r->v;
    }
  };
  auto add = [&](const Item& a, Item* b) __attribute__((noinline)) -> int { return a.v + b->v; };
  auto twice = [&](auto& self, int n) -> int {
    Item i{n};
    return n ? add(i, p) + self(self, n - 1) : 0;
  };
  return L().get(p) + twice(twice, 2);
}

int main() {
  {
    S<char, short> s(1, 2);
    I(s.mix(3));
    I(s.count(1, 2, 3));
    I(s.sizes());
    I((S<char, short>::total));
    S<short, int> t(7);
    I(t.a + t.b);
    S<char, int>::In i{2};
    I(i.g(5));
  }
  NL;
  I((S<short, char*>().f(4)));
  I((Seq<1, 2, 3>().sum()));
  I(braces<One>(0));
  NL;
  Item it{7};
  I(items(&it));
  NL;
}
