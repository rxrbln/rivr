// not-on: avr
// error: duplicate tied operand for output 0
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int main(void) {
  int o = 0, a = 1, b = 2;
  __asm__("" : "=r"(o) : "0"(a), "0"(b));
  return 0;
}
