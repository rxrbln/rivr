// flags: -std=c++20
// error: use of deleted function 'T'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: nor has a class with such a member one
struct S {
  int v;
  S(int x, int y) : v(x + y) {}
};
struct T {
  S s;
};
int main() {
  T t;
  return t.s.v;
}
