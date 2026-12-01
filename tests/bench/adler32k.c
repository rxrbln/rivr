// rivr - the Adler-32 forms of tests/lib/adler32.rv in C, the same loops,
// compiled with the prefix PFX (one object per set of compiler flags)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define K(name) CAT(PFX, name)

uint32_t K(adler32_bytes)(uint32_t adler, const uint8_t* p, ptrdiff_t n) {
  uint32_t a = adler & 0xffff, b = adler >> 16;
  ptrdiff_t i = 0;
  while (i < n) {
    ptrdiff_t e = n - i < 5552 ? n : i + 5552;
    for (; i < e; i++) { a += p[i]; b += a; }
    a %= 65521;
    b %= 65521;
  }
  return b << 16 | a;
}

uint32_t K(adler32_sums)(uint32_t adler, const uint8_t* p, ptrdiff_t n) {
  uint32_t a = adler & 0xffff, b = adler >> 16;
  ptrdiff_t i = 0;
  while (i < n) {
    ptrdiff_t m = n - i < 5552 ? n - i : 5552;
    uint32_t s = 0, w = 0;
    for (ptrdiff_t k = 0; k < m; k++) { s += p[i + k]; w += (uint32_t)(m - k) * p[i + k]; }
    b = (b + (uint32_t)(m % 65521) * a + w % 65521) % 65521;
    a = (a + s) % 65521;
    i += m;
  }
  return b << 16 | a;
}
