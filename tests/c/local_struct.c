// a structure helpers fill by its address, kept in registers in the loop;
// shifts by the width less a count
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <limits.h>
#include "rt.h"

#define BITS (CHAR_BIT * sizeof(unsigned long))

struct reader {
  unsigned long bits;
  unsigned used, pos;
  const unsigned char* src;
  unsigned long last[3];
};

static unsigned long take(struct reader* r, unsigned n) {
  unsigned long v = r->bits << (r->used & (BITS - 1)) >> ((BITS - n) & (BITS - 1));
  r->used += n;
  return v;
}

static void refill(struct reader* r) {
  if (r->used < 8)
    return;
  while (r->used >= 8) {
    r->bits = r->bits << 8 | r->src[r->pos++ & 15];
    r->used -= 8;
  }
}

static void open(struct reader* r, const unsigned char* src, unsigned skip) {
  *r = (struct reader){0};
  r->src = src;
  if (skip > 7)
    skip = 7;
  for (unsigned k = 0; k < sizeof r->bits; k++)
    r->bits = r->bits << 8 | src[r->pos++ & 15];
  r->used = skip;
  for (int k = 0; k < 3; k++)
    r->last[k] = src[k] + skip;
  refill(r);
}

__attribute__((noinline)) unsigned long decode(const unsigned char* src, unsigned skip, int n, unsigned* out) {
  struct reader r;
  unsigned long h = 0;
  unsigned seed[3];
  open(&r, src, skip);
  h += take(&r, 3);
  refill(&r);
  h += take(&r, 5);
  refill(&r);
  while (n-- > 0) {
    unsigned long v = take(&r, 1 + (unsigned)n % 7);
    r.last[2] = r.last[1];
    r.last[1] = r.last[0];
    r.last[0] = v;
    h = (h * 33 + v + r.last[2]) & 0xffffff;
    refill(&r);
  }
  for (int k = 0; k < 3; k++)
    seed[k] = (unsigned)r.last[k];
  *out = seed[0] | seed[1] << 8 | seed[2] << 16;
  return h;
}

__attribute__((noinline)) unsigned long top(unsigned long x, unsigned m, unsigned n) { return x >> (BITS - m - n); }
__attribute__((noinline)) unsigned long rot(unsigned long x, unsigned n) { return x << n | x >> (BITS - n); }
__attribute__((noinline)) long topS(long x, long n) { return x >> ((BITS - n) & (BITS - 1)); }

int main(void) {
  static const unsigned char src[16] = {0x9e, 0x37, 0x79, 0xb9, 0x7f, 0x4a, 0x7c, 0x15, 1, 0xff, 0x80, 0, 0x55, 0xaa, 3, 0xc4};
  unsigned out, bad = 0;
  U(decode(src, 0, 100, &out)), U(out), NL;
  U(decode(src, 9, 1000, &out)), U(out), NL;
  U(decode(src, 3, 0, &out)), U(out), NL;
  unsigned long x = ~0ul / 3 * 2 + 5;
  for (unsigned n = 1; n < BITS; n++) {
    unsigned long want = 0;
    for (unsigned k = 0; k < n; k++)
      want = want << 1 | (x >> (BITS - 1 - k) & 1);
    bad += top(x, 0, n) != want;
    bad += n > 2 && top(x, 2, n - 2) != want;
    bad += rot(x, n) != (x << n | want);
    bad += ((unsigned long)topS((long)x, n) ^ want) != (~0ul << (n - 1) << 1);
  }
  U(bad), NL;
  return 0;
}
