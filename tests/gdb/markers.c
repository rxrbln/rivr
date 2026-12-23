// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* where the optimizer removes the block or the value that set a variable,
   gdb shows its value or <optimized out>, never the one it had before */
// gdb: break stop
// gdb: commands
// gdb: silent
// gdb: up
// gdb: info locals
// gdb: continue
// gdb: end
// gdb: run
// want: ^emptied = (5|<optimized out>)$
// want: ^joined = (1|<optimized out>)$
// want: ^sunk = (-9|<optimized out>)$
// want: ^hoisted = (0|<optimized out>)$
// want: ^masked = (32|<optimized out>)$
// want: ^folded = (6|<optimized out>)$
// want: ^vector = (3|<optimized out>)$
// want: exited normally
#define NOINLINE __attribute__((noinline))
long arr[16];

NOINLINE void probe(int id) {
  static volatile int s;
  s = id;
}
NOINLINE void stop(int id) {
  static volatile int s;
  s = id;
}
NOINLINE int ext(int x) { return x * 7 + 3; }

NOINLINE int forward(int a, int b) {
  int emptied = 1;
  probe(1);
  for (int i = 0; i < 1; i++) {
  }
  emptied = b;
  for (int i = 0; i < 3; i++) {
  }
  stop(2);
  return a;
}

NOINLINE long select(int a, int b) {
  int joined = 3;
  int r = 1;
  if (38 > arr[a]) {
    if (b)
      r = 0;
    joined = 1;
  }
  stop(4);
  return r;
}

NOINLINE int sink(int a) {
  int sunk = 1, w = 1;
  for (int i = 0; i < 2; i++) {
    sunk = 1 - ext(1);
    w = sunk;
  }
  if (w)
    stop(1);
  return a;
}

NOINLINE long hoist(int a, int hoisted_) {
  int hoisted = hoisted_;
  int c = 1;
  for (int i = 0; i < 1; i++) {
    hoisted = c;
    hoisted = arr[1];
    if (hoisted)
      arr[8] = c;
    stop(8);
  }
  return hoisted;
}

NOINLINE long mask(int a) {
  int masked = a + 32;
  stop(2);
  return arr[masked & 15] + a;
}

NOINLINE long fold(int a, int b) {
  int folded = 1;
  int one = 1;
  arr[2] = 1;
  if (one & b) {
  } else {
    folded = b;
  }
  stop(4);
  return a;
}

NOINLINE long loop(int a, int b) {
  int vector = 1;
  int three = 3;
  probe(1);
  for (int i = 0; i < 4; i++) {
    vector = three;
    arr[i + 4] += b;
  }
  stop(4);
  return a;
}

int main(void) {
  long s = forward(0, 5) + select(0, 5) + sink(0) + hoist(0, 5) + mask(0) + fold(1, 6) + loop(0, 5);
  return s & 0;
}
