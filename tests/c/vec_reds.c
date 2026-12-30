// reductions of byte loops: several terms per step beyond a byte's range,
// sums flushed from narrow lanes beside other kinds
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"
#define N 256
#define F __attribute__((noinline))
unsigned char a[N], b[N], c[N];

F unsigned long two(int n) {
  unsigned long s = 0;
  for (int i = 0; i < n; i++)
    s += a[i], s += b[i];
  return s;
}
F unsigned three(int n) {
  unsigned s = 5;
  for (int i = 0; i < n; i++)
    s += a[i], s += b[i], s += c[i];
  return s;
}
F unsigned paths(int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++)
    if (c[i] & 1)
      s += a[i];
    else
      s += b[i];
  return s;
}
F unsigned some(int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++) {
    s += a[i];
    if (c[i] & 1)
      s += b[i];
  }
  return s;
}
F unsigned diff(int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++) {
    s += a[i];
    s += b[i] > c[i] ? b[i] - c[i] : c[i] - b[i];
  }
  return s;
}
// terms that fit a byte together, for units that do not add bytes
F unsigned small(int n) {
  unsigned s = 5;
  for (int i = 0; i < n; i++) {
    s += 13;
    s += c[i] & 7;
  }
  return s;
}
F unsigned masked(int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++)
    s += a[i] & 15, s += b[i] & 31, s += c[i] & 65;
  return s;
}
F unsigned arms(int n) {
  unsigned s = 0;
  for (int i = 0; i < n; i++) {
    if (c[i] & 1)
      s += a[i] & 15;
    s += b[i] & 31;
  }
  return s;
}
F void with_xor(int n) {
  unsigned long long s = 0;
  int x = 0;
  for (int i = 0; i < n; i++)
    s += a[i] >> 1, x ^= c[i];
  U(s), U(x);
}
F void with_or(int n) {
  unsigned s = 0, x = 1;
  for (int i = 0; i < n; i++)
    s += a[i] >> 3, x |= c[i] & 0x5a;
  U(s), U(x);
}
F void with_and(int n) {
  unsigned s = 0;
  unsigned char x = 255;
  for (int i = 0; i < n; i++)
    s += a[i] >> 2, x &= b[i];
  U(s), U(x);
}
F void with_max(int n) {
  unsigned s = 0;
  unsigned char x = 3;
  for (int i = 0; i < n; i++)
    s += a[i] >> 1, x = x > c[i] ? x : c[i];
  U(s), U(x);
}
F void with_sub(int n) {
  unsigned s = 0;
  unsigned char x = 3;
  for (int i = 0; i < n; i++)
    s += a[i] >> 2, x -= c[i];
  U(s), U(x);
}
// the stored values turn out to be constant: their vector must not change the
// length of the last, shorter round
unsigned short in[1100], out[1100];
F unsigned cleared(const unsigned short* restrict p, unsigned short* restrict o, int k) {
  unsigned s = k;
  for (int j = 0; j < 1000; j++) {
    o[j] = (short)(p[j] & 15) - (p[j] & 15);
    s += j - 500;
  }
  return s;
}

int main(void) {
  for (int i = 0; i < N; i++)
    a[i] = 200 + i % 50, b[i] = 255 - i % 3, c[i] = i * 7;
  for (int n = 55; n <= N; n += 67) {
    U(two(n)), U(three(n)), U(paths(n)), U(some(n)), U(diff(n));
    with_xor(n), with_or(n), with_and(n), with_max(n), with_sub(n);
    NL;
  }
  U(small(N)), U(masked(N)), U(arms(N)), NL;
  for (int i = 0; i < 1100; i++)
    out[i] = 7;
  U(cleared(in, out, 507)), U(out[999]), U(out[1000]), NL;
  return 0;
}
