// error: 'regparm' is only supported on functions
// only: i386
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int (*p)(int) __attribute__((regparm(1)));
int main(void) { return p(0); }
