// flags: -std=c++20
// error: no matching function for call to 'S'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an object of a class without a default constructor needs an initializer
struct S {
  int v;
  S(int x, int y) : v(x + y) {}
};
int main() {
  S s;
  return s.v;
}
