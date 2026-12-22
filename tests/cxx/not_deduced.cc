// rivr C++ test: an argument is converted to a parameter's type that deduces nothing
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

template <class T>
struct Id {
  using type = T;
};
template <class T>
using IdT = typename Id<T>::type;
template <class T>
using Same = T;
template <class T>
struct View {
  T v;
};
struct Str {
  int n;
  operator View<int>() const { return {n * 10}; }
};

template <class T>
int plain(T, IdT<T> x) { return (int)sizeof(x); }
template <class T>
int inArg(View<IdT<T>> v, T t) { return v.v + t; }
template <class T>
int qualified(typename Id<T>::type a, T b) { return a + b; }
template <class T>
int viaAlias(View<Same<T>> v) { return v.v; }
template <class T>
int sized(char (&)[sizeof(T)], T) { return sizeof(T); }

// of two templates the one that deduces both parameters is more specialized
template <class T>
int eq(View<T>, IdT<View<T>>) { return 1; }
template <class T>
int eq(View<T>, View<T>) { return 2; }
template <class T>
int eq(IdT<View<T>>, View<T>) { return 3; }

int main() {
  char four[4];
  I(plain(1LL, 2));
  I(plain('a', 2));
  I(inArg(Str{4}, 2));
  I(inArg(View<int>{5}, 3));
  I(qualified(2.5, 3));
  I(viaAlias(View<int>{7}));
  I(sized(four, 1));
  I(eq(View<int>{1}, View<int>{2}));
  I(eq(View<int>{1}, Str{2}));
  I(eq(Str{2}, View<int>{1}));
  NL;
}
