// va_arg of structs and unions, in registers, in memory and split over both kinds
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin ppc-macos m68k-amigaos
#include "rt.h"
#include <stdarg.h>

struct C3 {
  char c[3];
};
struct I2 {
  int a, b;
};
struct L2 {
  long long a, b;
};
struct D2 {
  double a, b;
};
struct F3 {
  float a, b, c;
};
struct LD {
  long long a;
  double b;
};
struct DL {
  double a;
  int b;
};
struct Big {
  long long v[5];
};
struct B12 {
  int a, b, c;
};
struct A16 {
  _Alignas(16) long long a, b;
};
union U {
  double d;
  long long l;
};

long long all(int n, ...) {
  va_list ap;
  long long s = 0;
  va_start(ap, n);
  for (int i = 0; i < n; i++) {
    struct C3 c = va_arg(ap, struct C3);
    s = s * 3 + c.c[0] + c.c[1] * 2 + c.c[2] * 4;
    struct I2 i2 = va_arg(ap, struct I2);
    s = s * 3 + i2.a + i2.b * 2;
    struct D2 d2 = va_arg(ap, struct D2);
    s = s * 3 + (long long)(d2.a + d2.b * 2);
    struct LD ld = va_arg(ap, struct LD);
    s = s * 3 + ld.a + (long long)(ld.b * 2);
    struct DL dl = va_arg(ap, struct DL);
    s = s * 3 + (long long)(dl.a * 2) + dl.b;
    s = s * 3 + va_arg(ap, int);
    struct F3 f = va_arg(ap, struct F3);
    s = s * 3 + (long long)(f.a + f.b * 2 + f.c * 4);
    struct Big b = va_arg(ap, struct Big);
    s = s * 3 + b.v[0] + b.v[4];
    struct B12 t = va_arg(ap, struct B12);
    s = s * 3 + t.a + t.b * 2 + t.c * 4;
    struct L2 l = va_arg(ap, struct L2);
    s = s * 3 + l.a + l.b * 2;
    union U u = va_arg(ap, union U);
    s = s * 3 + u.l;
    s = s * 3 + (long long)va_arg(ap, double);
  }
  va_end(ap);
  return s;
}

// an aligned one after an odd count of words, and one that does not fit whole
long long aligned(int n, ...) {
  va_list ap;
  va_start(ap, n);
  long long s = va_arg(ap, long long);
  struct A16 a = va_arg(ap, struct A16);
  s = s * 3 + a.a + a.b * 2;
  s = s * 3 + va_arg(ap, long long);
  struct L2 l = va_arg(ap, struct L2);
  s = s * 3 + l.a + l.b * 2;
  s = s * 3 + va_arg(ap, int);
  a = va_arg(ap, struct A16);
  s = s * 3 + a.a + a.b * 2;
  s = s * 3 + va_arg(ap, int);
  va_end(ap);
  return s;
}

struct A32 {
  _Alignas(32) double a, b, c, d;
};
static double over(int n, ...) {
  va_list ap;
  va_start(ap, n);
  double s = 0;
  for (int i = 0; i < n; i++)
    s = s * 2 + va_arg(ap, double);
  struct A32 v = va_arg(ap, struct A32);
  s = s * 2 + v.a + v.b * 2 + v.c * 4 + v.d * 8;
  s = s * 2 + va_arg(ap, int);
  va_end(ap);
  return s;
}

// the right operand first
static int word = 2;
static int change(void) {
  word |= 128;
  return 1;
}

#ifndef CALLER
#define ARGS(k)                                                                                                \
  (struct C3){{k, 2, 3}}, (struct I2){k, 5}, (struct D2){k, 7.5}, (struct LD){k, 2.5}, (struct DL){1.5, k}, k, \
      (struct F3){k, 1, 2}, (struct Big){{k, 0, 0, 0, 9}}, (struct B12){k, 3, 4}, (struct L2){k, 6}, (union U){.l = k}, 2.0 * k

int main(void) {
  I(all(1, ARGS(1)));
  I(all(3, ARGS(1), ARGS(2), ARGS(3)));
  I(aligned(1, 1ll, (struct A16){2, 3}, 4ll, (struct L2){5, 6}, 7, (struct A16){8, 9}, 10));
  struct A32 v = {1, 2, 3, 4};
  putd(over(1, 1.0, v, 5));
  putd(over(10, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, v, 5));
  word |= change();
  I(word);
  int k = 10;
  if (__builtin_expect(word == 0, k++))
    I(1);
  I(k);
  NL;
  return 0;
}
#endif
