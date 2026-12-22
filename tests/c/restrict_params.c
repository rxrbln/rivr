// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Accesses through a restrict parameter do not overlap those through others.
// codegen: x86-64 - sums ops<=9
// codegen: x86-64 - advanced ops<=16
// codegen: x86-64 - stepped ops<=10
#include "rt.h"

#define FN __attribute__((noinline))
FN void sums(unsigned char* restrict d, const unsigned char* restrict s) {
  d[0] = s[0] + s[1];
  d[1] = s[1] + s[0];
  d[2] = s[0] - s[1];
}
FN void rows(unsigned char* restrict d, const unsigned char* restrict s, int ds, int ss, int h) {
  for (int i = 0; i < h; i++) {
    d[0] = (s[-1] + s[0] + s[1]) / 3;
    d[1] = (s[0] + s[1] + s[2]) / 3;
    d += ds;
    s += ss;
  }
}
FN void advanced(int* restrict d, const int* restrict s, int n, int m) {
  d[0] = s[0];
  d[1] = -s[0];
  d += n;
  s += m;
  *d++ = s[1];
  *d++ = ~s[1];
}
FN void stepped(int* restrict d, const int* restrict s) {
  *d++ = s[0];
  *d++ = s[0];
  *d++ = s[0] + 1;
  *d++ = s[0];
}
int g = 5;
FN int global(int* restrict p) {
  int a = g;
  *p = 7;
  return a + g;
}

// Not restrict any more: the parameter takes another pointer's value.
FN int taken(int* restrict p, int* q) {
  *p = 1;
  p = q;
  *q = 2;
  *p += 3;
  return *q;
}
FN int through(int* restrict p, int* q) {
  int** pp = &p;
  *pp = q;
  *q = 2;
  *p += 3;
  return *q;
}
// One pointer computed from two of them.
FN int mixed(int* restrict p, int* q) {
  long n = p - q;
  *p = 1;
  q[n] += 4;
  return *p;
}
// Several pointers derived from one.
FN int derived(int* restrict p, int n) {
  int *a = p + n, *b = p + 1;
  *a = 3;
  *b = 9;
  return *a + p[n];
}
// The element's qualifier, not the parameter's.
FN int elements(int* restrict v[], int** w) {
  *v[0] = 1;
  int* x = w[0];
  w[0] = w[1];
  return *v[0] + *x;
}
FN int inner(int* restrict p, int* restrict q) {
  *p = 2;
  *q = 3;
  return *p;
}
// Loops need no check of an overlap.
// codegen: x86-64 - increment ops<=65
FN void increment(int* restrict d, const int* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i] + 1;
}
FN int outer(int* a, int* b) { return inner(a, b) + *a; }

int main() {
  unsigned char s[40], d[40];
  for (int i = 0; i < 40; i++) {
    s[i] = i * 37 + 11;
    d[i] = 0;
  }
  sums(d, s);
  rows(d + 4, s + 1, 5, 6, 6);
  for (int i = 0; i < 40; i++)
    I(d[i]);
  NL;
  int a = 0, b = 0, v[4] = {1, 2, 3, 4};
  int t[4];
  stepped(t, v);
  I(t[0] + t[1] * 10 + t[2] * 100 + t[3] * 1000);
  I(global(&a));
  I(taken(&a, &b));
  I(taken(&a, &a));
  I(through(&a, &b));
  I(mixed(v + 2, v));
  I(derived(v, 1));
  I(derived(v, 3));
  int* w[2] = {&a, &b};
  I(elements(w, w));
  I(outer(&a, &b));
  int o[9] = {0};
  advanced(o, v, 3, 2);
  increment(o + 5, v, 4);
  for (int i = 0; i < 9; i++)
    I(o[i]);
  NL;
  return 0;
}
