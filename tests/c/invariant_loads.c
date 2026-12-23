// loops that load a value of the same address in each iteration (a global, a
// field, a pointer) as vector loops, unless a store of the loop may change it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"
#define N 100
#define F __attribute__((noinline))
struct S {
  int k;
  float f;
  short h;
  int* p;
};
int G, a[N], b[N];
float x[N];
short w[N];

F void global(int* d, const int* s, int n) { for (int i = 0; i < n; i++) d[i] = s[i] ^ G; }
F void field(int* d, int n, struct S* s) { for (int i = 0; i < n; i++) d[i] ^= s->k; }
F void ffield(float* d, int n, struct S* s) { for (int i = 0; i < n; i++) d[i] *= s->f; }
F void hfield(short* d, int n, struct S* s) { for (int i = 0; i < n; i++) d[i] += s->h; }
F void pointer(int* d, int n, struct S* s) { for (int i = 0; i < n; i++) s->p[i] = d[i] + 1; }
F void two(int* d, int n, struct S* s) { for (int i = 0; i < n; i++) d[i] = (d[i] ^ s->k) + G; }
F int sum(const int* d, int n, struct S* s) { int t = 0; for (int i = 0; i < n; i++) t += d[i] ^ s->k; return t; }
F void down(int* d, int n, struct S* s) { while (n--) *d++ += s->k; }
F void cond(int* d, int n, int* s) { for (int i = 0; i < n; i++) if (d[i] > 50) d[i] += *s; }

static void show(void) {
  unsigned h = 0;
  for (int i = 0; i < N; i++) {
    h = h * 31 + a[i];
    h = h * 31 + (int)x[i];
    h = h * 31 + w[i];
    a[i] = i * 3;
    b[i] = i * 77 - 1000;
    x[i] = i;
    w[i] = -i;
  }
  U(h);
}
int main(void) {
  struct S s = {5, 2, 7, a};
  show();
  G = 9;
  for (int n = 0; n < 60; n = n * 2 + 1) {
    global(a, b, n), show(), field(a, n, &s), show(), ffield(x, n, &s), hfield(w, n, &s), show();
    pointer(b, n, &s), show(), two(a, n, &s), show(), I(sum(b, n, &s)), down(a, n, &s), show();
    cond(a, n, &s.k), show();
    NL;
  }
  // the value among the stored ones, and next to them
  field(a, 40, (struct S*)&a[17]), show();
  field(a + 1, 40, (struct S*)a), show(), field(a, 40, (struct S*)&a[40]), show(), field(a, 40, (struct S*)&a[39]), show();
  cond(a, 90, &a[30]), show(), down(a, 80, (struct S*)&a[79]), show();
  hfield(w, 60, (struct S*)&w[26]), show(), global(&G, b, 1), I(G), show();
  // nothing loaded in a loop without iterations
  field(a, 0, 0), ffield(x, -1, 0), down(a, 0, 0), I(sum(a, 0, 0)), show();
  NL;
  return 0;
}
