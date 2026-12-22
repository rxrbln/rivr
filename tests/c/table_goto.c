// an interpreter with computed gotos and a switch on a constant table's
// value: their jump tables take the table's index
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

static unsigned run(const unsigned char* pc, unsigned a) {
  static const void* const tab[] = {&&halt, &&inc, &&dbl, &&jnz, &&neg, &&inc, &&nop};
  unsigned n = 0;
#define NEXT goto* tab[*pc++ & 7]
  NEXT;
inc:
  a++;
  NEXT;
dbl:
  a *= 2;
  NEXT;
neg:
  a = -a;
  NEXT;
nop:
  a ^= 0x55;
  NEXT;
jnz:
  if (a & 0x1000 && n++ < 50)
    pc -= *pc;
  else
    pc++;
  NEXT;
halt:
  return a + n;
}
static const signed char kind[16] = {3, -1, 0, 2, 2, 2, 7, 0, 1, 1, -1, 4, 5, 6, 9, 3};
__attribute__((noinline)) int sw(unsigned x, int y) {
  switch (kind[x & 15]) {
  case -1: return y - 1;
  case 0: return y * 3;
  case 1: y += 7; /* fallthrough */
  case 2: return y ^ 9;
  case 3: return y / 3;
  case 4: return 40 - y;
  case 5: return y & 6;
  case 6: return y | 6;
  case 7: return ~y;
  default: return 1000;
  }
}
static const unsigned char near[6] = {3, 0, 2, 1, 2, 0};
__attribute__((noinline)) static int offset(int op, int x) {
  switch (near[op + 1]) {
  case 0: return x + 1;
  case 1: return x * 3;
  case 2: return x ^ 5;
  case 3: return x - 9;
  }
  return -1;
}

int main(void) {
  static const unsigned char p[] = {1, 2, 5, 2, 6, 2, 3, 6, 4, 1, 2, 3, 12, 0};
  for (unsigned a = 0; a < 2000; a += 333)
    U(run(p, a));
  for (int i = 0; i < 20; i++)
    I(sw((unsigned)i, i * 5 + 1));
  NL;
  for (int i = -1; i < 5; i++)
    I(offset(i, i * 7 + 2));
  NL;
  return 0;
}
