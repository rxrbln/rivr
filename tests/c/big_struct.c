// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// copies of large structures are loops, constant literals need no object
// codegen: x86-64 - words bytes<=175
// codegen: x86-64 - bytes bytes<=165
// codegen: x86-64 - literal bytes<=125
// codegen: x86-64 - chain bytes<=340
// codegen: arm - words bytes<=100
#include "rt.h"

#define FN __attribute__((noinline))
typedef unsigned char u8;
typedef struct { int a, b[700]; u8 c; } W;
typedef struct { u8 b[1027]; } B;
typedef struct { short h; u8 b[601]; } H;
typedef struct __attribute__((packed)) { u8 x; W w; } P;
typedef union { W w; struct { short s; H h; } o; u8 raw[sizeof(W)]; } N;
typedef struct { unsigned f : 5, g : 11; int v[90]; const char *s; } F;

FN void words(W *d, const W *s) { *d = *s; }
FN void bytes(B *d, const B *s) { *d = *s; }
FN void halves(H *d, const H *s) { *d = *s; }
FN void literal(W *d) { *d = (W){.a = 5, .c = 7}; }
FN void self(W *d) { *d = (W){.a = d->b[3], .b = {d->a, 2, d->c}}; }
FN void packed(P *d, const W *s) {
  d->w = *s;
  d->x = 9;
}
FN W result(const W *s, int k) {
  W w = *s;
  w.b[k] += k;
  return w;
}
FN int value(W w, int k) { return w.b[k] + w.a + w.c; }
FN void vol(volatile W *d, const W *s) { *d = *s; }
FN void chain(W *a, W *b) { *a = *b = (W){.a = 1, .b = {[699] = 3}}; }
FN void unions(N *n, const H *h) {
  n->o.h = *h;
  n->o.s = -2;
}
FN void lit_union(N *n) { n->w = (W){.b = {4, 5}}; }
FN void fields(F *f, int two) {
  f[0] = (F){.f = 3, .g = 1000, .s = "text"};
  f[1] = (F){.f = two, .v = {two}};
}
FN void elems(W *a, int i, int j) { a[i++] = a[j]; }

static unsigned hash(const void *p, unsigned n, unsigned size) {
  unsigned h = 1;
  for (unsigned i = 0; i < n; i++)
    h = h * 31 + (size == 1 ? ((const u8 *)p)[i] : ((const unsigned *)p)[i]);
  return h;
}
#define H(x) U(hash(x, sizeof(x) / sizeof(x)[0], sizeof(x)[0]))
static W w[4];
static B b[2];
static H h[2];
static P p[2];
static N n[2];
static F f[2];

int main(void) {
  for (unsigned i = 0; i < 700; i++)
    w[0].b[i] = (int)(i * 2654435761u);
  w[0].a = 77, w[0].c = 200;
  for (unsigned i = 0; i < sizeof b[0]; i++)
    b[0].b[i] = (u8)(i * 7 >> 2);
  for (unsigned i = 0; i < sizeof h[0].b; i++)
    h[0].b[i] = (u8)(i * 11 >> 1);
  h[0].h = -300;
  words(w + 1, w), I(w[1].a), I(w[1].c), H(w[1].b);
  words(w, w), I(w[0].a), H(w[0].b);
  bytes(b + 1, b), H(b[1].b);
  halves(h + 1, h), I(h[1].h), H(h[1].b);
  NL;
  self(w + 1), I(w[1].a), I(w[1].b[0]), I(w[1].b[1]), I(w[1].b[2]), I(w[1].c), H(w[1].b);
  literal(w + 1), I(w[1].a), I(w[1].c), H(w[1].b);
  packed(p + 1, w), I(p[1].x), I(p[1].w.a), I(p[1].w.c), I(p[1].w.b[699]), I(p[0].x);
  NL;
  w[2] = result(w, 12), I(w[2].b[12] - w[0].b[12]), I(w[2].c), H(w[2].b);
  I(value(w[2], 3) - w[0].b[3]);
  vol(w + 3, w), I(w[3].a), I(w[3].c), H(w[3].b);
  chain(w + 1, w + 3), I(w[1].b[699]), I(w[3].a), H(w[1].b), H(w[3].b);
  NL;
  unions(n + 1, h), I(n[1].o.s), I(n[1].o.h.h), H(n[1].o.h.b);
  lit_union(n + 1), I(n[1].w.a), I(n[1].w.b[1]), H(n[1].w.b);
  fields(f, 2), I(f[0].f), I(f[0].g), I(f[0].s[2]), I(f[1].f), I(f[1].g), I(f[1].v[0]), I(f[1].v[1]), I(!f[1].s);
  elems(w, 1, 2), I(w[1].a), H(w[1].b);
  NL;
  return 0;
}
