/* pointer differences, exact divisions by the element size: odd, even and
   power of two sizes, both signs, through opaque pointers */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

struct S3 { char c[3]; };
struct S12 { int a, b, c; };
struct S24 { long a; int b; char c[12]; };
struct S40 { char c[40]; };

static struct S3 a3[100];
static struct S12 a12[100];
static struct S24 a24[100];
static struct S40 a40[100];
static long a8[100];

__attribute__((noinline)) static long d3(struct S3* p, struct S3* q) { return p - q; }
__attribute__((noinline)) static long d12(struct S12* p, struct S12* q) { return p - q; }
__attribute__((noinline)) static long d24(struct S24* p, struct S24* q) { return p - q; }
__attribute__((noinline)) static long d40(struct S40* p, struct S40* q) { return p - q; }
__attribute__((noinline)) static long d8(long* p, long* q) { return p - q; }

int main(void) {
  long sum = 0, bad = 0;
  for (int i = 0; i < 100; i += 7)
    for (int j = 0; j < 100; j += 3) {
      long r3 = d3(&a3[i], &a3[j]), r12 = d12(&a12[i], &a12[j]), r24 = d24(&a24[i], &a24[j]);
      long r40 = d40(&a40[i], &a40[j]), r8 = d8(&a8[i], &a8[j]);
      if (r3 != i - j || r12 != i - j || r24 != i - j || r40 != i - j || r8 != i - j)
        bad++;
      sum += r3 + 3 * r12 + 5 * r24 + 7 * r40 + 11 * r8;
    }
  I(bad);
  I(sum);
  NL;
  return 0;
}
