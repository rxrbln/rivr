// large initialized arrays, almost all of them zero
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
int a[] = {[5000000] = 1, [5] = 7, [1023] = 8, [1024] = 9};
static short b[2000000] = {[1500000] = 3, 4};
const char c[3000000] = {[0] = 'a', [2999999] = 'c'};
struct {
  int k;
  void* p;
} s[200000] = {[199999] = {2, &a[5]}, [100000].k = 5};

int main() {
  long n = 0, sum = 0;
  for (unsigned long i = 0; i < sizeof a / sizeof *a; i++)
    n += a[i] != 0, sum += a[i];
  I(sizeof a / sizeof *a), I(n), I(sum), I(a[5]), I(a[1023]), I(a[1024]), I(a[5000000]), NL;
  for (int i = 0; i < 2000000; i++)
    sum += b[i];
  I(sum), I(b[1500000]), I(b[1500001]), I(c[0]), I(c[1]), I(c[2999999]), NL;
  I(s[199999].k), I(*(int*)s[199999].p), I(s[100000].k), I(s[1].p == 0), NL;
  return 0;
}
