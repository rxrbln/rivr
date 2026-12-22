// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: named specializations are defined, templates specialized by their result type
// flags: -std=c++17
#include "tests/c/rt.h"

typedef int (*Fn)(int);
template <class T>
int plus(int x) { return x + (int)sizeof(T); }

struct Two {
  Fn f[2];
  Two() : f{&plus<char>, plus<int>} {}
};
struct One {
  Fn f;
  One() : f(&plus<short>) {}
};
template <class... T>
struct Pack {
  Fn f[sizeof...(T)];
  Pack() : f{&plus<T>...} {}
};
template <class... T>
int local(int i) {
  Fn f[] = {&plus<T>...};
  return f[i](0);
}

template <class C>
struct Sep {
  int n;
};
struct Loc {};
template <class C>
auto sep(Loc) -> Sep<C> { return {1}; }
template <>
auto sep(Loc) -> Sep<wchar_t> { return {2}; }
template <class T>
T make() { return T(5); }
template <>
long make() { return 6; }
template <class T>
T conv(int x) { return T(x) / 2; }

int main() {
  Two t;
  I(t.f[0](0) * 10 + t.f[1](0));
  I(One().f(0));
  Pack<char, double> p;
  I(p.f[0](0) * 10 + p.f[1](0));
  I((local<char, short, int>(1)));
  I(sep<char>(Loc()).n * 10 + sep<wchar_t>(Loc()).n);
  I(make<int>() * 10 + (int)make<long>());
  double (*d)(int) = conv;
  int (*i)(int) = conv;
  I(d(3) * 10 + i(3));
  NL;
  return 0;
}
