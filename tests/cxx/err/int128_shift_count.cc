// error: has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
using U = unsigned __int128;
static_assert((U(1) << 128) == 1, "shift exceeds the type width");
