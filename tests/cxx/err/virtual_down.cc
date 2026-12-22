// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct A { int a; };
struct B : virtual A {};
int main() {
  B b;
  A* p = &b;
  return ((B*)p)->a;  // error: cannot cast from the virtual base class 'A' to 'B'
}
