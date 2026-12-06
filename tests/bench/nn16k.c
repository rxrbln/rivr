// rivr - the half precision layer of lib/nn16.rv in C (_Float16, float
// accumulation), the same loops, compiled with the prefix PFX
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <math.h>
#include <stddef.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define K(name) CAT(PFX, name)
typedef _Float16 h;

void K(matvec)(h* y, const h* w, const h* x, ptrdiff_t m, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < m; i++) {
    float s = 0;
    for (ptrdiff_t j = 0; j < n; j++) s += (float)w[i * n + j] * (float)x[j];
    y[i] = s;
  }
}

void K(matmul)(h* c, const h* a, const h* bt, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++)
    for (ptrdiff_t j = 0; j < n; j++) {
      float s = 0;
      for (ptrdiff_t k = 0; k < n; k++) s += (float)a[i * n + k] * (float)bt[j * n + k];
      c[i * n + j] = s;
    }
}

void K(relu)(h* y, const h* x, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) y[i] = x[i] > 0 ? x[i] : 0;
}

void K(gelu)(h* y, const h* x, ptrdiff_t n) {
  for (ptrdiff_t i = 0; i < n; i++) {
    float v = x[i];
    y[i] = 0.5f * v * (1.0f + tanhf(0.7978845608f * (v + 0.044715f * v * v * v)));
  }
}

void K(softmax)(h* y, const h* x, ptrdiff_t n) {
  float mx = x[0], s = 0;
  for (ptrdiff_t i = 1; i < n; i++)
    if (x[i] > mx) mx = x[i];
  for (ptrdiff_t i = 0; i < n; i++) s += expf(x[i] - mx);
  float r = 1.0f / s;
  for (ptrdiff_t i = 0; i < n; i++) y[i] = expf(x[i] - mx) * r;
}
