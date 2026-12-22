// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct A { int a; };
struct B : A {};
struct C : A {};
struct D : B, C {};
int main() {
  D d;
  A* p = &d;  // error: 'D' has more than one base class 'A'
}
