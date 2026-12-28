// constant expressions of __int128 as initializers of static objects, sizes and conditions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 arm64 rv64 ppc64 ppc64be mips64 mips64el sparc64 alpha ia64 hppa64 x86-64-windows
#include "rt.h"

typedef __int128 S;
typedef unsigned __int128 U;
#define BIG ((U)0x0123456789abcdefull << 64 | 0xfedcba9876543210ull)
static const U u[] = {BIG, BIG + BIG, BIG - 1, BIG * 3, BIG * BIG, ~BIG, -BIG, BIG & 0xffff, BIG | (U)1 << 127, BIG ^ BIG >> 1,
                      BIG << 0, BIG << 1, BIG << 63, BIG << 64, BIG << 65, BIG << 127, BIG >> 1, BIG >> 63, BIG >> 64, BIG >> 65, BIG >> 127};
static const S s[] = {-1, (S)-1 >> 100, (S)-5 << 70 >> 69, (S)-7 * 9, -(S)0x8000000000000000ull, (S)1 - 2, (S)~0ull + 1, +(S)-3, (S)'a', (S)-1 >> 64};
static int r[] = {(S)-1 < 0, (U)-1 < 1, (S)-1 < (S)1 << 64, BIG == BIG, BIG != BIG + 1, BIG > BIG - 1, BIG <= BIG, (S)-1 >= 0, !BIG, !(U)0, BIG && 1, (S)0 || 0};
static long long narrowed[] = {(long long)BIG, (int)(BIG >> 32), (_Bool)((U)1 << 90), (short)((S)-9 >> 1), BIG >> 100 ? 5 : 6};
_Static_assert((((U)1 << 100) >> 98) == 4 && (S)1 << 90 > 1ll << 62, "shifts");
char sized[(int)((S)1 << 70 >> 66)];
enum { E = (int)(BIG >> 120) };

static void show(U x) { U((unsigned long long)(x >> 64)), U((unsigned long long)x); }
__attribute__((noinline)) U same(U x, int n) { return (x * 3 + n) ^ (x << n) ^ (U)((S)x >> n) ^ (n - x); }

int main(void) {
  for (unsigned i = 0; i < sizeof u / sizeof *u; i++)
    show(u[i]);
  NL;
  for (unsigned i = 0; i < sizeof s / sizeof *s; i++)
    show((U)s[i]);
  NL;
  for (unsigned i = 0; i < sizeof r / sizeof *r; i++)
    I(r[i]);
  for (unsigned i = 0; i < sizeof narrowed / sizeof *narrowed; i++)
    I(narrowed[i]);
  I(sizeof sized), I(E), NL;
  // the same by variables
  static const U constant = (BIG * 3 + 77) ^ (BIG << 77) ^ (U)((S)BIG >> 77) ^ (77 - BIG);
  I(same(BIG, 77) == constant), NL;
  return 0;
}
