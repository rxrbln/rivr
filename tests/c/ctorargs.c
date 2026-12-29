// not-on: avr avr32 bpf bpfeb
// modes: base obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* constructors that take the arguments of main, and main with the environment */
#include "rt.h"

static int count, named, ended, behind;
__attribute__((constructor)) static void first(int argc, char** argv, char** envp) {
  count = argc, named = argv[0][0] != 0, ended = argv[argc] == 0, behind = envp == argv + argc + 1;
}
__attribute__((constructor)) static void second(int argc) { count += argc * 10; }

int main(int argc, char** argv, char** envp) {
  I(count), I(named), I(ended), I(behind), I(envp == argv + argc + 1);
  NL;
  return 0;
}
