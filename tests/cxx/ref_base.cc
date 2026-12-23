// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a reference to a base binds to the temporary's base, no copy of it
#include "tests/c/rt.h"

struct Other {
  int m = 2;
};
struct Base {
  int b = 1;
  Base() {}
  Base(const Base& o) : b(o.b) { I(-1); }
  virtual int f() const { return 1; }
  virtual ~Base() { I(100); }
};
struct Derived : Other, Base {
  int v;
  Derived(int x) : v(x) {}
  Derived(const Derived& o) : Other(o), Base(o), v(o.v) { I(-2); }
  int f() const override { return v; }
  ~Derived() { I(200 + v); }
};
int byConst(const Base& b) { return b.f() + b.b; }
int byRvalue(Base&& b) { return b.f(); }
int other(const Other& x) { return x.m; }
Derived make() { return Derived(9); }

int main() {
  I(byConst(Derived(7)));
  NL;
  I(byRvalue(Derived(8)));
  NL;
  I(byConst(make()));
  NL;
  I(other(make()));
  NL;
  Derived d(3);
  I(byConst(d));
  I(byRvalue(static_cast<Derived&&>(d)));
  NL;
  const Base& k = Derived(5);
  Base&& q = make();
  I(k.f() + q.f());
  NL;
}
