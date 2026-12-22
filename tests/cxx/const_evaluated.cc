// rivr C++ test: whether an evaluation is a constant one is decided by its context
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++20
#include "tests/c/rt.h"

constexpr int f(int x) { return __builtin_is_constant_evaluated() ? x : -x; }
constexpr int g(int x) {
  if (__builtin_is_constant_evaluated())
    return f(x) + 1;
  return f(x) - 1;
}
constexpr int h(int x) {
  if (!__builtin_is_constant_evaluated() && x > 2)
    return x * 10;
  return x;
}
template <int N>
int targ() {
  return N;
}
struct S {
  char a[f(6)];
  static const int c = f(7);
};
int stat = f(8);
const int cs = g(9);
int dyn = f(stat);

int main() {
  int plain = f(3), v = 4;
  const int c = f(3), r = f(v);
  constexpr int k = g(3);
  static int s = f(5);
  int arr[f(2)];
  static_assert(f(1) == 1);
  I(plain);
  I(c);
  I(r);
  I(k);
  I(s);
  I(sizeof arr / sizeof *arr);
  NL;
  I(targ<g(4)>());
  I(sizeof(S));
  I(S::c);
  I(stat);
  I(cs);
  I(dyn);
  I(g(5));
  NL;
  I(h(5));
  if constexpr (f(1) > 0)
    I(1);
  switch (v) {
  case f(4): I(2); break;
  default: I(3);
  }
  NL;
}
