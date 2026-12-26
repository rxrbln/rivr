// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: avr
// error: long double is not supported yet
_Static_assert(sizeof(__builtin_frexpl(1.0, (int*)0)) == sizeof(long double), "frexpl result");
void f(int* exp) { __builtin_frexpl(1.0, exp); }
