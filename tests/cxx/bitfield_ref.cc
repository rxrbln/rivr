// structured bindings name bit-fields, references to const and copies are apart from them
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

enum class E : unsigned char { x,
                               y,
                               z };
struct S {
  unsigned a : 3, b : 5;
  int c : 9;
  E e : 2;
  int d;
  int& r;
};
const int* keep(const int& x) {
  static int v;
  v = x;
  return &v;
}
struct H {
  const int& r;
  int v;
  H(const int& x) : r(x), v(r) {}
};
template <class T>
int twice(const T& x) {
  return x * 2;
}

int main() {
  int o = 1;
  S s{1, 2, -3, E::y, 4, o};
  auto& [a, b, c, e, d, r] = s;
  a = 5, b = 17, c = -7, d = 9, e = E::z, r = 3;
  I(s.a), I(s.b), I(s.c), I(s.d), I(s.e), I(o);
  const auto& [p, q, t, u, v, w] = s;
  s.b = 3, w = 11;
  I(p), I(q), I(t), I(v), I(u == E::z), I(o);
  putstr("\n");
  const int& k = s.c;
  s.c = 99;
  I(k), I(s.c), I(H(s.c).v), I(*keep(c)), I(twice(s.a));
  int&& m = static_cast<S&&>(s).c;
  m++;
  I(m), I(s.c);
  auto f = [=] { return a + b; };
  s.a = 0;
  I(f());
  putstr("\n");
  S arr[2]{{1, 1, 1, E::x, 1, o}, {2, 2, 2, E::y, 2, o}};
  for (auto& [a, b, c, e, d, r] : arr)
    c += a + b, d = c;
  I(arr[0].c), I(arr[1].c), I(arr[1].d);
  auto [x, y, z, ze, zd, zr] = s;
  x = 7, y++;
  I(x), I(y), I(s.a), I(s.b);
  a |= 6, b++, --c;
  I(s.a), I(s.b), I(s.c);
  putstr("\n");
}
