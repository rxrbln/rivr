// memory written as one type, then as another: the last store counts
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define NI __attribute__((noinline))
static char buf[256] __attribute__((aligned(16)));
NI static void* mem(void) {
  void* p = buf;
  __asm__("" : "+r"(p));
  return p;
}

NI float sums(int* ip, float* fp, int n) {
  float r = 0;
  for (int i = 0; i < n; i++) {
    *ip = i;
    *fp = 1.5f + i;
    r += *fp;
  }
  return r;
}
NI void down(int* ip, float* fp, int n) {
  do {
    *fp = n;
    *ip = n;
  } while (--n);
}
NI int again(float* f, int* i) {
  *f = 0;
  *i = 0x05050505;
  *f = 0;
  return ((unsigned char*)f)[0];
}
NI int againJoin(float* f, int* i, int c) {
  *f = 0;
  if (c)
    *i = 0x05050505;
  *f = 0;
  return ((unsigned char*)f)[0];
}
NI int readBack(float* f, int* i) {
  float v = *f;
  *i = 0x07070707;
  *f = v;
  return ((unsigned char*)f)[0];
}
NI void indexed(int* a, float* f, long i) {
  a[i] = 1;
  *f = 2.5f;
  a[i + 1] = 3;
}
NI void groups(int* a, float* f) {
  a[0] = 1;
  f[0] = 0.5f;
  a[1] = 2;
  f[1] = 1.5f;
  a[2] = 3;
  f[2] = 2.5f;
  a[3] = 4;
  f[3] = 3.5f;
}
NI void loop(int* a, float* f, int n) {
  for (int i = 0; i < n; i++) {
    a[i] = i;
    f[i] = i + 0.5f;
  }
}
NI void last(float* f, int* a, int n) {
  for (int i = 0; i < n; i++) {
    *f = i + 1;
    a[i] = i;
  }
}
NI float after(int* a, float* f) {
  int v = *a;
  *f = v;
  return *f + v;
}

int main(void) {
  void* m = mem();
  float* f = m;
  int* i = m;
  I((int)(sums(m, m, 5) * 10));
  I((int)(*f * 100));
  down(m, m, 5);
  I(*i);
  NL;
  I(again(m, m));
  I(againJoin(m, m, 1));
  I(againJoin(m, m, 0));
  *f = 0;
  I(readBack(m, m));
  NL;
  indexed(m, m, 0);
  I((int)(*f * 10));
  I(i[1]);
  groups(m, m);
  for (int k = 0; k < 4; k++)
    I((int)(f[k] * 10));
  loop(m, m, 40);
  I((int)(f[1] * 10));
  I((int)(f[39] * 10));
  NL;
  last(m, m, 3);
  I(i[0]);
  I(i[2]);
  *i = 41;
  I((int)after(m, m));
  NL;
  return 0;
}
