// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin x86-64-windows i386-windows i386-dos ppc-macos m68k-amigaos
/* calls that pass nothing for '...': as direct and tail calls the callee still saves its registers */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#include <stdarg.h>

__attribute__((noinline)) static long sum(long n, ...) {
  va_list ap;
  long r = n + 1;
  va_start(ap, n);
  while (n--)
    r += va_arg(ap, long);
  va_end(ap);
  return r;
}
__attribute__((noinline)) static long tail(long a) { return sum(a & 0); }

int main(void) {
  puti((int)tail(30));
  puti((int)sum(0));
  puti((int)sum(1, 5L));
  putstr("\n");
  return 0;
}
