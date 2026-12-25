// rivr C++ test: virtual functions with '...' pass variadic calling-convention info
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin
#include <stdarg.h>
#include "tests/c/rt.h"

struct Base {
  int bias;
  Base(int b) : bias(b) {}
  virtual ~Base() {}
  virtual int sum(int n, ...) {
    va_list ap;
    va_start(ap, n);
    double total = bias;
    for (int i = 0; i < n; i++)
      total += va_arg(ap, double);
    va_end(ap);
    return (int)(total * 10.0 + 0.5);
  }
};

struct Scaled : Base {
  int mul;
  Scaled(int b, int m) : Base(b), mul(m) {}
  int sum(int n, ...) override {
    va_list ap;
    va_start(ap, n);
    double total = bias;
    for (int i = 0; i < n; i++)
      total += va_arg(ap, double) * mul;
    va_end(ap);
    return (int)(total * 10.0 + 0.5);
  }
};

__attribute__((noinline)) int callVirt(Base* p) {
  return p->sum(3, 1.5, 2.25, 0.75) + p->sum(0);
}

int main() {
  Base b(1);
  Scaled s(2, 2);
  I(callVirt(&b)), I(callVirt(&s)), NL;
  return 0;
}
