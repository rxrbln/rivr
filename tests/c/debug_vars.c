// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* 3000 variables over 6000 blocks: with -g (as the runner compares it) their
   locations took blocks x variables of memory, 4 GB */
#include "rt.h"

#define V(n) int v##n = ext(a + 1##n - 1000); if (v##n & 1) s += ext(v##n);
#define V10(n) V(n##0) V(n##1) V(n##2) V(n##3) V(n##4) V(n##5) V(n##6) V(n##7) V(n##8) V(n##9)
#define V100(n) V10(n##0) V10(n##1) V10(n##2) V10(n##3) V10(n##4) V10(n##5) V10(n##6) V10(n##7) V10(n##8) V10(n##9)
#define V1000(n) V100(n##0) V100(n##1) V100(n##2) V100(n##3) V100(n##4) V100(n##5) V100(n##6) V100(n##7) V100(n##8) V100(n##9)

__attribute__((noinline)) static int ext(int x) { return x ^ x >> 3; }

__attribute__((noinline)) static int many(int a) {
  int s = 0;
  V1000(0) V1000(1) V1000(2)
  return s;
}

int main(void) {
  I(many(3));
  NL;
  return 0;
}
