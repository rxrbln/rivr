// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct Range {
  int first, last;
};

struct S {
  int v;
  S(int a) : v(a) { I(a); }
};
