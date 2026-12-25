// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin x86-64-windows i386-windows i386-dos ppc-macos m68k-amigaos
/* a variadic function's variables keep their values: the save area of the registers is a stack
   slot as well */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>
#include "rt.h"

struct S { int v; };

__attribute__((noinline)) static struct S mk(int k) { return (struct S){k}; }
__attribute__((noinline)) static struct S add(struct S a, struct S b) { return (struct S){a.v + b.v}; }

__attribute__((noinline)) static int sum(int n, ...) {
  va_list ap;
  int r = 0;
  va_start(ap, n);
  for (int i = 0; i < n; i++) {
    struct S s = add(mk(va_arg(ap, int)), mk(1));
    if (i & 1)
      r++;
    r = r * 10 + s.v;
  }
  va_end(ap);
  return r;
}

int main(void) {
  I(sum(3, 1, 5, 2));
  putstr("\n");
  return 0;
}
