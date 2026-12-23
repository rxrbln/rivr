// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: defaulted copies and comparisons of empty classes, arrays and bit-fields
// flags: -std=c++20
#include "tests/c/rt.h"

struct Empty {
  Empty() {}
  Empty(const Empty&) { putstr("copy "); }
  Empty(Empty&&) { putstr("move "); }
  Empty& operator=(const Empty&) {
    putstr("copy= ");
    return *this;
  }
  Empty& operator=(Empty&&) {
    putstr("move= ");
    return *this;
  }
  bool operator==(const Empty&) const {
    putstr("eq ");
    return true;
  }
};
struct Based : Empty {
  int x = 1;
  bool operator==(const Based&) const = default;
};
struct Holds {
  int y = 2;
  Empty e, a[2];
  [[no_unique_address]] Empty n;
  bool operator==(const Holds&) const = default;
};
struct Arr {
  int a[3] = {1, 2, 3};
  bool operator==(const Arr&) const = default;
};
struct Bits {
  unsigned a : 3, b : 5;
  int : 0;
  int c : 7;
  bool operator==(const Bits&) const = default;
};
struct Part {
  int v, ignored;
  bool operator==(const Part& o) const { return v == o.v; }
};
struct Nested {
  Part p[2][3];
  long big[20];
  bool operator==(const Nested&) const = default;
};
struct Friend {
  int a;
  double d;
  friend bool operator==(const Friend&, const Friend&) = default;
};
template <class T>
struct Two {
  T t[2];
  constexpr bool operator==(const Two&) const = default;
};
static_assert(Two<int>{1, 2} == Two<int>{1, 2});
static_assert(Two<int>{1, 2} != Two<int>{1, 3});

int main() {
  Based d;
  Based d2(d);
  Based d3(static_cast<Based&&>(d));
  d2 = d3;
  d2 = static_cast<Based&&>(d3);
  I(d2 == d);
  NL;
  Holds m;
  Holds m2(m);
  m2 = m;
  I(m2 == m);
  m2.y = 1;
  I(m2 == m);
  NL;
  Arr x, y;
  I(x == y);
  y.a[2] = 4;
  I(x == y);
  I(x != y);
  Bits b1, b2;
  for (unsigned i = 0; i < sizeof b1; i++) {
    ((unsigned char*)&b1)[i] = 0xff;
    ((unsigned char*)&b2)[i] = 0;
  }
  b1.a = b2.a = 3;
  b1.b = b2.b = 9;
  b1.c = b2.c = -3;
  I(b1 == b2);
  b2.b = 8;
  I(b1 == b2);
  NL;
  Nested a{}, c{};
  a.p[1][2].ignored = 5;
  I(a == c);
  a.p[1][2].v = 5;
  I(a == c);
  a = c;
  a.big[19] = 1;
  I(a == c);
  Friend f{1, 2}, g = f;
  I(f == g);
  g.d = 3;
  I(f == g);
  Two<Arr> k, l;
  I(k == l);
  NL;
}
