// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* thread-local variables in gdb, their offsets by the linker */
// gdb: tbreak stop
// gdb: run
// gdb: print first
// gdb: print second
// gdb: print third
// gdb: print plain
// want: = 6$
// want: = 30$
// want: = "ab"$
// want: = 4$
__thread int first = 5;
__thread long second;
__thread char third[3] = "ab";
int plain = 4;
long* use;

__attribute__((noinline)) void stop(void) { __asm__ volatile("" : : : "memory"); }

int main(void) {
  first++;
  second = 5 * first;
  use = &second;
  stop();
  return first + (int)*use + third[1] != 6 + 30 + 'b';
}
