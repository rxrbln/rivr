// error: a jump into the scope of a variable-length type
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int n) {
  goto in;
  int a[n];
in:
  return a[0];
}
