// loops that keep a counter or a sum in memory as vector loops: every
// length, data over the value itself, no iteration through a null pointer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define NI __attribute__((noinline))

struct cells {
  int n;
  u8 k;
  _Alignas(4) u32 sum;  // (m68k: 2)
  u16 size[4];
};

NI static void collect(struct cells* c, const u8** cell, const u8* data, const u8* p, const u8* e, u16 mask) {
  while (p < e) {
    cell[c->n] = data + (mask & (p[0] << 8 | p[1]));
    p += 2;
    c->n++;
  }
}
NI static void behind(struct cells* c, u32* d, const u8* s, int n, int on) {
  if (on)
    for (int i = 0; i < n; i++) {
      d[c->n] = s[i] + 1u;
      c->n++;
    }
  else
    c->n = -1;
}
NI static void total(struct cells* c, const u32* a, int n) {
  for (int i = 0; i < n; i++)
    c->sum += a[i];
}
NI static void bytes(struct cells* c, u8* d, const u8* s, int n) {
  for (int i = 0; i < n; i++)
    d[c->k++] = s[i] ^ 0x2a;
}
NI static void two(struct cells* c, u8* d, const u8* s, int n) {
  for (int i = 0; i < n; i++) {
    d[c->n++] = s[i] ^ 0x15;
    c->sum += 3;
  }
}

static u8 in[600], out[300];
static u32 w32[100], s32[80];

static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }

int main(void) {
  static const u8* ptr[80];
  static u32 over[128];
  u32 state = 1, h[8] = {0};
  for (u32 i = 0; i < sizeof in; i++) {
    state = state * 1103515245u + 12345u;
    in[i] = (u8)(state >> 16);
  }
  for (u32 i = 0; i < 80; i++)
    s32[i] = in[i] * 0x01020305u + in[i + 9];
  for (int n = 0; n < 45; n++) {
    struct cells c = {2, 250, 7, {0}};
    collect(&c, ptr, in, in + 2, in + 2 + 2 * n, 0x1ff);
    for (int i = 2; i < c.n; i++)
      h[0] = mix(h[0], (u32)(ptr[i] - in));
    behind(&c, w32, in + 3, n, 1);
    total(&c, s32 + 1, n);
    bytes(&c, out, in + 5, n);
    h[1] = mix(h[1], c.n);
    h[1] = mix(h[1], c.k);
    h[1] = mix(h[1], c.sum);
    two(&c, out, in + n, n);
    h[2] = mix(h[2], c.sum + (u32)c.n);
    for (int i = 0; i < 100; i++)
      h[3] = mix(h[3], w32[i]);
    for (int i = 0; i < 300; i++)
      h[4] = mix(h[4], out[i]);
    behind(&c, w32, in, n, 0);
    h[5] = mix(h[5], (u32)c.n);
    // the sum is one of the summands, the stores go over the counter
    for (int i = 0; i < 64; i++)
      over[i] = s32[i];
    struct cells* o = (struct cells*)(over + 16);
    total(o, over, n);
    h[6] = mix(h[6], o->sum);
    o->n = 0;
    struct cells* q = (struct cells*)(void*)(over + 40);
    q->k = 0;
    bytes(q, (u8*)&q->k - n / 2, in, n < 9 ? n : 9);
    h[7] = mix(h[7], q->k);
  }
  collect(0, ptr, in, in, in, 1);
  total(0, s32, 0);
  bytes(0, out, in, 0);
  for (int i = 0; i < 8; i++)
    U(h[i]);
  NL;
  return 0;
}
