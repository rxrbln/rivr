// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 ia64
// 80-bit quotients and square roots nearest to the middle of two numbers round
// correctly: 64-bit integers a, b, q with 2^65 a = b (2 q + 1) + c and
// 2^n a = q (q + 1) + c for small c
#include "rt.h"

typedef unsigned long long U64;
typedef unsigned __int128 U128;
#define N __attribute__((noinline))

static N long double divide(long double a, long double b) { return a / b; }
static N long double root(long double a) { return __builtin_sqrtl(a); }

static U64 bits(long double x) {
  union {
    long double x;
    U64 m;
  } u = { x };
  return u.m;
}
static U64 seed = 1;
static U64 next(void) {
  seed = seed * 6364136223846793005u + 1442695040888963407u;
  return seed ^ seed >> 29;
}
// whether q is the 64-bit integer nearest to 2^63 a / b or 2^64 a / b, to the root of 2^n a
static int nearestQuotient(U64 a, U64 b, U64 q) {
  U128 x = (U128)a << (a < b ? 64 : 63), p = (U128)b * q;
  return (p > x ? p - x : x - p) <= b / 2;
}
static int nearestRoot(U64 a, int n, U64 q) {
  U128 x = (U128)a << n, s = (U128)q * q;
  return s > x ? s - x <= q - 1 : x - s <= q;
}

int main(void) {
  int bad = 0, n = 0;
  for (int k = 0; k < 4000; k++) {
    U64 b = next() | 1ull << 63 | 1, a = next() | 1ull << 63;
    if (k < 64)
      b = ~0ull << k % 32 | 1ull << 63, a = k < 32 ? 1ull << 63 : a;
    else if (k & 1) {
      // 2 q + 1 = -c / b modulo 2^65
      U128 inv = b, c = (k & 6) + 1;
      for (int j = 0; j < 6; j++)
        inv *= 2 - inv * b;
      c = k & 8 ? -c : c;
      U128 m = (-c * inv) & (((U128)1 << 65) - 1);
      U64 lo = b * (U64)m;
      U128 hi = (U128)b * (U64)(m >> 32) + ((U128)b * (unsigned)m >> 32);
      a = (U64)(hi >> 33) + (lo > ~0ull - 8);
      if (!a)
        continue;
      a <<= __builtin_clzll(a);
    }
    n++;
    bad += !nearestQuotient(a, b, bits(divide(a, b)));
  }
  I(n > 3000);
  I(bad);
  n = bad = 0;
  for (int shift = 63; shift <= 64; shift++)
    for (int c = -64; c <= 64; c += 2)
      for (int odd = 0; odd < 2; odd++) {
        U64 q = odd;
        for (int j = 0; j < 7; j++) {
          // Newton's step on q^2 + q + c, the inverse of 2 q + 1 likewise
          U64 d = 2 * q + 1, inv = d;
          for (int i = 0; i < 6; i++)
            inv *= 2 - inv * d;
          q -= (q * q + q + c) * inv;
        }
        for (int top = 0; top < 2; top++, q ^= 1ull << 63) {
          U128 x = (U128)q * q + q + (__int128)c;
          U64 a = x >> shift;
          if (!(q >> 63) || !(a >> 63) || x >> shift >> 64)
            continue;
          n++;
          bad += !nearestRoot(a, shift, bits(root(shift == 64 ? (long double)a : (long double)a / 2)));
        }
      }
  I(n > 80);
  I(bad);
  for (int k = 0; k < 2000; k++) {
    U64 a = next() | 1ull << 63;
    bad += !nearestRoot(a, 64 - k % 2, bits(root(k % 2 ? (long double)a / 2 : (long double)a)));
  }
  I(bad);
  // results without all 64 bits, special operands (qemu's IA-64 user mode neither overflows an intermediate
  // beyond 15 bits of exponent right nor divides denormals)
  volatile long double tiny = 0x1p-16382L, huge = 0x1p16383L, zero = 0, three = 0x3p40L;
  I(divide(tiny, three) == 0x0.0000000000555556p-16382L);
  I(divide(three, zero) > huge && divide(-three, zero) < -huge);
  I(divide(tiny, huge) == 0 && root(zero) == 0 && root(tiny) == 0x1p-8191L);
  I(divide(zero, zero) != 0 && root(-three) != root(-three));
  return 0;
}
