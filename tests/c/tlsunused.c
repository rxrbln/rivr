// not-on: avr avr32 bfin i860 hppa64 bpf bpfeb
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* thread-local variables that nothing reads: no such segment, the program starts without */
#include "rt.h"

_Thread_local int t[4];
static _Thread_local int s = 5;

int main(void) {
  I(7);
  NL;
  return 0;
}
