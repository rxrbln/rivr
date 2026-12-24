// error: 'x' is a member of 'B', an inaccessible base class of 'D'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a public member of a private base class
struct B {
  int x;
};
class D : B {};
int main() {
  D d;
  return d.x;
}
