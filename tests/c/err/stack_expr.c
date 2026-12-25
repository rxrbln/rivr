// error: expression too long
// stack: 1024
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#define X10(x) x x x x x x x x x x
#define G , g(x)
int g(int);
int f(int x) { return x X10(X10(X10(X10(G)))); }
