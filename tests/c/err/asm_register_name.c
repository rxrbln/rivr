// only: rv64 rv32
// error: not a register of the operand's class in inline assembly
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
void f(void) { asm("mv x0x8, a0"); }
