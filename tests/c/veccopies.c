// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// copies of vectors in parts where no vector length can be set at the store
// modes: ext cpu
#include "tests/c/rt.h"
typedef unsigned char B __attribute__((vector_size(16)));
typedef unsigned short W __attribute__((vector_size(32)));

static W turn(W a, B b, int k) {
  W sum = {0};
  for (int j = 0; j < 35; j++, k++) {
    W x = a ^ a;
    B y = ~b;
    W z = a | a;
    sum ^= x;
    a = x;
  }
  return sum;
}

static B part(W a, W b, W c, B d, int k) {
  W x = b;
  B y = d;
  return __builtin_shuffle(y, y, y);
}

int main(void) {
  for (int q = 1; q <= 2; q++) {
    W a;
    B b;
    for (int i = 0; i < 16; i++)
      a[i] = (unsigned short)((i * 15 + 86) * q), b[i] = (unsigned char)((i * 15 + 34) * q);
    W x = turn(a, b, q);
    I(x[3]);
  }
  for (int q = 1; q <= 4; q++) {
    W a, b, c;
    B d;
    for (int i = 0; i < 16; i++)
      a[i] = (unsigned short)((i * 25 - 27) * q);
    for (int i = 0; i < 16; i++)
      b[i] = (unsigned short)((i * 13 + 1) * q);
    for (int i = 0; i < 16; i++)
      c[i] = (unsigned short)((i * 31 + 68) * q);
    for (int i = 0; i < 16; i++)
      d[i] = (unsigned char)((i * 14 + 11) * q);
    B x = part(a, b, c, d, q);
    I(x[5]);
  }
  NL;
  return 0;
}
