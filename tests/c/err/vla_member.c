// error: the member 'a' has a type of variable length
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int n) {
  struct {
    char a[n];
    int b;
  } s;
  return sizeof s;
}
