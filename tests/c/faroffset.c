/* rivr - constant offsets far outside of an object, in code that never runs and as plain addresses
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
// flags: -Wno-array-bounds
#include "rt.h"

typedef __UINTPTR_TYPE__ uptr;
volatile int zero;
short ga[16];
long gb[40];
uptr at;

__attribute__((noinline)) void fill(short* p, long* q) {
  for (int i = 0; i < 16; i++)
    p[i] = (short)i;
  q[0] = 1;
  at = (uptr)p;
}

/* k 80: the address, else 3 */
#define BODY(I)              \
  a[2] = (short)k;           \
  fill(a, b);                \
  if (k == 77)               \
    a[I] = (short)k;         \
  if (k == 78)               \
    return (uptr)a[I];       \
  if (k == 79)               \
    return (uptr)b[(I) / 4]; \
  if (k == 80)               \
    return (uptr) & a[I];    \
  if (k == 81)               \
    a[k + (I)] += 3;         \
  return (uptr)a[3];
#define FAR(N, I)                                             \
  __attribute__((noinline)) uptr slot##N(int k) {             \
    short a[16];                                              \
    long b[40];                                               \
    BODY(I)                                                   \
  }                                                           \
  __attribute__((noinline)) uptr global##N(int k) {           \
    short* a = ga;                                            \
    long* b = gb;                                             \
    BODY(I)                                                   \
  }                                                           \
  void test##N(void) {                                        \
    putu(slot##N(zero) + global##N(zero));                    \
    putu((uptr)(slot##N(80 + zero) - at) == (uptr)(I) * 2);   \
    putu((uptr)(global##N(80 + zero) - at) == (uptr)(I) * 2); \
  }

FAR(1, 0x3fffffffL)
FAR(2, 0x3ffffff0L)
FAR(3, -0x40000000L)
FAR(4, -0x3fffffffL)
FAR(5, 0x20000000L)
FAR(6, 0x1fffffffL)
FAR(7, -5L)
FAR(8, -0x1fffffffL)
FAR(9, -0x8001L)

/* an address of integers, its offset the other way round 2^32 */
__attribute__((noinline)) int around(int x) {
  long long a[3] = {1};
  for (int i = 0; i < 8; i++) {
    uptr q = (uptr)a;
    q -= -(long)2 * (long)sizeof(long long);
    *(long long*)q = x;
  }
  int s = 0;
  for (int i = 0; i < 3; i++)
    s = s * 10 + (int)a[i];
  return s;
}

int main(void) {
  test1();
  test2();
  test3();
  test4();
  test5();
  test6();
  test7();
  test8();
  test9();
  I(around(7));
  NL;
  return 0;
}
