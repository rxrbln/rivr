// error: global register variables are not supported
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
register unsigned long sp __asm__("rsp");
unsigned long f(void) { return sp; }
