// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: _Float16 parameters and results are not supported yet
extern _Float16 half(_Float16 x);  // Apple's math.h declares such
_Float16 v;
int above(void) { return v > 1; }
void call(void) { v = half(v); }
