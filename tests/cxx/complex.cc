// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: GNU _Complex in C++: initialization, conversions, overloads
#include "tests/c/rt.h"

typedef __complex__ float CF;
typedef __complex__ double CD;
struct C {
  CD v;
  constexpr C(CD z) : v(z) {}
  constexpr C(double r = 0, double i = 0) : v{r, i} {}
  constexpr explicit C(CF z) : v(z) {}
  double re() const { return __real__ v; }
  double im() const { return __imag__ v; }
  C& operator+=(const C& o) {
    v += o.v;
    return *this;
  }
  template <class T>
  C& operator*=(const T& t) {
    v *= t;
    return *this;
  }
};
struct F {
  CF v;
  F(const C& c) : v(c.v) {}
};
#define P(z) I((int)(10 * __real__(z))), I((int)(10 * __imag__(z)))
int k(CD) { return 1; }
int k(CF) { return 2; }
int k(double) { return 3; }
int only(CD) { return 1; }

int main() {
  C a(1, 2), b(3);
  a += b;
  P(a.v);
  a *= 2.0;
  P(a.v);
  CF f = 1.5f;
  __imag__ f = 2;
  P(C(f).v);
  P(F(a).v), NL;
  I(k(f)), I(k(a.v)), I(k(1.0)), I(k(1)), I(only(1)), NL;
  CD z = a.v * b.v, w[2] = {{1, 2}, 3}, u{};
  z = -z;
  z /= 2;
  P(z), P(~z), P(w[0]), P(w[1]), P(u), I(z == a.v), I(z != a.v), NL;
  z = CD{1, 9};
  P(z), P(C{z}.v), NL;
}
