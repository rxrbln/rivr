// error: the switch jumps into the scope of a variable-length type
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int n) {
  switch (n) {
  case 1:;
    int a[n];
  case 2: return a[0];
  }
  return 0;
}
