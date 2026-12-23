// error: 'x' is a private member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a private data member in a derived class
class A {
  int x;
};
class B : public A {
  int f();
};
int B::f() { return x; }
int main() {}
