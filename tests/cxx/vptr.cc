// a null test joins the vtable pointer's load with the store of its constructor
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct A {
  virtual int f() { return 1; }
};
struct B : A {
  int c = 3;
  int f() override { return c; }
};
struct W {
  long pad;
  B b;
};
int main() {
  W w;
  W* pw = &w;
  A* p = pw ? &pw->b : nullptr;
  I(p->f());
  NL;
}
