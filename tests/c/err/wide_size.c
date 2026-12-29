// error: the constant does not fit 64 bits
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
char a[((__int128)1 << 64) + 1];
