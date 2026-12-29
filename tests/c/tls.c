// not-on: avr avr32 bfin i860 hppa64 bpf bpfeb
// modes: base soft pic obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* thread-local variables of a program without a C library: set up by its own _start */
#include "rt.h"

_Thread_local int t = 5, z;
#ifdef _WIN32
enum { OVER = 8 };  // what every Windows gives objects; wintls.c: programs
#else
enum { OVER = 256 };
#endif
static _Thread_local char over[3] __attribute__((aligned(OVER))) = {1, 2, 3};
static _Thread_local long big[4096];
int target = 7;
// a large image and aligned zeroed data between the small variables (RISC-V: one gp for both)
_Thread_local char image[6000] = {9};
static char page[64] __attribute__((aligned(4096)));
int counter;
long total;

__attribute__((noinline)) static int step(int x) {
  counter += x, total += counter, page[x] = 1;
  return target;
}
_Thread_local int* ptr = &target;

__attribute__((constructor)) static void before(void) { z = 40; }

__attribute__((noinline)) static long sum(void) {
  long s = 0;
  for (int i = 0; i < 4096; i++)
    s += big[i];
  return s;
}

int main(int argc, char** argv) {
  I(step(2) + step(3)), I(counter), I(total), I(image[0] + page[3]);
  t++;
  z += 2;
  I(t), I(z), I(over[0] + over[1] + over[2]);
  I((unsigned long)over & (OVER - 1));
  I(sum());
  big[4095] = 3, big[0] = 4;
  I(sum());
  I(*ptr);
  I(argc), I(argv[argc] == 0);
  NL;
  return 0;
}
