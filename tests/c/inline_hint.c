// inline is a hint in C: a small function is inlined, a large one with several
// callers stays a function, also in a loop; always_inline is a demand.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - small_twice !call ops<=16
// codegen: x86-64 - large_twice call|tail ops<=24
// codegen: x86-64 - forced_twice !call
// codegen: x86-64 - medium_twice call|tail
// codegen: x86-64 - medium_loop call
#include "rt.h"

#define ROUND(STEP) \
  for (int i = 0; i < n; i += STEP) \
    switch (p[i] & 15) { \
    case 0: h ^= p[i] * 31u; break; \
    case 1: h += h << 3 ^ p[i]; break; \
    case 2: h = h << 7 | h >> 25; break; \
    case 3: h *= 16777619u; break; \
    case 4: h -= (unsigned)i * 40503u; break; \
    case 5: h = ~h + p[i]; break; \
    case 6: h ^= h >> 15; h += 77; break; \
    case 7: h += p[0] ^ (unsigned)n; break; \
    case 8: h = (h ^ 0x5bd1e995u) * 5 + p[i]; break; \
    case 9: h ^= h << 5 ^ (unsigned)i; break; \
    case 10: h = h / 3 + p[n - 1 - i]; break; \
    case 11: h += (h >> 4) * 9; break; \
    case 12: h = h * 33 ^ p[i]; break; \
    case 13: h -= h >> 6 ^ 0x9e37u; break; \
    case 14: h ^= p[i] << 11; h *= 7; break; \
    default: h += 0x7f4a7c15u ^ h << 2; break; \
    }
#define MIX \
  unsigned h = seed; \
  ROUND(1) \
  ROUND(2) \
  return h ^ h >> 16;

static inline unsigned small(unsigned a, unsigned b) { return (a ^ b) * 31 + (a >> 3); }

static inline unsigned large(const unsigned char *p, int n, unsigned seed) {
  MIX
}

static inline unsigned medium(const unsigned char *p, int n, unsigned h) {
  ROUND(1)
  for (int k = 3; k < 6; k++) {
    h ^= h >> k * 2;
    h = h * 0x5bd1e995u + (unsigned)(n >> k);
    h ^= h << k ^ p[k];
    h -= h >> 1 & 0x33333333u;
    h = (h & 0xff00ffu) << 8 | (h >> 8 & 0xff00ffu);
    h += (h ^ (unsigned)n) / 7;
    h ^= h * 9 >> k;
    h = (h << 13 ^ p[0]) - (h >> 19);
  }
  return h ^ h >> 16;
}

static inline __attribute__((always_inline)) unsigned forced(const unsigned char *p, int n, unsigned seed) {
  MIX
}

unsigned small_twice(unsigned a, unsigned b) { return small(a, b) - small(b, a); }
unsigned large_twice(const unsigned char *p, int n, unsigned a, unsigned b) { return large(p, n, a) - large(p, n, b); }
unsigned forced_twice(const unsigned char *p, int n, unsigned a, unsigned b) { return forced(p, n, a) - forced(p, n, b); }

unsigned medium_twice(const unsigned char *p, int n, unsigned a, unsigned b) { return medium(p, n, a) - medium(p, n, b); }
unsigned medium_loop(const unsigned char *p, int n, unsigned h) {
  for (int k = 1; k < n; k++)
    h = medium(p, k, h);
  return h;
}

int main(void) {
  static const unsigned char text[] = "inline is a hint, always_inline a demand";
  int n = (int)sizeof text - 1;
  U(small_twice(7, 9)); NL;
  U(large_twice(text, n, 1, 2)); NL;
  U(forced_twice(text, n, 1, 2)); NL;
  U(medium_twice(text, n, 1, 2)); NL;
  U(medium_loop(text, n, 1)); NL;
  return 0;
}
