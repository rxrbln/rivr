// error: the address of the 'regparm' function 'f' is not supported yet
// only: i386
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
__attribute__((regparm(1))) int f(int x) { return x; }
int (*p)(int) = f;
int main(void) { return p(0); }
