// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: duplicate macro parameter 'a'
#define F(a, a) (a)
int main(void) { return F(1, 2); }
