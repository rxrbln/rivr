// loops over pointers and several counters as vector loops, byte swaps in
// lanes: every length, unequal ends, overlap, values used after the loop
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
#define NI __attribute__((noinline))

struct rgb {
  u8 r, g, b;
};

NI static void add(u32* d, const u32* s, const u32* e) {
  while (s < e)
    *d++ = *s++ + 1;
}
NI static u8* flip(u8* d, const u8* s, const u8* e) {
  for (; s != e; ++s)
    *d++ = *s ^ 0x55;
  return d;
}
// entered straight from a branch
NI static void behind(u8* d, const u8* s, const u8* e, int on) {
  if (on)
    while (s < e)
      *d++ = *s++ + 9;
  else
    d[0] = 1;
}
NI static u32 sum(const u32* p, const u32* e) {
  u32 t = 0;
  for (; p != e; p++)
    t += *p;
  return t;
}
NI static int cells(const u8** cell, int n, const u8* data, const u8* p, const u8* e, u16 mask) {
  while (p < e) {
    cell[n] = data + (mask & (p[0] << 8 | p[1]));
    p += 2;
    n++;
  }
  return n;
}
NI static int counted(u32* cell, int n, const u8* p, int lim, u16 mask, const u8** end) {
  for (int j = 0; j < lim; j++) {
    cell[n] = 7 + (mask & (p[0] << 8 | p[1]));
    p += 2;
    n++;
  }
  *end = p;
  return n;
}
NI static void swap16(u16* d, const u16* s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = __builtin_bswap16(s[i]);
}
NI static void swap32(u32* d, const u32* s, const u32* e) {
  while (s < e)
    *d++ = __builtin_bswap32(*s++);
}
NI static void swap64(u64* d, const u64* s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = __builtin_bswap64(s[i]) ^ 1;
}
NI static void widen(u64* d, const u32* s, int n, u32 m) {
  for (int i = 0; i < n; i++)
    d[i] = (__builtin_bswap32(s[i]) | m) + 1ull;
}
NI static void gray(u8* d, const struct rgb* p, const struct rgb* e) {
  for (; p < e; p++)
    *d++ = (u8)((p->r * 77 + p->g * 150 + p->b * 29) >> 8);
}
NI static void back(u32* d, const u32* s, int n) {
  u32* q = d + n;
  for (int i = 0; i < n; i++)
    *--q = s[i];
}
NI static void every2(u16* d, const u16* p, const u16* e) {
  for (; p < e; p += 2)
    *d++ = *p;
}
// the step comes before the test: used there alone, in the body, after the loop
NI static void ahead(u32* d, const u32* s, const u32* e) {
  const u32* p;
  while (p = s++, p < e)
    *d++ = *p + 2;
}
NI static void olds(u32* d, const u32* p, const u32* e, u32 k) {
  u32 o;
  while (o = k, k += 3, p < e)
    *d++ = *p++ + o;
}
NI static void next(u32* d, const u32* s, const u32* e) {
  while (s++ < e)
    *d++ = *s ^ 5;
}
NI static u32* past(u32* d, const u32* p, const u32* e) {
  u32* q;
  while (q = d++, p < e)
    *q = *p++ + 2;
  return d;
}
// the index wraps around
NI static void wraps(u8* d, const u8* s, int n) {
  u8 k = 250;
  for (int i = 0; i < n; i++)
    d[k++] ^= s[i];
}

static u8 in[600], out[300];
static u16 s16[80], w16[80];
static u32 s32[80], w32[80];
static u64 s64[80], w64[80];

static u32 mix(u32 h, u64 v) {
  h = (h ^ (u32)v) * 16777619u;
  return (h ^ (u32)(v >> 32)) * 16777619u;
}
#define HASH(a)                                    \
  do {                                             \
    for (u32 q = 0; q < sizeof a / sizeof *a; q++) \
      h[k] = mix(h[k], a[q]);                      \
    k++;                                           \
  } while (0)

static void fill(void) {
  u32 state = 1;
  for (u32 i = 0; i < sizeof in; i++) {
    state = state * 1103515245u + 12345u;
    in[i] = (u8)(state >> 16);
  }
  for (u32 i = 0; i < 80; i++) {
    s16[i] = (u16)(in[2 * i] * 257 + in[i]);
    s32[i] = in[i] * 0x01020305u + in[i + 9];
    s64[i] = in[i] * 0x0102030405060708ull + in[i + 5];
  }
}

int main(void) {
  static const u8* ptr[80];
  static u32 off[80];
  u32 h[24] = {0};
  int k = 0;
  fill();
  for (int n = 0; n < 45; n++) {
    k = 0;
    add(w32 + 1, s32, s32 + n);
    HASH(w32);
    h[k] += (u32)(flip(out + 3, in + 1, in + 1 + n) - out);
    HASH(out);
    h[k++] += sum(s32 + 1, s32 + 1 + n);
    behind(out + 1, in, in + n, n != 7);
    HASH(out);
    int c = cells(ptr, 3, in, in + 2, in + 2 + 2 * n - (n > 5 && n % 3 == 0), 0x1ff);
    for (int i = 3; i < c; i++)
      off[i] = (u32)(ptr[i] - in);
    h[k] += (u32)c;
    HASH(off);
    const u8* end;
    h[k] += (u32)counted(w32, 2, in + 4, n, 0x7ff3, &end);
    h[k] += (u32)(end - in);
    HASH(w32);
    swap16(w16 + 1, s16, n);
    HASH(w16);
    swap32(w32, s32, s32 + n);
    HASH(w32);
    swap64(w64, s64, n);
    HASH(w64);
    widen(w64, s32, n, 0x80000001u);
    HASH(w64);
    gray(out, (const struct rgb*)in, (const struct rgb*)in + n);
    HASH(out);
    back(w32, s32, n);
    HASH(w32);
    every2(w16, s16, s16 + n);
    HASH(w16);
    wraps(out, in, n);
    HASH(out);
    ahead(w32, s32, s32 + n);
    HASH(w32);
    olds(w32 + 1, s32, s32 + n, n);
    HASH(w32);
    next(w32, s32, s32 + n);
    HASH(w32);
    h[k] += (u32)(past(w32 + 2, s32, s32 + n) - w32);
    HASH(w32);
    // overlapping: each store reaches a later load
    add(w32 + 1, w32, w32 + n);
    swap32(w32 + 2, w32, w32 + n);
    flip(out + 1, out, out + n);
    HASH(w32);
    HASH(out);
  }
  for (int i = 0; i < k; i++)
    U(h[i]);
  NL;
  return 0;
}
