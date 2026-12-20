// error: assignment to read-only variable
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S {
  unsigned a : 3;
};
int main(void) {
  const struct S s = {1};
  s.a = 2;
  return 0;
}
