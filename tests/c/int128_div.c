// __int128 divided and converted from and to floating point, checked by
// multiplying back and against the checksums of gcc's code
// flags-alpha: -mieee
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define N __attribute__((noinline))
typedef __int128 S;
typedef unsigned __int128 U;
typedef unsigned long long u64;

N static U udiv(U a, U b) { return a / b; }
N static U umod(U a, U b) { return a % b; }
N static S sdiv(S a, S b) { return a / b; }
N static S smod(S a, S b) { return a % b; }
N static u64 mulmod(u64 a, u64 b, u64 m) { return (U)a * b % m; }
#ifndef __AVR__
N static double ud(U a) { return a; }
N static double sd(S a) { return a; }
N static float uf(U a) { return a; }
N static float sf(S a) { return a; }
N static long double ul(U a) { return a; }
N static long double sl(S a) { return a; }
N static U du(double a) { return a; }
N static S ds(double a) { return a; }
N static S fs(float a) { return a; }
N static U lu(long double a) { return a; }
N static S ls(long double a) { return a; }
// with a floating-point operand the operation is one
N static void mixed(S a, double d, float f, int c) {
  S x = a;
  int i = a * 0.5, t[4] = {1, 2, 3, 4};
  x += 1.5, x *= d;
  d += x, f -= a, i += a;
  double _Complex z = a;
  z = z * a;
  I(x), I(d * 4), I(f), I(i), I((c ? a : d) * 4), I(a < d), I(d >= a), I(a == (double)a), I(a / 8.0 * 8 == a), I(__real__ z), I((S)z);
  I(t[(U)c] + ((S)c)[t]), I(sizeof(char[(S)c])), I(a && f), I(!d || !a), NL;
}
#endif

static u64 seed = 88172645463325252, sum[2];
static u64 rnd(void) {
  seed ^= seed << 13;
  seed ^= seed >> 7;
  return seed ^= seed << 17;
}
static U value(void) {
  U v = (U)rnd() << 64 | rnd();
  switch (rnd() % 8) {
  case 0: v = -(U)(rnd() % 5); break;
  case 1: v = (U)1 << rnd() % 128; break;
  case 2: v = ((U)1 << rnd() % 128) - 1; break;
  case 3: v = ~((U)1 << rnd() % 128); break;
  case 4: v = rnd(); break;
  }
  v >>= rnd() % 128;
  return rnd() & 1 ? -v : v;
}
static void add(U v) {
  sum[0] = (sum[0] ^ (u64)v) * 1099511628211;
  sum[1] = (sum[1] ^ (u64)(v >> 64)) * 1099511628211;
}
static void show(void) { U(sum[0]), U(sum[1]), NL; }

int main(void) {
  int bad = 0;
  for (int i = 0; i < 1500; i++) {
    U a = value(), b = value();
    if (!b)
      b = 7;
    U q = udiv(a, b), r = umod(a, b);
    bad += q * b + r != a || r >= b;
    add(q), add(r);
    if ((S)b != -1)
      add(sdiv(a, b)), add(smod(a, b));
    add(mulmod(a, b, (u64)(b >> 64) | 1));
  }
  I(bad), show();
#ifndef __AVR__
  for (int i = 0; i < 1500; i++) {
    U a = value();
    union {
      double d;
      u64 u;
    } x[2] = {{ud(a)}, {sd(a)}};
    union {
      float f;
      unsigned u;
    } y[2] = {{uf(a)}, {sf(a)}};
    add(x[0].u), add(x[1].u), add(y[0].u), add(y[1].u);
    add(du(x[0].d * 0.5)), add(ds(x[1].d * 0.5)), add(fs(y[1].f * 0.5f));
    // 53 bits are exact in each long double
    U t = a >> 75 << i % 74;
    bad += lu(ul(t)) != t || ls(sl(-t)) != -t || (double)ul(t) != ud(t) || sl(-t) != -ul(t);
  }
#endif
  I(bad), show();
  static const U k = ((U)7 << 100) / 13 % 1000007;
  static const S n = (S)-7 / 2, m = (S)-7 % 2;
  I(k), I(n), I(m);
#ifndef __AVR__
  static const S big = 1e30;
  static const double d = (double)((S)-3 << 100);
  U(big >> 64), U(big), I(d == -3.0 * 0x1p100), NL;
  mixed(1234, 2.25, 3.5f, 2), mixed(-77, -0.5, 1, 0);
#else
  NL;
#endif
  return 0;
}
