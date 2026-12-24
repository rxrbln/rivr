// error: the width of a _BitInt is 1 to 64
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c23
_BitInt(65) x;
int main() { return 0; }
