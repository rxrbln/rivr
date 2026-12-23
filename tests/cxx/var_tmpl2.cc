// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "var_tmpl.h"

void bump() {
  shared<int> += 10;
  inlined<short> ++;
}
int* address() { return &shared<int>; }
