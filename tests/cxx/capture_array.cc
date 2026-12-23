// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: lambdas capture arrays by copy
// flags: -std=c++17
#include "tests/c/rt.h"

struct S {
  int v;
  S(int x = 0) : v(x) {}
  S(const S& o) : v(o.v + 1) {}
  ~S() { I(-v); }
};
template <class F>
void call(const F& f) { f(); }
template <class F>
struct Holder {
  F f;
  int g() { return f(); }
};
template <class F>
Holder<F> hold(F f) { return {f}; }

int main() {
  char s[32] = "a name in a buffer";
  auto f = [s] { putstr(s); };
  s[0] = 'x';
  f();
  call(f);
  call([s] { putstr(s + 2); });
  NL;
  int m[3][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}};
  double d[2] = {1.5, 2.5};
  auto g = [=] { return m[0][0] + m[1][3] + m[2][2] + (int)(d[1] * 2); };
  m[1][3] = 0;
  I(g());
  auto h = hold([m, k = 3]() mutable { return m[0][3]++ + k; });
  I(h.g());
  I(h.g());
  auto n = [g, d] { return g() + (int)d[0]; };
  I(n());
  NL;
  {
    S a[2] = {1, 5};
    auto c = [a] { return a[0].v * 10 + a[1].v; };
    I(c());
  }
  NL;
}
