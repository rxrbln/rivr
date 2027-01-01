// error: has to be constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
unsigned __int128 next_value(void);
struct Wide {
  unsigned __int128 value;
};
struct Wide object = {next_value()};
