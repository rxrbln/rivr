// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Sums a loop carries stay in their registers, also past branches in its body.
// codegen: x86-64 - cost ops<=60
#include "rt.h"

__attribute__((noinline)) float cost(const float* p, const float* q, int n, float k, float* energy) {
  float e = 0, rd = 0;
  int bits = 0;
  for (int i = 0; i < n; i++) {
    float t = p[i], z;
    if (q[i] == 64.0f) {
      if (t >= k) {
        z = k;
        bits += 21;
      } else {
        z = t * 3;
        bits += (int)t;
      }
    } else
      z = q[i] * k;
    float d = t - z;
    if (q[i] != 0.0f)
      bits++;
    e += z * z;
    rd += d * d;
  }
  *energy = e;
  return rd + bits;
}

int main() {
  float p[] = {1, 2, 3, 4, 5, 6, 7, 8}, q[] = {0, 64, 2, 64, 0, 1, 64, 3}, e;
  I(cost(p, q, 8, 5, &e));
  I(e);
  NL;
  return 0;
}
