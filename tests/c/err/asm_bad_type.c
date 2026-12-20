// error: scalar word-sized operand required for inline assembly constraint
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S {
  int a, b, c;
};
int main(void) {
  struct S s = {1, 2, 3};
  __asm__("" : "=r"(s));
  return 0;
}
