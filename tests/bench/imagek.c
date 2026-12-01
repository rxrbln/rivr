// rivr - the image kernels of tests/lib/image.rv in C, the same loops,
// compiled with the prefix PFX (one object per set of compiler flags)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define K(name) CAT(PFX, name)

void K(rgba_gray)(uint8_t* y, const uint8_t* rgba, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) {
    uint32_t r = rgba[4 * i], g = rgba[4 * i + 1], b = rgba[4 * i + 2];
    y[i] = (77 * r + 150 * g + 29 * b + 128) >> 8;
  }
}

void K(planar_gray)(uint8_t* y, const uint8_t* r, const uint8_t* g, const uint8_t* b, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) y[i] = (77u * r[i] + 150u * g[i] + 29u * b[i] + 128) >> 8;
}

void K(rgb_ycbcr)(uint8_t* yo, uint8_t* cb, uint8_t* cr, const uint8_t* rgb, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) {
    int32_t r = rgb[3 * i], g = rgb[3 * i + 1], b = rgb[3 * i + 2];
    yo[i] = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
    cb[i] = (-11059 * r - 21709 * g + 32768 * b + (128 << 16) + 32767) >> 16;
    cr[i] = (32768 * r - 27439 * g - 5329 * b + (128 << 16) + 32767) >> 16;
  }
}

void K(blend)(uint8_t* out, const uint8_t* x, const uint8_t* y, const uint8_t* alpha, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) {
    uint32_t a = alpha[i], t = a * x[i] + (255 - a) * y[i] + 128;
    out[i] = (t + (t >> 8)) >> 8;
  }
}

void K(adds)(uint8_t* out, const uint8_t* a, const uint8_t* b, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) {
    uint32_t s = (uint32_t)a[i] + b[i];
    out[i] = s > 255 ? 255 : s;
  }
}

void K(threshold)(uint8_t* out, const uint8_t* p, uint8_t t, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) out[i] = p[i] > t ? 255 : 0;
}

void K(blur3x3)(uint8_t* out, const uint8_t* src, ptrdiff_t w, ptrdiff_t h) {
  for (ptrdiff_t y = 0; y < h; y++) {
    if (y == 0 || y == h - 1) {
      for (ptrdiff_t x = 0; x < w; x++) out[y * w + x] = src[y * w + x];
      continue;
    }
    const uint8_t *r0 = &src[(y - 1) * w], *r1 = &src[y * w], *r2 = &src[(y + 1) * w];
    uint8_t* o = &out[y * w];
    o[0] = r1[0];
    o[w - 1] = r1[w - 1];
    for (ptrdiff_t x = 1; x < w - 1; x++) {
      uint32_t s = r0[x - 1] + 2u * r0[x] + r0[x + 1] + 2u * r1[x - 1] + 4u * r1[x] + 2u * r1[x + 1] +
                   r2[x - 1] + 2u * r2[x] + r2[x + 1];
      o[x] = (s + 8) >> 4;
    }
  }
}

void K(sobel)(uint8_t* out, const uint8_t* src, ptrdiff_t w, ptrdiff_t h) {
  for (ptrdiff_t y = 0; y < h; y++) {
    if (y == 0 || y == h - 1) {
      for (ptrdiff_t x = 0; x < w; x++) out[y * w + x] = 0;
      continue;
    }
    const uint8_t *r0 = &src[(y - 1) * w], *r1 = &src[y * w], *r2 = &src[(y + 1) * w];
    uint8_t* o = &out[y * w];
    o[0] = 0;
    o[w - 1] = 0;
    for (ptrdiff_t x = 1; x < w - 1; x++) {
      int32_t gx = r0[x + 1] + 2 * r1[x + 1] + r2[x + 1] - r0[x - 1] - 2 * r1[x - 1] - r2[x - 1];
      int32_t gy = r2[x - 1] + 2 * r2[x] + r2[x + 1] - r0[x - 1] - 2 * r0[x] - r0[x + 1];
      int32_t m = (gx < 0 ? -gx : gx) + (gy < 0 ? -gy : gy);
      o[x] = m > 255 ? 255 : m;
    }
  }
}
