/* byte order idioms: swaps by masks and by terms, words read and written byte by byte
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef unsigned long long u64;
typedef unsigned u32;
typedef unsigned char u8;
#define NI __attribute__((noinline))

NI static u64 swap_masks(u64 x) {
  x = (x << 32) | (x >> 32);
  x = ((x & 0x0000ffff0000ffffull) << 16) | ((x & 0xffff0000ffff0000ull) >> 16);
  return ((x & 0x00ff00ff00ff00ffull) << 8) | ((x & 0xff00ff00ff00ff00ull) >> 8);
}
NI static u64 swap_terms(u64 x) {
  return ((x & 0xffull) << 56) | ((x & 0xff00ull) << 40) | ((x & 0xff0000ull) << 24) | ((x & 0xff000000ull) << 8) |
         ((x >> 8) & 0xff000000ull) | ((x >> 24) & 0xff0000ull) | ((x >> 40) & 0xff00ull) | (x >> 56);
}
NI static u32 swap32_masks(u32 x) {
  x = ((x & 0x0000ffff) << 16) | ((x & 0xffff0000) >> 16);
  return ((x & 0x00ff00ff) << 8) | ((x & 0xff00ff00) >> 8);
}
/* the first step alone, its result used twice */
NI static u32 halves(u32 x, u32* h) {
  x = ((x & 0x0000ffff) << 16) | ((x & 0xffff0000) >> 16);
  *h = x;
  return ((x & 0x00ff00ff) << 8) | ((x & 0xff00ff00) >> 8);
}
NI static u64 get8_plus(const u8* p) {
  return ((u64)p[0] << 56) + ((u64)p[1] << 48) + ((u64)p[2] << 40) + ((u64)p[3] << 32) + ((u64)p[4] << 24) +
         ((u64)p[5] << 16) + ((u64)p[6] << 8) + (u64)p[7];
}
NI static u64 get8_pair(const u8* p, int add) {
  u32 hi = ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
  u32 lo = ((u32)p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
  return add ? ((u64)hi << 32) + lo : ((u64)hi << 32) | lo;
}
/* halves in little-endian order, each big endian: no single swap */
NI static u64 get8_mixed(const u8* p) {
  u32 a = ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
  u32 b = ((u32)p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
  return ((u64)b << 32) | a;
}
NI static u64 get8_le(const u8* p) {
  return ((u64)p[7] << 56) | ((u64)p[6] << 48) | ((u64)p[5] << 40) | ((u64)p[4] << 32) | ((u64)p[3] << 24) |
         ((u64)p[2] << 16) | ((u64)p[1] << 8) | p[0];
}
/* not disjoint: the sum carries */
NI static u64 sum_carry(const u8* p) { return ((u64)p[0] << 28) + ((u64)p[1] << 24) + ((u64)p[2] << 30) + p[3]; }
NI static void put8(u8* p, u64 v) {
  for (int i = 7; i >= 0; i--) {
    p[i] = (u8)v;
    v >>= 8;
  }
}
NI static void put8_le(u8* p, u64 v) {
  for (int i = 0; i < 8; i++) {
    p[i] = (u8)v;
    v >>= 8;
  }
}
NI static void put6(u8* p, u64 v) {
  p[0] = (u8)(v >> 40);
  p[1] = (u8)(v >> 32);
  p[2] = (u8)(v >> 24);
  p[3] = (u8)(v >> 16);
  p[4] = (u8)(v >> 8);
  p[5] = (u8)v;
}
NI static u32 masked(u32 a, u32 b) { return ((a >> 8) | (b << 24)) & 0xff000000u; }

int main(void) {
  static const u64 v[] = {0x0123456789abcdefull, 0xfedcba9876543210ull, 0x80000000000000ffull, 1, 0xff00ff0000ff00ffull, ~0ull};
  u8 b[10];
  for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
    u64 x = v[i];
    u32 h;
    U(swap_masks(x));
    U(swap_terms(x));
    U(swap32_masks((u32)x));
    U(halves((u32)(x >> 5), &h));
    U(h);
    NL;
    put8(b + 1, x);
    U(get8_plus(b + 1));
    U(get8_pair(b + 1, 0));
    U(get8_pair(b + 1, 1));
    U(get8_mixed(b + 1));
    U(get8_le(b + 1));
    U(sum_carry(b + 2));
    NL;
    put8_le(b, x * 3);
    U(get8_le(b));
    put6(b + 2, x);
    U(get8_plus(b));
    U(masked((u32)x, (u32)(x >> 32)));
    NL;
  }
  return 0;
}
