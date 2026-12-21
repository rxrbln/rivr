// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// locals aligned beyond the stack's alignment (alignSlots), at several call depths: 0 when all are
#include "rt.h"
#include <stdint.h>
static int __attribute__((noinline)) use(volatile char* p) { return p[0]; }
static int __attribute__((noinline)) f(int k) {
  _Alignas(16) char a[3];
  _Alignas(32) char b[5];
  _Alignas(64) char c[7];
  a[0] = b[0] = c[0] = (char)k;
  int m = (((uintptr_t)a & 15) != 0) | (((uintptr_t)b & 31) != 0) << 1 | (((uintptr_t)c & 63) != 0) << 2;
  return m * 16 + use(a) + use(b) + use(c) - 3 * k;
}
// what is next to them stays as it is
static void __attribute__((noinline)) fill(int* a, int n, int v) {
  while (n--) a[n] = v;
}
static int __attribute__((noinline)) h(int k) {
  int before[3];
  _Alignas(16) int a[4];
  int after[3];
  fill(before, 3, k);
  fill(after, 3, k);
  fill(a, 4, -1);
  int r = 0;
  for (int i = 0; i < 3; i++) r |= (before[i] != k) << 8 | (after[i] != k) << 9;
  return r;
}
static int __attribute__((noinline)) g(int d) {
  int own[2];
  fill(own, 2, d);
  int r = d ? g(d - 1) : f(1) | h(5);
  return r | (own[0] != d || own[1] != d) << 10;
}
int main(void) {
  int r = 0;
  for (int d = 0; d < 8; d++) r |= g(d);
  I(r);
  NL;
  return 0;
}
