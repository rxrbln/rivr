// flags: -std=c++20
// error: array bounds differ in 'auto' deduction
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
void mismatch() {
  int a[2][3];
  auto (*p)[4] = a;
}
