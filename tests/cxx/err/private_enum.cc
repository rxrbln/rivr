// error: 'One' is a private member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a private enumerator outside of its class
class A {
  enum { One = 1 };
};
int main() { return A::One; }
