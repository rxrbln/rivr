// error: redefinition of 'a'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int a) {
  int a;
  return a;
}
