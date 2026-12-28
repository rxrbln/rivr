// Stores to a local array through an address computed as an integer, its index
// a value just stored: the array's reads see them
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define F __attribute__((noinline))
typedef __SIZE_TYPE__ word;
short g;
F int one(int x) {
  unsigned char t[8] = {0};
  g = x;
  *(unsigned char*)((word)t + (g & 7)) = 5;
  return t[0] + t[1] * 10 + t[2] * 100;
}
F int two(int x, int y) {
  unsigned char t[8] = {0};
  g = x;
  word p = (word)t + (g & 3);
  if (y)
    p += 4;
  *(unsigned char*)p = 6;
  return t[0] + t[4] * 10;
}
F int below(int x) {
  unsigned char t[8] = {0};
  g = x;
  *(unsigned char*)((word)(t + 7) - (g & 7)) = 5;
  return t[0] + t[6] * 10 + t[7] * 100;
}
F void out(unsigned char* p) { I(p[1]); }
// the address goes out, but later
F int later(int x) {
  unsigned char t[8] = {0};
  g = x;
  *(unsigned char*)((word)t + (g & 7)) = 5;
  int r = t[1] * 10 + t[2];
  out(t);
  return r;
}
// an array nobody else has, read by another index
static unsigned char s[8];
F int global(int x, int y) {
  s[0] = s[1] = 0;
  g = x;
  *(unsigned char*)((word)s + (g & 7)) = 7;
  return s[0] + s[1] * 10;
}
// the index in memory is carried round the loop, the address goes out behind it
F int carried(unsigned char* k, int x, int n, const unsigned char* p) {
  unsigned char t[4] = {7, 0, 0, 0};
  int r = 0, i = 0;
  do {
    if (*p == 77)
      break;
    *(unsigned char*)((word)t + (*k & 3)) = 5;
    r = r * 10 + t[0];
    *k = x;
    t[0] = r;
    p++;
  } while (++i < n);
  out(t);
  return r;
}
// a call that only reads the array between the address and the store
static int sum;
static F void peek(unsigned char* p) { sum += p[1]; }
F int peeked(int x, int y) {
  unsigned char t[8] = {0};
  g = x;
  word p = (word)t + (g & 7);
  peek(t);
  if (!y)
    return 0;
  t[0] = 1;
  *(unsigned char*)p = 5;
  return t[0];
}
// an index of a hundred parts, a step of the address for each value just stored
static long w[8];
#define S4(v, i) ((v[i] + v[i + 1]) + (v[i + 2] + v[i + 3]))
#define S16(v, i) ((S4(v, i) + S4(v, i + 4)) + (S4(v, i + 8) + S4(v, i + 12)))
F int wide(const long* v, int c) {
  unsigned char t[64] = {1};
  w[0] = S16(v, 0), w[1] = S16(v, 16), w[2] = S16(v, 32), w[3] = S16(v, 48);
  w[4] = S16(v, 64), w[5] = S16(v, 80), w[6] = S16(v, 96), w[7] = S16(v, 112);
  unsigned char* p = t;
  if (c)
    p += w[0], p += w[1], p += w[2], p += w[3], p += w[4], p += w[5], p += w[6];
  else
    p += w[7], p += w[6], p += w[5], p += w[4], p += w[3], p += w[2], p += w[1];
  *p = 5;
  return t[0];
}
int main(void) {
  for (int i = 0; i < 3; i++)
    I(one(i)), I(two(i, i & 1)), I(below(i)), I(later(i)), I(global(i, 1)), NL;
  unsigned char k = 0;
  I(carried(&k, 0, 3, (const unsigned char*)"abcd")), I(peeked(0, 1)), I(peeked(1, 1)), NL;
  static long v[128];
  I(wide(v, 0)), I(wide(v, 1)), v[0] = 1, I(wide(v, 0)), I(wide(v, 1)), NL;
  return 0;
}
