// error: has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
using S = __int128;
constexpr S least = (S)((unsigned __int128)1 << 127);
static_assert((long long)(least - 1) + 2 == 1, "no constant after a conversion and a sum either");
