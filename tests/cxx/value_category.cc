// rivr C++ test: constness and value category of object expressions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct Q {
  int f() & { return 1; }
  int f() const& { return 2; }
  int f() && { return 3; }
  int f() const&& { return 4; }
};
const Q make() { return Q(); }
struct D {};
int k(D&) { return 1; }
int k(const D&) { return 2; }
int k(D&&) { return 3; }
int k(const D&&) { return 4; }
struct H {
  Q r;
  const Q c{};
};
H holder() { return H(); }
template <class T>
struct Lv {
  enum { v = 0 };
};
template <class T>
struct Lv<T&> {
  enum { v = 1 };
};
template <class T>
int lv(T&&) {
  return Lv<T>::v;
}

int main() {
  Q r;
  const Q cr{};
  I(r.f());
  I(cr.f());
  I(Q().f());
  I(make().f());
  I(((const Q&&)r).f());
  I(((Q&&)r).f());
  I(((const Q&)r).f());
  I(static_cast<const Q&>(r).f());
  I(holder().r.f());
  I(holder().c.f());
  NL;
  D d;
  const D cd{};
  I(k(d));
  I(k(cd));
  I(k(D()));
  I(k((D&&)d));
  I(k((const D&&)d));
  I(k(static_cast<D&&>(d)));
  NL;
  int i = 3;
  const int c = 1;
  I(lv(i));
  I(lv(c));
  I(lv(i + 1));
  I(lv((int&&)i));
  // a cast to a reference to another type makes a temporary
  I((int)((const double&)i / 2 * 10));
  (int&)i = 5;
  I(i);
  NL;
  return 0;
}
