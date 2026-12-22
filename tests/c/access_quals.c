// a cast to a value's own type keeps how it is read: may_alias, volatile
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef int __attribute__((may_alias)) any_int;
typedef int __attribute__((aligned(1))) near_int;
struct __attribute__((packed)) P {
  char c;
  int i;
};

__attribute__((noinline)) int bits(any_int* p, float* f) {
  int before = (int)*p;
  *f = 1.0f;
  return (int)*p - before;
}
__attribute__((noinline)) int near(near_int* p) { return (int)*p; }
__attribute__((noinline)) int packed(struct P* p) { return (int)p->i; }

int main(void) {
  float f = 0;
  I(bits((any_int*)&f, &f));
  struct P p = {1, 77};
  I(near((near_int*)&p.i));
  I(packed(&p));
  volatile int v = 5;
  int x = (int)v;
  v = 6;
  I((int)v - x);
  NL;
  return 0;
}
