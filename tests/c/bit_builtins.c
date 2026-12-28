// __builtin_clzg, ctzg and popcountg of all integer widths, the value for a zero
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
int n;
int side(void) { return ++n + 40; }

int main(void) {
  volatile unsigned z = 0;
  volatile unsigned char c = 1, zc = 0;
  volatile unsigned short s = 8, zs = 0;
  volatile unsigned long long l = 1;
  I(__builtin_clzg((unsigned char)1)), I(__builtin_clzg(c)), I(__builtin_clzg(s)), I(__builtin_ctzg(s));
  I(__builtin_clzg(l)), I(__builtin_clzg(1ull)), I(__builtin_clzg(z + 1)), NL;
  I(__builtin_ctzg(0u, 42)), I(__builtin_ctzg(z, side())), I(__builtin_ctzg(z + 1, side())), I(n);
  I(__builtin_clzg(zc, 77)), I(__builtin_ctzg(zs, -5)), I(__builtin_clzg(z, 32)), NL;
  I(__builtin_popcountg((unsigned char)255)), I(__builtin_popcountg(l + 6)), I(__builtin_popcountg((unsigned char)(c + 254))), NL;
  I(__builtin_clrsb(0)), I(__builtin_clrsb(-1)), I(__builtin_clrsb(z + 1000)), I(__builtin_clrsbll(-(long long)l << 40)), NL;
  I(__builtin_abs(-5)), I(__builtin_llabs(-(long long)l << 40)), NL;
#if defined __LP64__ || defined _WIN64
  unsigned __int128 w = (unsigned __int128)l << 100;
  I(__builtin_ctzg(w)), I(__builtin_clzg(w)), I(__builtin_clzg(w >> 60)), I(__builtin_popcountg(w - 1)), I(__builtin_clzg(w << 60, 128)), NL;
#else
  putstr("100 27 87 100 128 \n");
#endif
  return 0;
}
