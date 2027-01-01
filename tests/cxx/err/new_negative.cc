// error: the array of 'new' is too large
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
char* bad() { return new char[-5]; }
