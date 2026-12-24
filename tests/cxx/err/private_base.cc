// error: 'B' is an inaccessible base class of 'D'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a conversion to a private base class
struct B {
  int x;
};
class D : B {};
int main() {
  D d;
  B* b = &d;
}
