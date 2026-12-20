// not-on: avr bfin i860
// modes: soft obj
/* C11 _Atomic objects and <stdatomic.h>: loads, stores, compound assignments,
   increments of integers, _Bool, pointers and floats of 1 to 8 bytes; integers
   with float operands, scaled atomic_fetch_add on pointers */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdatomic.h>
#include "rt.h"

static _Atomic unsigned char uc = 250;
static _Atomic short sh = -3;
static atomic_int ai = 7;
static _Atomic(long long) ll = 0x100000000ll;
static _Atomic double d = 1.5;
static int arr[4];
static int* _Atomic ap = arr;
struct S {
  int a;
  _Atomic unsigned b;
};

int main(void) {
  I(uc += 10);
  I(uc++);
  I(--sh);
  I(sh *= -5);
  I(ai <<= 2);
  I(ai /= 3);
  I(ai % 2);
  I(ai |= 0x100);
  I(ll++);
  I(ll -= 0x200000000ll);
  NL;
  I(d += 2.25);
  I(d * 4);
  atomic_store(&d, 4.5);
  I(atomic_load(&d) * 2);
  double de = 4.5;
  I(atomic_compare_exchange_strong(&d, &de, 6.25));
  I(atomic_exchange(&d, 1.0) * 4);
  I(ap++ - arr);
  I(++ap - arr);
  _Atomic _Bool b = 0;
  I(b++);
  I(b);
  struct S s = {1, 5};
  s.b ^= 6;
  I(s.b);
  atomic_store(&ai, 41);
  I(atomic_fetch_add(&ai, 1));
  I(atomic_load(&ai));
  int e = 42;
  I(atomic_compare_exchange_strong(&ai, &e, 1));
  I(ai);
  I(atomic_exchange(&uc, 3));
  I(uc);
  ai = -3;
  I(ai += 1.5);
  I(ai -= 0.5);
  I(atomic_fetch_add(&ap, 1) - arr);
  I(ap - arr);
  atomic_flag f = ATOMIC_FLAG_INIT;
  I(atomic_flag_test_and_set(&f));
  I(atomic_flag_test_and_set(&f));
  NL;
  return 0;
}
