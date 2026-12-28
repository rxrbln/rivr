// self-relative pointers: the distance to another object added to an address
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: cpu ext
#include "rt.h"

typedef __UINTPTR_TYPE__ up;
#define NI __attribute__((noinline))

static int H __attribute__((aligned(4))) = 3, K __attribute__((aligned(4))) = 4;
static struct {
  long off __attribute__((aligned(4)));
  int v;
} R;
static struct {
  int off, v;
} N;

NI int stored(void) {
  H = 1;
  int* p = (int*)((up)&R.off + (up)R.off);
  *p = 9;
  return H;
}
NI int narrow(void) {
  H = 1;
  int* p = (int*)((up)&N.off + (up)(long)N.off);
  *p = 8;
  return H;
}
NI int passed(long off) {
  H = 1;
  *(int*)((up)&R.off + (up)off) = 7;
  return H;
}
NI int before(long off) {
  H = 1;
  *(int*)((up)&R.off - (up)off) = 6;
  return H;
}
NI int shifted(long off) {
  K = 1;
  *(int*)((up)&R.off + ((up)off << 2)) = 5;
  return K;
}
NI int local(long off) {
  int a = 1, b = 2;
  long d = (long)((up)&a - (up)&b);
  *(int*)((up)&b + (up)(d + off)) = 4;
  return a * 10 + b;
}
// pointer arithmetic stays inside the object
NI int inside(long i) {
  static int t[4];
  H = 1;
  t[i] = 9;
  return H + t[2];
}

int main(void) {
  R.off = (long)((up)&H - (up)&R.off);
  N.off = (int)(long)((up)&H - (up)&N.off);
  I(stored());
  I(narrow());
  I(passed(R.off));
  I(before(-R.off));
  I(shifted((long)((up)&K - (up)&R.off) >> 2));
  I(local(0));
  I(inside(2));
  NL;
  return 0;
}
