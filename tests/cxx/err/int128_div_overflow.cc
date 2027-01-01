// error: has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
using S = __int128;
using U = unsigned __int128;
constexpr S minimum = (S)((U)1 << 127);
static_assert(minimum / -1 == minimum, "signed division overflow");
