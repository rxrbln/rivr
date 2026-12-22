// __builtin_trap ends the program, stores before it done
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: avr bfin i860 bpf bpfeb bpfel
// driver: tests/c/trap.sh
#include "tests/c/rt.h"

__attribute__((noinline)) int check(int x) {
  if (x > 3)
    __builtin_trap();
  return x;
}

int main(int argc, char** argv) {
  I(check(argc + 1));
  NL;
  I(check(argc + 9));
  putstr("continued\n");
  return 0;
}
