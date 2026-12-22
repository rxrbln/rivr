// An assembler name after the first use of the function
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: 'f' is named 'ff' too late
int f(int);
int g(int x) { return f(x); }
int f(int) __asm__("ff");
