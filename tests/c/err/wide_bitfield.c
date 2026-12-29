// error: a bit-field of __int128 is not supported yet
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct A {
  __int128 a : 20;
};
