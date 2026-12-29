// not-on: avr avr32 bfin i860 hppa64 bpf bpfeb
// modes: base soft pic obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a block of thread-local variables smaller than a word, addresses passed on by a tail call */
#include "rt.h"

_Thread_local char t = 5, u = 6;
typedef int F(char*, char*, int, int);

__attribute__((noinline)) static int f(char* a, char* b, int c, int d) { return *a * 100 + *b * 10 + c + d; }
F* volatile vp = f;
__attribute__((noinline)) static int g(int x, int y, F* p) { return p(&t, &u, x * y * x + y * y, y * 7); }

int main(void) {
  for (int i = 0; i < 3; i++)
    I(g(i, i + 1, vp)), t++;
  NL;
  return 0;
}
