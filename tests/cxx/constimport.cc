// only: x86-64-windows i386-windows
// with: tests/cxx/constimport.rv
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a constant's initializer that calls a DLL's function: no constant expression, no error */
#include "tests/c/rt.h"
extern "C" int third(int);
int main() {
  const int a = third(21);
  static const int b = third(12);
  I(a), I(b), NL;
  return 0;
}
