// sums of 16-bit products in 32-bit lanes, two by one operation, and loads
// at fixed addresses that the loop's stores may overlap: the loop checks
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - taps pmaddwd punpcklwd !pmuludq
// codegen: x86-64 - bytes pmullw
// codegen: x86-64 - columns pmaddwd pmullw
// codegen: x86-64 x86-64-v3 taps pmaddwd !pmulld
#include "rt.h"

typedef unsigned char u8;
typedef signed char s8;

void taps(short* d, const short* s, int n, const s8* f) {
  for (int i = 0; i < n; i++)
    d[i] = (f[0] * s[i - 1] + f[1] * s[i] + f[2] * s[i + 1] + f[3] * s[i + 2]) >> 6;
}
void bytes(short* d, const u8* s, int n, const s8* f) {
  for (int i = 0; i < n; i++)
    d[i] = f[0] * s[i] + f[1] * s[i + 1] + f[3] * s[i + 3];
}
void odd(int* d, const short* s, int n, const short* f) {
  for (int i = 0; i < n; i++)
    d[i] = f[0] * s[i] + d[i] + f[1] * s[i + 1] + 77 + s[i + 2] * -32768 + s[i] * 31;
}
void one(int* d, const short* s, int n, short f) {
  for (int i = 0; i < n; i++)
    d[i] = f * s[i];
}
void reversed(int* d, const short* s, int n, short f, short g) {
  for (int i = 0; i < n; i++)
    d[i] = (int)((unsigned)(f * s[i]) + (unsigned)(g * s[n - 1 - i])) ^ s[i];
}
void shared(int* d, const short* s, int n, short f, short g, int h) {
  for (int i = 0; i < n; i++) {
    int a = f * s[i];
    d[i] = (a >> 1) + h * s[i + 5] + (s[i] < 3 ? g * s[i + 1] : a >> 2);
  }
}
int sum(const short* s, int n, short f, short g) {
  int r = 5;
  for (int i = 0; i < n; i++)
    r += (f * s[i] + g * s[i + 9]) >> 3;
  return r;
}
void words(int* d, const int* s, int n, const int* f) {
  for (int i = 0; i < n; i++)
    d[i] = (int)((unsigned)f[-1] * (unsigned)s[i] + (unsigned)f[2]);
}
// both ways, the rows of the second pass an invariant apart, its input private
void columns(short* d, const u8* s, long stride, int n, int rows, const s8* f) {
  short tmp[12 * 64];
  s -= 2 * stride;
  for (int r = 0; r < rows + 4; r++)
    for (int i = 0; i < n; i++)
      tmp[r * 64 + i] = f[0] * s[r * stride + i] + f[1] * s[r * stride + i + 1];
  for (int r = 0; r < rows; r++)
    for (int i = 0; i < n; i++) {
      const u8* p = s + (r + 2) * stride;
      const short* t = tmp + (r + 2) * 64;
      d[r * n + i] = ((f[0] * t[i - 2 * 64] + f[1] * t[i - 64] + f[2] * t[i] + f[3] * t[i + 64]) >> 6) +
                     f[2] * p[i - 2 * stride] + f[3] * p[i + 2 * stride];
    }
}
void both(u8* a, u8* b, long n, const u8* f) {
  for (long i = 5; i < n; i++) {
    a[i] = f[0] ^ b[i];
    b[i] = f[1] + a[i];
  }
}

void near(short* d, const short* s, int n, const short* f) {
  for (int i = 0; i < n; i++)
    d[i] = (f[0] * s[i] + f[1] * s[i + 1]) >> 6;
}

static struct {
  u8 b[1200];
  short h[600];
  int w[300];
} m;
static void fill(void) {
  for (unsigned i = 0; i < 1200; i++) {
    unsigned x = i * 2654435761u;
    m.b[i] = (u8)(x >> 24);
    m.h[i % 600] = (short)(x >> 16);
    m.w[i % 300] = (int)x;
  }
}
static unsigned hash(void) {
  unsigned c = 7;
  for (int i = 0; i < 1200; i++)
    c = c * 31 + m.b[i] + (unsigned)m.h[i % 600] * 5 + (unsigned)m.w[i % 300] * 3;
  return c;
}

int main() {
  static const s8 f8[4] = {-128, 127, -5, 100};
  static const short f16[2] = {-32768, 32767};
  // no iterations: nothing is read
  taps(0, 0, 0, 0);
  words(0, 0, -5, 0);
  both(0, 0, 5, 0);
  columns(0, m.b, 7, 0, 3, 0);
  for (int n = 1; n < 80; n += 1 + n / 3) {
    I(n);
    fill(); taps(m.h + 300, m.h + 5, n, f8); I(hash());
    fill(); bytes(m.h + 300, m.b + 5, n, f8); I(hash());
    if (n <= 60) {
      fill(); columns(m.h + 300, m.b + 200, 61, n, 4, f8); I(hash());
      fill(); columns(m.h + 300, m.b + 900, -67, n, 5, f8); I(hash());
    }
    fill(); odd(m.w + 150, m.h + 5, n, f16); I(hash());
    fill(); one(m.w + 150, m.h + 5, n, -32768); I(hash());
    fill(); one(m.w + 150, m.h + 5, n, 999); I(hash());
    fill(); reversed(m.w + 150, m.h + 5, n, -32768, -32768); I(hash());
    fill(); shared(m.w + 150, m.h + 5, n, -321, 4, 1000); I(hash());
    I(sum(m.h, n, -3276, 7)); NL;
    // the factors before, in and after what the loop writes
    for (int o = 0; o < 100; o += 1 + o / 4) {
      fill(); near(m.h + 300, m.h + 5, n, m.h + 296 + o); I(hash());
      fill(); words(m.w + 150, m.w + 5, n, m.w + 145 + o); I(hash());
      fill(); both(m.b + 600, m.b + 5, n, m.b + 598 + o); I(hash());
      fill(); both(m.b + 600, m.b + 5, n, m.b + 4 + o); I(hash()); NL;
    }
  }
  return 0;
}
