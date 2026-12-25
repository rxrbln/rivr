// aggregates with empty members and members without tail padding, by lists
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct E {};
struct G {
  int v;
};
struct Pad {
  long long a;
  char b;
  Pad() = default;
};
struct F {
  [[no_unique_address]] E e;
  int k;
};
struct H {
  int k;
  [[no_unique_address]] E e;
};
struct M {
  [[no_unique_address]] G g;
  [[no_unique_address]] E e;
  char c;
};
struct P {
  [[no_unique_address]] Pad p;
  char c;
};
struct B : E {
  int k;
};
struct Con {
  int a;
  char b;
  constexpr Con(int x) : a(x), b(4) {}
};
struct Q {
  [[no_unique_address]] Con p;
  [[no_unique_address]] E e;
  char c;
};
constexpr Con con{8};
constexpr E none{};
constexpr Q q{con, none, 3};
static_assert(q.p.a == 8 && q.c == 3);
int calls;
E made() {
  calls++;
  return E();
}

int main() {
  E e;
  F a{e, 3}, b{{}, 4}, c = {.e = {}, .k = 5}, arr[2] = {{{}, 1}, {e, 2}};
  static F s{{}, 9};
  constexpr F k{{}, 8};
  H h{6, e};
  G g{7};
  M m{{7}, {}, 8}, n{g, e, 9};
  Pad pad;
  pad.a = 10, pad.b = 11;
  P p{pad, 12};
  I(a.k), I(b.k), I(c.k), I(arr[1].k), I(s.k), I(k.k), I(h.k), NL;
  I(m.g.v), I(m.c), I(n.g.v), I(n.c), I(p.p.a), I(p.p.b), I(p.c), NL;
  F x{made(), 1};
  B y{made(), 2};
  Q z{con, made(), 6};
  I(x.k), I(y.k), I(z.p.b), I(z.c), I(calls), NL;
}
