// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S { int a : 3, b : 5; };
int main() {
  S s{1, 2};
  auto& [x, y] = s;
  int& r = y;  // error: cannot bind non-const reference to bit-field
}
