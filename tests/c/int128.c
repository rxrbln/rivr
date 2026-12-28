// __int128 (GNU C) on 64-bit targets: every operation but division, against
// the same operations on words
// only: x86-64 x32 arm64 rv64 ppc64 ppc64be mips64 mips64el sparc64 alpha ia64 hppa64 x86-64-windows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef __int128 S;
typedef unsigned __int128 U;
typedef int TI __attribute__((mode(TI)));

static U make(unsigned long long hi, unsigned long long lo) { return (U)hi << 64 | lo; }
static void show(U v) {
  static const char digits[] = "0123456789abcdef";
  char s[34];
  for (int i = 0; i < 32; i++)
    s[i] = digits[(int)(v >> (124 - 4 * i)) & 15];
  s[32] = ' ', s[33] = 0;
  putstr(s);
}

struct Pair {
  char c;
  S v;
  U w[2];
};
static struct Pair pair = {1, -2, {3, 0xffffffffffffffff}};
static const U one = 1;

__attribute__((noinline)) static S mix(int a, S b, long long c, U d) { return a + b * c - (S)d; }
__attribute__((noinline)) static U shl(U v, int n) { return v << n; }
__attribute__((noinline)) static U shr(U v, int n) { return v >> n; }
__attribute__((noinline)) static S sar(S v, int n) { return v >> n; }
__attribute__((noinline)) static int order(S a, S b) {
  return (a < b) | (a > b) << 1 | (a <= b) << 2 | (a >= b) << 3 | (a == b) << 4 | (a != b) << 5 | ((U)a < (U)b) << 6;
}

int main(void) {
  U a = make(0x123456789abcdef0, 0xfedcba9876543210), b = make(1, 0xffffffffffffffff);
  show(a + b), show(a - b), show(b - a), show(a * b), NL;
  show(a & b), show(a | b), show(a ^ b), show(~a), show(-a), NL;
  static const int counts[] = {0, 1, 63, 64, 65, 127};
  for (unsigned i = 0; i < sizeof counts / sizeof *counts; i++)
    show(shl(a, counts[i])), show(shr(~a, counts[i])), show(sar(~(S)a, counts[i])), NL;
  S n = -5;
  show(n), show((U)-1L), show((U)~0u), show((S)(_Bool)7), show((TI)-7), NL;
  I(order(n, 3)), I(order(3, n)), I(order(n, n)), I(order(a, b)), I(n < 0), I(n < 0u), I((U)n < 1), NL;
  I(sizeof(S)), I(_Alignof(U)), I(sizeof(struct Pair)), I(!n), I(!!n), I(n ? 3 : 4), I((long long)n), I((char)(a >> 4)), NL;
  show(mix(7, n, -3, b)), show(pair.v), show(pair.w[0]), show(pair.w[1]), show(one), NL;
  n += 10, n++, --n, n <<= 70, n -= 1;
  show(n), show(n++), show(n), show(1 ? n : 0), show(n && !a ? 1 : a), NL;
  unsigned long long x = 0xfedcba9876543210, y = 0x123456789abcdef1;
  U p = (U)x * y;
  U((unsigned long long)(p >> 64)), U((unsigned long long)p), I((S)-3 * 5 == -15), NL;
  return 0;
}
