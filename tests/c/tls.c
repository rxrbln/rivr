// only: x86-64 x32 arm64 rv64 rv32
// modes: base soft obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* thread-local variables of a program without a C library: set up by its own _start */
#include "rt.h"

_Thread_local int t = 5, z;
static _Thread_local char over[3] __attribute__((aligned(256))) = {1, 2, 3};
static _Thread_local long big[4096];
int target = 7;
_Thread_local int* ptr = &target;

__attribute__((constructor)) static void before(void) { z = 40; }

__attribute__((noinline)) static long sum(void) {
  long s = 0;
  for (int i = 0; i < 4096; i++)
    s += big[i];
  return s;
}

int main(int argc, char** argv) {
  t++;
  z += 2;
  I(t), I(z), I(over[0] + over[1] + over[2]);
  I((unsigned long)over & 255);
  I(sum());
  big[4095] = 3, big[0] = 4;
  I(sum());
  I(*ptr);
  I(argc), I(argv[argc] == 0);
  NL;
  return 0;
}
