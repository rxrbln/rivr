// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: static members of class templates: which are initialized, members of specializations
#include "tests/c/rt.h"

static int ran[16];
int g(int i) {
  ran[i]++;
  return i;
}
struct R {
  int v;
  R(int i) : v(g(i)) {}
  ~R() { v = 0; }
};
template <class T>
struct S {
  static int used, unused;
  static R obj, unusedObj;
  inline static R in{3};
  struct N {
    static int z;
  };
};
template <class T>
int S<T>::used = g(1);
template <class T>
int S<T>::unused = g(2);
template <class T>
R S<T>::obj(4);
template <class T>
R S<T>::unusedObj(5);
template <class T>
int S<T>::N::z = g(6);

S<int> s;
S<int>::N n;

// all of one instantiated explicitly
template <class T>
struct E {
  static int a;
  struct N {
    static int z;
  };
};
template <class T>
int E<T>::a = g(7);
template <class T>
int E<T>::N::z = g(8);
template struct E<int>;
E<long> unusedInst;

// those of specializations are variables as others
template <>
struct S<long> {
  static int x;
  template <class U>
  int t(U);
  template <class U>
  struct Q;
};
int S<long>::x = g(9);
template <class U>
int S<long>::t(U) {
  return sizeof(U);
}
template <class U>
struct S<long>::Q {
  int q = 6;
};
template <>
R S<short>::unusedObj(10);

int main() {
  I(s.used);
  I(S<int>::obj.v);
  I(S<int>::in.v);
  NL;
  for (int r : ran)
    I(r);
  NL;
  I(S<long>().t('a'));
  I(S<long>::Q<int>().q);
  I(S<long>::x);
  NL;
}
