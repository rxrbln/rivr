// only: x86-64 x32 i386
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* stores that inline assembly reads through "m" inputs, without a memory clobber */
#include "rt.h"

typedef unsigned u32;

__attribute__((noinline)) static u32 mulhi(u32 a, u32 b) {
  u32 lo, v;
  v = a + b;
  asm("mull %3" : "=a"(lo), "=d"(v) : "0"(a), "m"(v));
  return lo;
}

__attribute__((noinline)) static int twice(int a) {
  int x, r, s;
  x = a + 1;
  asm("movl %1, %0" : "=r"(r) : "m"(x));
  x = a + 2;
  asm("movl %1, %0" : "=r"(s) : "m"(x));
  x = 0;
  return r * 100 + s + x;
}

struct P {
  int a, b;
};

__attribute__((noinline)) static int field(int a, int i) {
  struct P p;
  int t[4], r, s;
  p.a = a;
  p.b = a * 2;
  t[i] = a * 3;
  asm("movl %1, %0" : "=r"(r) : "m"(p.b));
  asm("addl %1, %0" : "=r"(s) : "m"(t[i]), "0"(r));
  p.b = t[i] = 0;
  return s + p.b + t[i];
}

static int glob;
__attribute__((noinline)) static int global(int a) {
  int r;
  glob = a;
  asm("movl %1, %0" : "=r"(r) : "m"(glob));
  glob = 1;
  return r;
}

__attribute__((noinline)) static int loop(int n) {
  int s = 0, x;
  for (int i = 0; i < n; i++) {
    x = i * i;
    asm("addl %1, %0" : "+r"(s) : "m"(x));
    x = -1;
  }
  return s;
}

int main(void) {
  I(mulhi(3, 4));
  I(twice(5));
  I(field(7, 2));
  I(global(9));
  I(loop(10));
  NL;
  return 0;
}
