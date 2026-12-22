// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: template arguments deduced from the one function of a set that matches
// flags: -std=c++17
#include "tests/c/rt.h"

int f(int) { return 1; }
int f(char*) { return 2; }
struct C {
  int m(int) const { return 3; }
  int m(int) { return 4; }
  long m(long) { return 5; }
  static int s(int) { return 6; }
  static int s(char) { return 7; }
};

template <class R>
int fn(R (*p)(int)) { return p(0); }
template <class T>
int cm(T o, int (T::*p)(int) const) { return (o.*p)(0); }
template <class R, class T>
int mm(R (T::*p)(int)) {
  T o;
  return (o.*p)(0);
}
template <class A>
A arg(long (C::*)(A)) { return A(8); }

int main() {
  I(fn(f));
  I(fn(&f));
  I(cm(C(), &C::m));
  I(mm(&C::m));
  I(fn(C::s));
  I(arg(&C::m));
  NL;
}
