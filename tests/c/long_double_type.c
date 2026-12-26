// long double stays its own type, also where it has double's size
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 i386 arm mips sh4 hppa hppa64 ia64 bfin i860 ppc m68k x86-64-windows
#include "rt.h"

#define IS(x) _Static_assert(_Generic((x), long double: 1, default: 0), #x)

long double k;

IS(-k);
IS(k * k);
IS(k + 1);
IS(k + 1.0);
IS(1.0 - k);
IS(1.0f / k);
IS(1 ? 1.0 : k);

int main(void) {
  I(sizeof k >= sizeof 1.0);
  NL;
  return 0;
}
