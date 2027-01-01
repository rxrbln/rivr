// error: has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
using S = __int128;
constexpr S most = (S)(~(unsigned __int128)0 >> 1);
static_assert(most + 1 < 0, "signed addition overflow");
