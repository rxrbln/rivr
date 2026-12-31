// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// A converting move transfers ownership once, even across different specializations.
#include "tests/c/rt.h"

struct Base {
  int value;
};
struct Derived : Base {};
static int drops;
template <class T>
struct Owner {
  T* p;
  explicit Owner(T* q) : p(q) {}
  Owner(const Owner&) = delete;
  template <class U>
  Owner(Owner<U>&& other) : p(other.p) { other.p = nullptr; }
  ~Owner() {
    if (p)
      ++drops;
  }
};
Owner<Base> make(Derived* p) {
  Owner<Derived> local(p);
  return local;
}
Owner<Base> pass(Owner<Derived> arg) { return arg; }

struct Source {};
struct Result {
  int which;
  Result(Source&) : which(1) {}
  Result(Source&&) : which(2) {}
};
Result fromLocal() {
  Source s;
  return s;
}
Result fromRef(Source& s) { return s; }
Result fromPtr(Source* p) { return *p; }
struct Fallback {
  int which;
  Fallback(Source&) : which(3) {}
};
Fallback fallback() {
  Source s;
  return s;
}

int main() {
  Derived d;
  d.value = 7;
  {
    Owner<Base> a = make(&d);
    Owner<Base> b = pass(Owner<Derived>(&d));
    I(a.p->value), I(b.p->value), I(drops);
  }
  Source s;
  I(drops), I(fromLocal().which), I(fromRef(s).which), I(fromPtr(&s).which), I(fallback().which), putstr("ok"), NL;
  return 0;
}
