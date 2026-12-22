// members below their natural alignment
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
struct In {
  int a, b;
  double d;
};
struct __attribute__((packed)) S {
  char c;
  int i;
  short s;
  double d;
  long long l;
  float f;
  float v[4];
  struct In in;
  union {
    float uf;
    unsigned ui;
  } u;
};
struct S g[3];
#pragma pack(push, 2)
struct T {
  short s;
  double d;
  long long l;
};
#pragma pack(pop)
__attribute__((noinline)) void set(struct S* p, int n) {
  p->c = n;
  p->i = n * 1000;
  p->s = -n;
  p->d = n + 0.5;
  p->l = n * 10000000000;
  p->f = n + 0.25f;
  for (int k = 0; k < 4; k++)
    p->v[k] = n * k;
  p->in.a = n + 7;
  p->in.d = n * 0.125;
  p->u.uf = 1.0f;
}
__attribute__((noinline)) double sum(struct S* p) {
  float s = 0;
  for (int k = 0; k < 4; k++)
    s += p->v[k];
  p->d += p->f;
  p->l++;
  return s + p->d;
}
__attribute__((noinline)) void copy(struct S* p, struct In* in) {
  p[1].in = *in;
  *in = p[0].in;
}
__attribute__((noinline)) double pack2(struct T* t) {
  t->d *= 2;
  t->l = -t->l;
  return t->d;
}
int main(void) {
  I(sizeof(struct S)), I(sizeof(struct T)), NL;
  for (int k = 0; k < 3; k++)
    set(g + k, k + 1);
  for (int k = 0; k < 3; k++) {
    struct S* p = g + k;
    double d = sum(p);
    I(d * 100), I(p->c), I(p->i), I(p->s), I(p->d * 100), I(p->l), I(p->f * 100), I(p->in.a), I(p->in.d * 1000), U(p->u.ui), NL;
  }
  struct In in = {3, 0, 4.5};
  copy(g, &in);
  I(in.a), I(in.d * 1000), I(g[1].in.a), I(g[1].in.d * 10), NL;
  struct T t[2] = {{1, 2.5, 3}, {4, 5.5, 6}};
  I(pack2(t + 1) * 10), I(t[1].l), I(t[0].l), NL;
}
