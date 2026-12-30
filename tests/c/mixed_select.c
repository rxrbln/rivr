// integers chosen by float compares, in lanes of one width
// codegen: x86-64 - quant cvttps2dq|vcvttps2dq mulps|vmulps
// codegen: x86-64 - clear cmpps|vcmpps
// codegen: x86-64 - pick cmpps|vcmpps
// codegen: x86-64 - both cmpps|vcmpps
// codegen: x86-64 - sides cmpps|vcmpps
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define K __attribute__((noinline))

K void quant(int *out, const float *in, const float *scaled, int n, int max, float q, float r) {
  for (int i = 0; i < n; i++) {
    float x = scaled[i] * q + r;
    int t = (int)(x < (float)max ? x : (float)max);
    if (in[i] < 0.0f)
      t = -t;
    out[i] = t;
  }
}

K void clear(int *out, const float *a, const float *b, int n) {
  for (int i = 0; i < n; i++)
    out[i] = a[i] != b[i] ? out[i] : 0;
}

K void pick(int *out, const int *x, const float *a, const float *b, int n) {
  for (int i = 0; i < n; i++) {
    int y = x[i], z = out[i];
    out[i] = a[i] <= b[i] ? y + 3 : z ^ 5;
  }
}

// stores on both paths, and on one (which must not write the others)
K void sides(int *out, const float *a, float *b, int n) {
  for (int i = 0; i < n; i++)
    if (a[i] < 1.0f) {
      out[i] = 2;
      b[i] = a[i];
    } else {
      out[i] = -3;
      b[i] = 0.5f;
    }
}

K void some(int *out, const float *a, float *b, int n) {
  for (int i = 0; i < n; i++)
    if (a[i] < 1.0f) {
      out[i] += 2;
      b[i] = a[i];
    }
}

K void both(int *out, const float *a, const float *b, int n) {
  for (int i = 0; i < n; i++)
    out[i] = (a[i] == b[i] ? 7 : out[i]) + (a[i] < b[i] ? -100 : 1000);
}

// a selected value compared with one of its constants, in the first block, where the 0 for the inverse is new
__attribute__((noinline)) int other(int a, int y) {
  int x = a > 3 ? y : 5;
  return x == 5;
}

__attribute__((noinline)) int same(int a, int y) {
  int x = a > 3 ? 5 : y;
  return x != 5;
}

int main(void) {
  float in[21], s[21], nan = 0;
  int o[21], x[21];
  nan = nan / nan;
  for (int i = 0; i < 21; i++) {
    in[i] = i % 3 ? i % 5 - 2 : -0.0f;
    s[i] = i * 0.75f;
    x[i] = i * i - 50;
    o[i] = -1;
  }
  for (int n = 0; n < 21; n += 5) {
    quant(o, in, s, n, 9, 1.5f, 0.4054f);
    for (int i = 0; i < 21; i++)
      I(o[i]);
    NL;
  }
  s[4] = in[4], s[6] = in[6], s[9] = nan, in[11] = nan, s[17] = in[17] = nan;
  clear(o, in, s, 21);
  for (int i = 0; i < 21; i++)
    I(o[i]);
  NL;
  pick(o, x, in, s, 21);
  for (int i = 0; i < 21; i++)
    I(o[i]);
  NL;
  sides(o, in, s, 21);
  for (int i = 0; i < 21; i++)
    I(o[i]), I(s[i] == s[i] ? (int)(s[i] * 4) : -7777);
  NL;
  some(o, in, s, 21);
  for (int i = 0; i < 21; i++)
    I(o[i]), I(s[i] == s[i] ? (int)(s[i] * 4) : -7777);
  NL;
  both(o, in, s, 21);
  for (int i = 0; i < 21; i++)
    I(o[i]);
  NL;
  I(other(1, 1)), I(other(5, 1)), I(other(5, 5)), I(same(5, 1)), I(same(1, 1)), I(same(1, 5));
  NL;
}
