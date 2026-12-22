// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: [[no_unique_address]] members are initialized and copied without their neighbours
// flags: -std=c++17
#include "tests/c/rt.h"

struct E {};
struct Head {
  int i;
  [[no_unique_address]] E e;
  Head(E x) : i(7), e(x) {}
};
struct Set {
  [[no_unique_address]] E e;
  int i;
  Set(E x) : i(7) { e = x; }
};
template <class H>
struct Box {
  [[no_unique_address]] H h;
  Box(const H& x) : h(x) {}
  template <class U>
  Box(U&& u) : h((U&&)u) {}
};
struct Int {
  int i;
  Int(int v) : i(v) {}
};
struct Copy : Int, Box<E> {
  Copy(E x) : Int(8), Box<E>(x) {}
};
struct Move : Int, Box<E> {
  Move(E x) : Int(9), Box<E>((E&&)x) {}
};
struct Base : Int, E {
  Base(E x) : Int(6), E(x) {}
  void set(E x) { (E&)* this = x; }
};
struct Dflt {
  int i = 5;
  [[no_unique_address]] E e = E();
};

int main() {
  E e;
  Head h(e);
  I(h.i);
  Set s(e);
  I(s.i);
  Copy c(e);
  I(c.i);
  Move m(e);
  I(m.i);
  Base b(e);
  b.set(e);
  I(b.i);
  Dflt d;
  I(d.i);
  Head h2 = h;
  I(h2.i);
  NL;
  return 0;
}
