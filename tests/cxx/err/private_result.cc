// error: 'T' is a private member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a private type as the result of a function that is no member
class A {
  typedef int T;
};
A::T f() { return 0; }
int main() {}
