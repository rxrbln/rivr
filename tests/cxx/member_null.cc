// rivr C++ test: null pointers to members (Itanium C++ ABI 2.3)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

struct S {
  int a, b;
  int f() { return 1; }
};
struct H {
  int x;
  int S::* m;
};
int S::* g;
H gh, ga[2] = {{1}}, gb{2};
static int S::* const arr[3] = {&S::b};
int (S::*gf)();
void f(int S::* p) { I(p == nullptr); }

struct C {
  int v;
  int operator->*(int k) { return v * k; }
};

int main() {
  int S::* q = &S::a;
  I(q != nullptr);
  I(!q);
  I(q ? 1 : 0);
  q = nullptr;
  I(q == nullptr);
  I(!!q);
  I(q == &S::a);
  NL;
  f(nullptr);
  f(0);
  f(&S::a);
  f(&S::b);
  int (S::*m)() = nullptr;
  I(m == nullptr);
  m = &S::f;
  I(m != nullptr);
  I(!gf);
  NL;
  I(!g && !gh.m && !ga[0].m && !ga[1].m && !gb.m);
  I(!arr[0]);
  I(!arr[2]);
  H l{}, l2 = {3}, la[3] = {};
  I(!l.m && !l2.m && !la[2].m);
  I((new H())->m == nullptr);
  I(!H().m);
  NL;
  C c{5};
  I(c->*3);
  I(nullptr == 0);
  NL;
  return 0;
}
