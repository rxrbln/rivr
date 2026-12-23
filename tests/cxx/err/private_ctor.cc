// error: 'A' is a private member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an object by a private constructor
class A {
  A();
  friend struct Maker;
};
int main() { A a; }
