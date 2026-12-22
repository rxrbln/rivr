// signed overflow is undefined in C: a sum of ints that indexes memory is a
// sum of words; what wraps by definition still wraps
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - beside ops<=5
// codegen: x86-64 - plane !imul ops<=14
// codegen: arm64 - beside ops<=8
#include "rt.h"

int beside(int *p, int i) { return p[i + 1] + p[i - 1]; }
int wrapped(int *p, int a, int b) { return p[(int)((unsigned)a + (unsigned)b)] + (b > 0 ? p[a + b] : 0); }
int plane(int (*a)[64], int i, int j) { return a[i][j] + a[i][j + 1] + a[i + 1][j]; }
long long sum(int a, int b) { return a + b; }
long long mixed(int a, int b, int c) { return (a - b) * 3 + c * 4 - 7; }
long long wraps(int a, int b) { return (int)((unsigned)a + (unsigned)b); }
long long wrapsMul(int a) { return (int)((unsigned)a * 3u); }
unsigned long long uns(unsigned a, unsigned b) { return a + b; }
// the wrapping sum first, then the same sum where it does not
long long both(int a, int b, int c) {
  long long r = (int)((unsigned)a + (unsigned)b);
  if (c)
    r += a + b;
  return r;
}
// the sum that must not wrap only in a way not taken
long long other(int a, int b, int c) {
  long long r = 0;
  if (c)
    r = a + b;
  return r + (int)((unsigned)a + (unsigned)b);
}
long long shorts(short a, short b) { return (short)(a + b); }
long long chars(signed char a) { return (signed char)(a * 2); }
long long compound(int a) { a += 5; a *= 2; return a; }
long long least(int a) { return a - (-2147483647 - 1); }
int down(int *p, int n) {
  unsigned s = 0;
  for (int i = n - 1; i > 0; i -= 2)
    s = s * 3 + p[i] - p[i - 1];
  return (int)s;
}

int main(void) {
  static int a[8][64];
  const int top = 2147483647;
  for (int i = 0; i < 8 * 64; i++)
    a[i / 64][i % 64] = i * i - 5 * i;
  I(beside(a[1], 0)); I(beside(a[2], -7)); I(beside(a[3], 62)); I(wrapped(a[1], -5, -2)); I(wrapped(a[1], -5, 9)); I(plane(a, 3, 9)); I(plane(a + 3, -2, 1)); NL;
  I(sum(top, -1)); I(sum(-top, -1)); I(mixed(5, -9, 11)); I(mixed(-1000, 1000, -3)); NL;
  I(wraps(top, 1)); I(wraps(-top, -2)); I(wrapsMul(top)); U(uns(4294967295u, 2)); NL;
  I(both(top, 2, 0)); I(both(top, -2, 1)); I(other(top, 3, 0)); I(other(-4, 3, 1)); NL;
  I(shorts(32767, 1)); I(chars(100)); I(compound(-6)); I(least(-1)); I(least(-top)); I(down(a[0], 64)); NL;
  return 0;
}
