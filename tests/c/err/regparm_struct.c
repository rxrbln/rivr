// error: structures of a 'regparm' function are not supported yet
// only: i386
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S { int x; };
__attribute__((regparm(1))) int f(struct S s) { return s.x; }
int main(void) { return f((struct S){0}); }
