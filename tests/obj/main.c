// rivr - C calling a rivr object
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdbool.h>

long add3(long a, long b, long c);
long widen(int k);
long widenu(unsigned k);
int lowbyte(unsigned char c, short s);
long pick(bool b, long x, long y);
double scale(double x, float y, int k);
long sum(const long* p, long n);
unsigned char nth(long k);
struct Rec { unsigned char a; unsigned long b; unsigned short c; unsigned char d[3]; int e; };
long rec(struct Rec* r);
extern long total;
long addTotal(long v);
extern long* totalPtr;
extern long (*const fnTab[2])(long, long);
extern const char* const libName;

int main(void) {
  long a[5] = {1, 2, 3, 4, 5};
  printf("%ld %ld %ld %d\n", add3(1, -2, 40), widen(-5), widenu(0xfffffffbu), lowbyte(200, -300));
  printf("%ld %ld %g %ld %c\n", pick(true, 7, 8), pick(false, 7, 8), scale(1.5, 2.0f, -3), sum(a, 5), nth(2));
  struct Rec r = {3, 40, 5, {0, 0, 7}, 0};
  long v = rec(&r);
  printf("%ld %d\n", v, r.e);
  total = 37;
  long t = addTotal(5);
  printf("%ld %ld\n", t, total);
  *totalPtr = 3;
  printf("%ld %ld %s\n", total, fnTab[0](4, 5), libName);
  return 0;
}
