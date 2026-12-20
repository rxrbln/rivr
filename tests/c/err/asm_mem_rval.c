// error: memory operand in inline assembly must be an lvalue
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int main(void) {
  __asm__("" : : "m"(1 + 2));
  return 0;
}
