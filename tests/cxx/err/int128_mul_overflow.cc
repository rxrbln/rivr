// error: has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
using S = __int128;
static_assert(((S)1 << 64) * ((S)1 << 63) < 0, "signed multiplication overflow");
