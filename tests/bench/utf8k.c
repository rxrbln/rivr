// rivr - the UTF-8 kernels of tests/lib/utf8.rv in C, the same loops,
// compiled with the prefix PFX (one object per set of compiler flags)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define K(name) CAT(PFX, name)

ptrdiff_t K(utf8_ascii)(const uint8_t* p, ptrdiff_t n) {
  ptrdiff_t i = 0;
  while (i < n && (p[i] & 0x80) == 0) i++;
  return i;
}

ptrdiff_t K(utf8_count)(const uint8_t* p, ptrdiff_t n) {
  ptrdiff_t c = 0;
  for (ptrdiff_t i = 0; i < n; i++) c += (p[i] & 0xc0) != 0x80;
  return c;
}

void K(utf8_lead)(uint8_t* out, const uint8_t* p, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) out[i] = (p[i] & 0xc0) ^ 0x80;
}

void K(latin1_utf16)(uint16_t* out, const uint8_t* p, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) out[i] = p[i];
}

ptrdiff_t K(utf8_valid)(const uint8_t* p, ptrdiff_t n) {
  ptrdiff_t i = 0, c = 0;
  while (i < n) {
    ptrdiff_t s = i;
    while (i < n && (p[i] & 0x80) == 0) i++;
    c += i - s;
    if (i == n) break;
    uint32_t b = p[i], min, cp;
    ptrdiff_t len;
    if ((b & 0xe0) == 0xc0) { len = 2; min = 0x80; cp = b & 0x1f; }
    else if ((b & 0xf0) == 0xe0) { len = 3; min = 0x800; cp = b & 0x0f; }
    else if ((b & 0xf8) == 0xf0) { len = 4; min = 0x10000; cp = b & 0x07; }
    else return -1 - i;
    if (i + len > n) return -1 - i;
    for (ptrdiff_t k = 1; k < len; k++) {
      uint32_t x = p[i + k];
      if ((x & 0xc0) != 0x80) return -1 - i;
      cp = cp << 6 | (x & 0x3f);
    }
    if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return -1 - i;
    i += len;
    c++;
  }
  return c;
}
