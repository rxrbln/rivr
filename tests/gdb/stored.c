// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a variable that is only stored, in a function inlined, has the value of its last store;
   one of a part of it leaves no old value */
// gdb: tbreak at1
// gdb: run
// gdb: up
// gdb: info locals
// gdb: tbreak at2
// gdb: continue
// gdb: up
// gdb: info locals
// gdb: tbreak at3
// gdb: continue
// gdb: up
// gdb: info locals
// want: ^#1 .* in stored
// want: ^last = 13$
// want: ^last = 27$
// want: ^#1 .* in parts
// want: ^u =
// not: ^u = .*4294967298
#define AT(n) __attribute__((noinline)) void n(void) { __asm__ volatile("" : : : "memory"); }
AT(at1) AT(at2) AT(at3)

__attribute__((noinline)) int ext(int x) {
  __asm__ volatile("" : : : "memory");
  return x * 2 + 1;
}

static inline int next(int k, int* last) { return *last = ext(k); }

__attribute__((noinline)) int stored(int n) {
  int last;
  int a = next(n, &last);
  at1();
  int b = next(a, &last);
  at2();
  return a + b;
}

__attribute__((noinline)) long long parts(long long x, int n) {
  union {
    long long l;
    int i[2];
  } u;
  u.l = x;
  u.i[0] = n;
  at3();
  return x + n;
}

volatile int six = 6;
volatile long long wide = 0x100000002;
int main(void) { return stored(six) != 40 || parts(wide, six) != 0x100000008; }
