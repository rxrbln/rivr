// error: the type U is incomplete here
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct U;
int main(void) {
  int x = 0;
  struct U* p = 0;
  __atomic_load(&x, p, 5);
  return 0;
}
