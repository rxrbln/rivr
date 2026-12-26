// long double in names: g where the ABI had one of 64 bits before, else e
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 arm64 rv64 rv32 mips64 sparc64 ppc ppc64 ppc64be alpha sparc ppc-macos
#include "tests/c/rt.h"

int half(long double x) { return (int)(x / 2); }

#if defined(__powerpc__) || defined(__alpha__) || (defined(__sparc__) && !defined(__arch64__))
extern "C" int _Z4halfg(long double x);
#define half _Z4halfg
#else
extern "C" int _Z4halfe(long double x);
#define half _Z4halfe
#endif

int main() {
  I(half(7.0L));
  NL;
  return 0;
}
