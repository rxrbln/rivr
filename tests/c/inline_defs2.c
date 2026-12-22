// rivr - the second file of inline_defs.c
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
inline int only(int x) { return x + 1; }
inline int both(int x) { return x + 2; }
extern int both(int x);
int here(int x);
int other(int x) { return only(x) + both(x) * 10 + here(x) * 100; }
