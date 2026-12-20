// error: bit-field in inline assembly operand
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S {
  unsigned a : 3;
};
int main(void) {
  struct S s = {1};
  __asm__("" : "=r"(s.a));
  return 0;
}
