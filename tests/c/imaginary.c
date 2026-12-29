// GNU C's imaginary constants, and constant complex arithmetic
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -ffp-contract=off
// flags-i386: -mieee
#include "rt.h"
#define D(z) putd(__real__(z)), putd(__imag__(z)), NL
#define N(z) I(__real__(z)), I(__imag__(z)), NL
typedef double _Complex C;
typedef float _Complex F;

C z0 = 1.0 + 2.0i, z1 = (3 - 0x1.8p1J) * 2.0fi, z2 = -1i, z3 = 4;
static const F f0 = 1.5fi, f1 = 2.5if;
C tab[] = {1.0i, 2.0, 3.0 / 2i, ~(1 + 1i)};
struct {
  C z;
  int n;
} st = {5, 6}, sb = {{1.0fi}, 7}, sr = {{2}, 8};
int _Complex n0 = 2i + 3;
int eq = 1i * 1i == -1, ne = 1.0i != 1.0;
double im = __imag__ 7.0i;

__attribute__((noinline)) C mul(C a, double b) { return a * b * 1.0i; }
__attribute__((noinline)) C div(C a, double b) { return a / b; }
__attribute__((noinline)) C sub(double a, C b) { return a - b; }
__attribute__((noinline)) C pack(double a, double b) { return a + b * 1.0i; }

typedef struct {
  struct __attribute__((packed)) {
    F z;
  } in;
  F z[2];
} Packed;
// read by bytes, before the memory of the temporaries is used again
__attribute__((noinline)) static Packed packed(int k) {
  Packed p;
  p.in.z = k + 1.0fi * (k + 1);
  p.z[0] = k + 2 + 1.0fi * (k + 3);
  p.z[1] = k + 4 + 1.0fi * (k + 5);
  return p;
}

int main(void) {
  D(z0), D(z1), D(z2), D(z3), D(f0), D(f1);
  for (int i = 0; i < 4; i++)
    D(tab[i]);
  D(st.z), D(sb.z), D(sr.z), I(st.n), I(sb.n), I(sr.n), NL;
  N(n0), I(eq), I(ne), putd(im), NL;
  I(sizeof 1i == 2 * sizeof(int)), I(sizeof 1.0i), I(sizeof 1.0fi), I(sizeof 1lli), NL;
  I(_Generic(2ui, unsigned _Complex: 1, default: 0)), I(_Generic(1.0i, C: 1, F: 2, default: 0)), NL;
  D(mul(z0, 3)), D(div(z0, 4)), D(sub(1, z0)), D(pack(__builtin_inf(), 1));
  C z = pack(1, 2);
  z *= 1i;
  D(z);
  D(z / z0), D(~z), D(-z), D(1 / z);
  I(z == -2 + 1i), I(!z), I(z && 0i), I((_Bool)1i), I((int)(5 + 1i)), NL;
  Packed p = packed(1);
  D(p.in.z), D(p.z[0]), D(p.z[1]);
  return 0;
}
