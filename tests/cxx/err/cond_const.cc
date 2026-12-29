// error: the operands are
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct Base {
  int a;
};
struct Derived : Base {};
int f(const Derived& d, Base& b, bool c) { return (c ? d : b).a; }
int main() { return 0; }
