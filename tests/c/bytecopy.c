// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// Copies of consecutive bytes and halfwords, which may become wide ones: also where source and destination overlap.
#include "rt.h"

typedef unsigned char u8;
typedef unsigned short u16;
#define N __attribute__((noinline))

N void read_first(u8* d, const u8* s) {
  u8 a = s[0], b = s[1], c = s[2], e = s[3];
  d[0] = a, d[1] = b, d[2] = c, d[3] = e;
}
N void one_by_one(u8* d, const u8* s) { d[0] = s[0], d[1] = s[1], d[2] = s[2], d[3] = s[3]; }
N void apart(u8* restrict d, const u8* restrict s) {
  d[0] = s[0], d[1] = s[1], d[2] = s[2], d[3] = s[3];
  d[4] = s[4], d[5] = s[5], d[6] = s[6], d[7] = s[7];
}
N void backwards(u8* restrict d, const u8* restrict s) { d[3] = s[3], d[2] = s[2], d[1] = s[1], d[0] = s[0]; }
N void turned(u8* restrict d, const u8* restrict s) { d[0] = s[3], d[1] = s[2], d[2] = s[1], d[3] = s[0]; }
N void words(u16* restrict d, const u16* restrict s) { d[1] = s[3], d[2] = s[4], d[3] = s[5], d[4] = s[6]; }
N void with_gap(u8* restrict d, const u8* restrict s) { d[0] = s[0], d[1] = s[1], d[3] = s[3], d[4] = s[4], d[5] = s[5]; }
N void twice(u8* restrict d, const u8* restrict s) { d[0] = s[0], d[1] = s[1], d[1] = s[1], d[2] = s[2]; }
N int used(u8* restrict d, const u8* restrict s) {
  u8 a = s[0], b = s[1];
  d[0] = a, d[1] = b;
  return a * 256 + b;
}
N int between(u8* d, u8* s, u8* other) {
  u8 a = s[0], b = s[1];
  *other = 'x';
  u8 c = s[2], e = s[3];
  d[0] = a, d[1] = b;
  int r = *other;
  d[2] = c, d[3] = e;
  return r;
}
N void words8(u8* d, const u8* s, int n) {
  for (int i = 0; i + 8 <= n; i += 8) {
    unsigned long long v = 0;
    for (int k = 0; k < 8; k++)
      v |= (unsigned long long)s[i + k] << 8 * k;
    for (int k = 0; k < 8; k++)
      d[i + k] = (u8)(v >> 8 * k);
  }
}
N unsigned unpack(const u8* s, long i) { return s[i] | s[i + 1] << 8 | s[i + 2] << 16 | (unsigned)s[i + 3] << 24; }
N void pack(u8* d, long i, unsigned v) { d[i] = (u8)v, d[i + 1] = (u8)(v >> 8), d[i + 2] = (u8)(v >> 16), d[i + 3] = (u8)(v >> 24); }
N unsigned unpack_half(const u16* s, int i) { return s[i - 1] | (unsigned)s[i] << 16; }
// these indexes wrap around within a ring
N unsigned unpack_ring(const u8* s, u8 i) {
  return s[i] | s[(u8)(i + 1)] << 8 | s[(u8)(i + 2)] << 16 | (unsigned)s[(u8)(i + 3)] << 24;
}
N void pack_ring(u8* d, u8 i, unsigned v) {
  d[i] = (u8)v, d[(u8)(i + 1)] = (u8)(v >> 8), d[(u8)(i + 2)] = (u8)(v >> 16), d[(u8)(i + 3)] = (u8)(v >> 24);
}
N void copy_ring(u8* restrict d, u8 i, const u8* restrict s, u8 j) {
  d[i] = s[j], d[(u8)(i + 1)] = s[(u8)(j + 1)], d[(u8)(i + 2)] = s[(u8)(j + 2)], d[(u8)(i + 3)] = s[(u8)(j + 3)];
}
// the copied bytes are the value of a float
N double through(double* d, const double* s) {
  u8* b = (u8*)d;
  const u8* a = (const u8*)s;
  double old = *d;
  u8 c = a[0], e = a[1], f = a[2], g = a[3], h = a[4], i = a[5], j = a[6], k = a[7];
  b[0] = c, b[1] = e, b[2] = f, b[3] = g, b[4] = h, b[5] = i, b[6] = j, b[7] = k;
  return *d - old;
}

static u8 buf[64], ring[2][256];
static void fill(void) {
  for (int i = 0; i < 64; i++)
    buf[i] = (u8)('A' + i % 26);
}
static void show(const char* name, int r) {
  u8 text[33];
  for (int i = 0; i < 32; i++)
    text[i] = buf[i];
  text[32] = 0;
  putstr(name), putstr(" "), putstr((const char*)text), putstr(" "), I(r), NL;
}

int main(void) {
  for (int k = 0; k < 5; k++) {
    fill(), read_first(buf + 8 + k, buf + 8), show("first", k);
    fill(), read_first(buf + 8, buf + 8 + k), show("first", -k);
    fill(), one_by_one(buf + 8 + k, buf + 8), show("each", k);
    fill(), one_by_one(buf + 8, buf + 8 + k), show("each", -k);
    fill(), show("between", between(buf + 20, buf + 8, buf + 7 + k));
    fill(), show("between", between(buf + 20, buf + 8, buf + 19 + k));
  }
  fill(), apart(buf + 1, buf + 14), show("apart", 0);
  fill(), backwards(buf + 1, buf + 14), show("backwards", 0);
  fill(), turned(buf + 1, buf + 14), show("turned", 0);
  fill(), words((u16*)buf, (u16*)buf + 6), show("words", 0);
  fill(), with_gap(buf + 1, buf + 14), show("gap", 0);
  fill(), twice(buf + 1, buf + 14), show("twice", 0);
  fill(), show("used", used(buf + 1, buf + 14));
  fill(), words8(buf + 1, buf + 27, 24), show("words8", 0);
  fill(), pack(buf, 9, unpack(buf, 3)), pack(buf, 0, unpack(buf, 30) + 0x01010101), show("indexed", 0);
  u16 w[4] = {0x1111, 0x2222, 0x3333, 0x4444};
  U(unpack_half(w, 2)), NL;
  for (int i = 0; i < 256; i++)
    ring[0][i] = (u8)i, ring[1][i] = 0;
  for (int i = 250; i < 260; i++)
    U(unpack_ring(ring[0], (u8)i)), putstr(" ");
  pack_ring(ring[1], 254, 0x04030201), copy_ring(ring[1], 253, ring[0], 255);
  for (int i = 252; i < 258; i++)
    I(ring[1][(u8)i]), putstr(" ");
  NL;
  double x[2] = {1.5, 4};
  double gain = through(x, x + 1);
  putd(gain), putstr(" "), putd(x[0]), NL;
  return 0;
}
