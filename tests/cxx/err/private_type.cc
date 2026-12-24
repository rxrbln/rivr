// error: 'T' is a private member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a private type outside of its class
class A {
  typedef int T;
};
int main() { A::T x = 0; }
