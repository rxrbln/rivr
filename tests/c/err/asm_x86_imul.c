// only: x86-64 x32 i386
// error: unsupported operands
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int x) {
  asm("imul $2,$3,%0" : "+r"(x));
  return x;
}
